// Differential fuzzer: reference model vs the SimX MemChecker (brief §3.C.1).
//
// For each seeded sequence: generate DCR writes (stepping the reference
// model), replay them into a fresh SimX MemChecker, and at three points (a
// third, two thirds, the end) compare every (tenant, address, need) verdict,
// the taint a read adds, and the setup counters. With --mut the
// implementation under test is instead a copy of the model with one rule
// switched off (a control): the run reports how many sequences it took to
// catch it, and checks that SimX agrees with the unmutated model on the
// catching sequence.
//
// usage: simx_fuzz [--seed S] [--n N] [--mut MASK] [--entries E]
//                  [--literal MASK] [--default-perms P] [--hostile F] [--csv FILE]
//                  [--cov FILE] [--max-fail K] [--min-out FILE] [--quiet] [--no-counters]
//                  [--via-cp]   (through the C++ command processor's per-queue rings,
//                                with the CP's sticky error on a refused commit)
//                  [--cp-sticky] (the CP rule in the model, for a mutant control)
//                  [--flood]    (also one tenant re-committing back to back)

#include "model.h"
#include "gen.h"

#include <mem_checker.h>
#include <cmd_processor.h>
#include <simobject.h>
#include <VX_config.h>
#include <VX_types.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <array>
#include <unordered_map>

using namespace dcrfuzz;

static bool g_no_counters = false;   // --no-counters: compare verdicts and taint only
static bool g_cp_issuer0 = false;    // --cp-issuer0: control for the CP path

static_assert(R_BUF_BASE == VX_DCR_CHECKER_BUF_BASE && R_BUF_SIZE == VX_DCR_CHECKER_BUF_SIZE &&
              R_BUF_OWNER == VX_DCR_CHECKER_BUF_OWNER && R_BUF_PERMS == VX_DCR_CHECKER_BUF_PERMS &&
              R_BUF_EPOCH == VX_DCR_CHECKER_BUF_EPOCH && R_BUF_COMMIT == VX_DCR_CHECKER_BUF_COMMIT &&
              R_EPOCH == VX_DCR_CHECKER_EPOCH && R_BUF_SHARED == VX_DCR_CHECKER_BUF_SHARED &&
              R_REVOKE_OWNER == VX_DCR_CHECKER_REVOKE_OWNER && R_BUF_JOINT == VX_DCR_CHECKER_BUF_JOINT &&
              R_BUF_CONFINED == VX_DCR_CHECKER_BUF_CONFINED && R_BUF_LEAVE == VX_DCR_CHECKER_BUF_LEAVE &&
              R_BUF_GRANTEE == VX_DCR_CHECKER_BUF_GRANTEE && R_WIN_END == VX_DCR_CHECKER_STATE_END,
              "register map drifted from VX_types.toml");
static_assert(OWNER_ANY == VX_CHECKER_OWNER_ANY && NO_EXPIRY == VX_CHECKER_GRANT_NO_EXPIRY, "constants");

// ---- the implementation side: SimX, or a (mutated) model ----
struct Impl {
  virtual ~Impl() {}
  virtual void write(const Write& w) = 0;
  virtual bool judge(uint32_t eid, uint64_t addr, uint32_t need, uint32_t* taint) = 0;
  virtual Counters counters() = 0;
};

struct SimxImpl : Impl {
  std::shared_ptr<vortex::MemChecker> chk;
  uint32_t tenants;
  explicit SimxImpl(const Config& c) : tenants(c.tenants) {
    vortex::MemChecker::Config sc;
    sc.buffer_log2 = c.buf_log2;
    sc.header_entries = c.header_entries;
    sc.enforce = true;
    sc.taint = true;
    sc.default_perms = c.default_perms;
    chk = vortex::MemChecker::Create("checker", sc);
  }
  ~SimxImpl() { chk.reset(); vortex::SimPlatform::instance().finalize(); }
  void write(const Write& w) override {
    if (!w.read && !w.ack) chk->dcr_write(w.addr, w.value, w.issuer);   // acks are the CP's
  }
  bool judge(uint32_t eid, uint64_t addr, uint32_t need, uint32_t* taint) override {
    *taint = 0;
    if (need == PERM_X) {
      // Fetches go through the port predicate (authorize), hart -> core = eid
      // in test mode. Its taint lands in the checker's own per-tenant state,
      // which nothing here reads back; the taint of a read is compared below.
      constexpr uint32_t sh = vortex::log2ceil(VX_CFG_NUM_WARPS) + vortex::log2ceil(VX_CFG_NUM_THREADS);
      auto label = chk->resolve_label(addr);
      return chk->authorize(label, eid << sh, false, true, addr);
    }
    // R and W through the CP device path: the issuer is the tenant itself.
    uint32_t t = 0;
    bool ok = chk->cp_authorize(addr, need == PERM_W, eid, &t, false);
    if (need == PERM_R) *taint = t;
    return ok;
  }
  Counters counters() override {
    const auto& p = chk->perf_stats();
    Counters c;
    c.claims = p.dcr_claims; c.headers_written = p.headers_written; c.reclaimed = p.headers_reclaimed;
    c.rejected = p.claims_rejected; c.aliased = p.claims_aliased; c.foreign = p.claims_foreign;
    c.unaligned = p.claims_unaligned; c.epoch_bumps = p.epoch_bumps; c.leaves = p.leaves;
    c.leaves_refused = p.leaves_refused;
    c.window_reads = UINT64_MAX;   // not observable here: taken from the model
    for (uint32_t i = 0; i < tenants; ++i) {
      c.setup_seq |= uint64_t(chk->setup_seq(i) & 3) << (2 * i);
      c.setup_refused |= uint64_t(chk->setup_refused(i)) << i;
    }
    return c;
  }
};

// The same checker, reached the way the runtime reaches it: every write is a
// CMD_DCR_WRITE (and every window read a CMD_DCR_READ) in the issuer's own
// ring of the C++ command processor, which supplies the issuer. One command
// per 64-byte ring line, run to idle before the next, so the generated order
// across queues is kept exactly.
struct CpImpl : SimxImpl {
  std::unique_ptr<vortex::CommandProcessor> cp;
  std::unordered_map<uint64_t, std::array<uint8_t, 64>> dram;   // 64-byte lines
  uint64_t tail[8] = {};
  uint64_t leaked_reads = 0;     // window reads that reached the device
  bool stuck = false;
  static constexpr uint64_t RING0 = 0x10000000ull;
  explicit CpImpl(const Config& c) : SimxImpl(c) {
    vortex::CommandProcessor::Hooks h;
    h.dram_read = [this](uint64_t a, void* dst, std::size_t n) {
      for (std::size_t i = 0; i < n; ++i) {
        auto it = dram.find((a + i) & ~63ull);
        ((uint8_t*)dst)[i] = it == dram.end() ? 0 : it->second[(a + i) & 63];
      }
    };
    h.dram_write = [this](uint64_t a, const void* src, std::size_t n) {
      for (std::size_t i = 0; i < n; ++i) {
        auto& l = dram[(a + i) & ~63ull];
        l[(a + i) & 63] = ((const uint8_t*)src)[i];
      }
    };
    // --cp-issuer0 (a control): the device sees every write as queue 0's.
    h.vortex_dcr_write = [this](uint32_t a, uint32_t v, uint32_t iss) { chk->dcr_write(a, v, g_cp_issuer0 ? 0 : iss); };
    h.vortex_setup_write = [this](uint32_t a, uint32_t v, uint32_t iss) {
      const uint32_t i = g_cp_issuer0 ? 0 : iss;
      chk->dcr_write(a, v, i);
      return chk->setup_refused(i);
    };
    h.vortex_dcr_read = [this](uint32_t a, uint32_t) -> uint32_t {
      if (a >= R_WIN_BEGIN && a < R_WIN_END) ++leaked_reads;
      return 0xDEADBEEFu;
    };
    cp.reset(new vortex::CommandProcessor(h));
    for (uint32_t q = 0; q < vortex::CommandProcessor::NUM_QUEUES; ++q) {
      const uint32_t o = 0x100 + q * 0x40;
      cp->mmio_write(o + 0x00, uint32_t(RING0 + q * 0x10000));
      cp->mmio_write(o + 0x04, 0);
      cp->mmio_write(o + 0x18, 16);
      cp->mmio_write(o + 0x1C, 1);
    }
    cp->mmio_write(0x000, 1);
  }
  void write(const Write& w) override {
    if (w.ack) {   // the host's acknowledgement: an MMIO write, not a ring command
      cp->mmio_write(0x100 + w.issuer * 0x40 + Q_ERROR_OFF, w.value);
      return;
    }
    std::array<uint8_t, 64> line{};
    line[0] = w.read ? 0x05 : 0x04;   // OP_DCR_READ / OP_DCR_WRITE
    for (int i = 0; i < 8; ++i) line[4 + i] = uint8_t(uint64_t(w.addr) >> (8 * i));
    for (int i = 0; i < 8; ++i) line[12 + i] = uint8_t(uint64_t(w.read ? 0 : w.value) >> (8 * i));
    const uint32_t q = w.issuer, o = 0x100 + q * 0x40;
    dram[RING0 + q * 0x10000 + (tail[q] & 0xFFFF)] = line;
    tail[q] += 64;
    cp->mmio_write(o + 0x20, uint32_t(tail[q]));
    cp->mmio_write(o + 0x24, uint32_t(tail[q] >> 32));
    int g = 0;
    do { cp->tick(); } while (cp->busy() && ++g < 10000);
    if (g >= 10000) stuck = true;
  }
  Counters counters() override {
    Counters c = SimxImpl::counters();
    c.window_reads = 0;
    for (uint32_t q = 0; q < vortex::CommandProcessor::NUM_QUEUES; ++q) {
      c.window_reads += cp->mmio_read(0x100 + q * 0x40 + 0x34);   // Q_DCR_BLOCKED
      if (cp->mmio_read(0x100 + q * 0x40 + Q_ERROR_OFF) & Q_ERR_SETUP_REFUSED)
        c.faulted_queues |= uint64_t(1) << q;
      if (cp->mmio_read(0x100 + q * 0x40 + 0x30) != 0) leaked_reads += 1000000;   // Q_LAST_DCR_RSP
    }
    if (leaked_reads || stuck) c.window_reads = UINT64_MAX - 1;   // forces a disagreement
    return c;
  }
};

struct ModelImpl : Impl {
  Model m;
  explicit ModelImpl(const Config& c) : m(c) {}
  void write(const Write& w) override { apply(m, w); }
  bool judge(uint32_t eid, uint64_t addr, uint32_t need, uint32_t* taint) override {
    return m.judge(eid, addr, need, taint, false);
  }
  Counters counters() override { return m.counters(); }
};

static std::string counters_str(const Counters& c) {
  char b[384];
  snprintf(b, sizeof b, "claims=%lu written=%lu reclaimed=%lu rejected=%lu aliased=%lu foreign=%lu "
           "unaligned=%lu bumps=%lu leaves=%lu leaves_refused=%lu window_reads=%lu faulted=0x%lx "
           "setup_seq=0x%lx setup_refused=0x%lx",
           c.claims, c.headers_written, c.reclaimed, c.rejected, c.aliased, c.foreign,
           c.unaligned, c.epoch_bumps, c.leaves, c.leaves_refused, c.window_reads, c.faulted_queues,
           c.setup_seq, c.setup_refused);
  return b;
}

static std::string write_str(const Write& w) {
  static const char* names[] = {"BUF_BASE", "BUF_SIZE", "BUF_OWNER", "BUF_PERMS", "BUF_EPOCH",
    "BUF_COMMIT", "EPOCH", "BUF_SHARED", "REVOKE_OWNER", "BUF_JOINT", "BUF_CONFINED",
    "BUF_LEAVE", "BUF_GRANTEE"};
  char b[96];
  if (w.ack)
    snprintf(b, sizeof b, "q%u ACK Q_ERROR  0x%08x", w.issuer, w.value);
  else if (w.addr >= 0x300 && w.addr <= 0x30C)
    snprintf(b, sizeof b, "q%u %-12s 0x%08x", w.issuer, names[w.addr - 0x300], w.value);
  else
    snprintf(b, sizeof b, "q%u 0x%03x        0x%08x", w.issuer, w.addr, w.value);
  return b;
}

struct Opts {
  uint64_t seed = 1, n = 1000;
  uint32_t mut = 0, literal = 0, entries = 0, default_perms = PERM_ALL, max_fail = 5;
  double hostile = 0.25;
  std::string csv, cov, min_out;
  bool quiet = false, via_cp = false, cp_sticky = false, flood = false;
};

// Run one sequence through the reference model and `impl`; return the first
// disagreement as text ("" = agree). `probes_out` counts comparisons.
using MakeImpl = std::function<std::unique_ptr<Impl>()>;

// Kind of the last disagreement compare() found, so the minimiser keeps the
// same bug rather than drifting to an easier one.
static std::string g_sig;

static std::string counter_diff(const Counters& a, const Counters& b) {
  std::string d;
#define F(x) if (a.x != b.x) d += #x " ";
  F(claims) F(headers_written) F(reclaimed) F(rejected) F(aliased) F(foreign)
  F(unaligned) F(epoch_bumps) F(leaves) F(leaves_refused) F(window_reads) F(faulted_queues)
  F(setup_seq) F(setup_refused)
#undef F
  return d;
}

static std::string compare(Model& ref, Impl& impl, const std::vector<uint64_t>& addrs,
                           uint32_t tenants, uint64_t* probes) {
  for (uint64_t a : addrs)
    for (uint32_t e = 0; e < tenants; ++e)
      for (uint32_t need : {PERM_R, PERM_W, PERM_X}) {
        uint32_t tr = 0, ti = 0;
        bool r = ref.judge(e, a, need, &tr, true);
        bool i = impl.judge(e, a, need, &ti);
        ++*probes;
        if (r != i || (need == PERM_R && r && tr != ti)) {
          g_sig = std::string("judge:") + (need == PERM_R ? "R" : need == PERM_W ? "W" : "X") +
                  (r != i ? (r ? ":model-allow" : ":model-deny") : ":taint");
          char b[256];
          snprintf(b, sizeof b, "judge(t%u, 0x%08lx [g%lu], %c): model %s taint=0x%x, impl %s taint=0x%x",
                   e, a, a >> ref.config().buf_log2, need == PERM_R ? 'R' : need == PERM_W ? 'W' : 'X',
                   r ? "ALLOW" : "DENY", tr, i ? "ALLOW" : "DENY", ti);
          return b;
        }
      }
  Counters c = impl.counters();
  c.leave_granules = ref.counters().leave_granules;   // not an implementation counter
  if (c.window_reads == UINT64_MAX) c.window_reads = ref.counters().window_reads;
  if (!g_no_counters && !(c == ref.counters())) {
    g_sig = "counters:" + counter_diff(ref.counters(), c);
    return "counters: model {" + counters_str(ref.counters()) + "} impl {" + counters_str(c) + "}";
  }
  return "";
}

// Replay `seq` and compare at the checkpoints. Reference = model with `cfg`
// (unmutated); implementation from `mk`.
static std::string run_seq(const Config& cfg, const std::vector<Write>& seq,
                           const std::vector<uint64_t>& addrs, const MakeImpl& mk,
                           uint64_t* probes, Model** ref_out = nullptr) {
  static std::unique_ptr<Model> keep;
  keep.reset(new Model(cfg));
  Model& ref = *keep;
  auto impl = mk();
  const size_t cps[3] = {seq.size() / 3, 2 * seq.size() / 3, seq.size()};
  size_t k = 0;
  for (int cp = 0; cp < 3; ++cp) {
    for (; k < cps[cp]; ++k) { apply(ref, seq[k]); impl->write(seq[k]); }
    std::string d = compare(ref, *impl, addrs, cfg.tenants, probes);
    if (!d.empty()) {
      if (ref_out) *ref_out = &ref;
      char b[64]; snprintf(b, sizeof b, " (after write %zu of %zu)", k, seq.size());
      return d + b;
    }
  }
  if (ref_out) *ref_out = &ref;
  return "";
}

// Delta debugging (ddmin over writes): the smallest sub-sequence that still
// disagrees.
static std::vector<Write> minimize(const Config& cfg, std::vector<Write> seq,
                                   const std::vector<uint64_t>& addrs, const MakeImpl& mk) {
  uint64_t dummy = 0;
  run_seq(cfg, seq, addrs, mk, &dummy);
  const std::string sig = g_sig;
  size_t chunk = seq.size() / 2;
  while (chunk >= 1) {
    bool removed = false;
    for (size_t i = 0; i < seq.size();) {
      std::vector<Write> t;
      t.insert(t.end(), seq.begin(), seq.begin() + i);
      t.insert(t.end(), seq.begin() + std::min(seq.size(), i + chunk), seq.end());
      if (!t.empty() && !run_seq(cfg, t, addrs, mk, &dummy).empty() && g_sig == sig) { seq = t; removed = true; }
      else i += chunk;
    }
    if (!removed) chunk /= 2;
  }
  return seq;
}

int main(int argc, char** argv) {
  Opts o;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto nx = [&]() { return std::string(argv[++i]); };
    if (a == "--seed") o.seed = std::stoull(nx());
    else if (a == "--n") o.n = std::stoull(nx());
    else if (a == "--mut") o.mut = std::stoul(nx(), nullptr, 0);
    else if (a == "--literal") o.literal = std::stoul(nx(), nullptr, 0);
    else if (a == "--entries") o.entries = std::stoul(nx());
    else if (a == "--default-perms") o.default_perms = std::stoul(nx(), nullptr, 0);
    else if (a == "--hostile") o.hostile = std::stod(nx());
    else if (a == "--csv") o.csv = nx();
    else if (a == "--cov") o.cov = nx();
    else if (a == "--min-out") o.min_out = nx();
    else if (a == "--max-fail") o.max_fail = std::stoul(nx());
    else if (a == "--quiet") o.quiet = true;
    else if (a == "--no-counters") g_no_counters = true;
    else if (a == "--via-cp") o.via_cp = true;
    else if (a == "--cp-sticky") o.cp_sticky = true;
    else if (a == "--flood") o.flood = true;
    else if (a == "--cp-issuer0") { o.via_cp = true; g_cp_issuer0 = true; }
    else { fprintf(stderr, "unknown option %s\n", a.c_str()); return 2; }
  }

  Config cfg;
  cfg.tenants = VX_CFG_CHECKER_TENANTS;
  cfg.buf_log2 = 20;
  cfg.header_entries = o.entries;
  cfg.default_perms = o.default_perms;
  cfg.literal = o.literal;
  cfg.cp_sticky = o.via_cp || o.cp_sticky;
  GenConfig gc;
  gc.tenants = cfg.tenants;
  gc.buf_log2 = cfg.buf_log2;
  gc.hostile = o.hostile;
  gc.flood = o.flood;

  // Implementation under test: SimX, or for a control the mutated model.
  Config mcfg = cfg; mcfg.mutations = o.mut;
  MakeImpl mk = o.mut ? MakeImpl([&] { return std::unique_ptr<Impl>(new ModelImpl(mcfg)); })
                      : o.via_cp ? MakeImpl([&] { return std::unique_ptr<Impl>(new CpImpl(cfg)); })
                                 : MakeImpl([&] { return std::unique_ptr<Impl>(new SimxImpl(cfg)); });
  // For a control: SimX must agree with the unmutated model on the catching
  // sequence, so the catch is the mutant's and not a model/SimX gap.
  MakeImpl simx = cfg.cp_sticky ? MakeImpl([&] { return std::unique_ptr<Impl>(new CpImpl(cfg)); })
                                 : MakeImpl([&] { return std::unique_ptr<Impl>(new SimxImpl(cfg)); });

  uint64_t probes = 0, writes = 0, fails = 0, first_fail = 0;
  uint64_t act_cov[ACT_COUNT] = {}, rule_cov[RULE_COUNT] = {};
  std::ofstream minf;
  if (!o.min_out.empty()) minf.open(o.min_out);
  auto t0 = std::chrono::steady_clock::now();
  for (uint64_t s = 0; s < o.n; ++s) {
    const uint64_t sseed = o.seed * 1000003ull + s;
    Generator gen(gc, sseed);
    Model shadow(cfg);
    std::vector<Write> seq = gen.sequence(shadow);
    std::vector<uint64_t> addrs = gen.probe_addrs();
    for (int i = 0; i < ACT_COUNT; ++i) act_cov[i] += gen.act_cov[i];
    writes += seq.size();
    Model* ref = nullptr;
    std::string d = run_seq(cfg, seq, addrs, mk, &probes, &ref);
    for (int i = 0; i < RULE_COUNT; ++i) rule_cov[i] += ref->coverage()[i];
    if (o.mut && d.empty()) continue;
    if (o.mut) {
      uint64_t dummy = 0;
      std::string ds = run_seq(cfg, seq, addrs, simx, &dummy);
      if (!ds.empty()) { fprintf(stderr, "seed %lu: SimX itself disagrees (%s); not counted\n", sseed, ds.c_str()); continue; }
    }
    if (d.empty()) continue;
    ++fails;
    if (fails == 1) first_fail = s + 1;
    printf("DISAGREE seq %lu seed %lu [%s]: %s\n", s, sseed, g_sig.c_str(), d.c_str());
    if (fails <= o.max_fail) {
      auto m = minimize(cfg, seq, addrs, mk);
      uint64_t dummy = 0;
      std::string dm = run_seq(cfg, m, addrs, mk, &dummy);
      printf("  minimised to %zu writes: %s\n", m.size(), dm.c_str());
      for (auto& w : m) printf("    %s\n", write_str(w).c_str());
      if (minf.is_open()) {
        minf << "# seed " << sseed << " mut 0x" << std::hex << o.mut << std::dec << ": " << dm << "\n";
        for (auto& w : m) minf << write_str(w) << "\n";
        minf << "\n";
      }
    }
    if (o.mut) break;   // a control needs only the first catch
    if (fails >= o.max_fail) break;
  }
  double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  printf("RESULT seed=%lu sequences=%lu writes=%lu probes=%lu disagreements=%lu first_fail=%lu mut=0x%x entries=%u secs=%.1f\n",
         o.seed, o.n, writes, probes, fails, first_fail, o.mut, o.entries, secs);
  if (!o.csv.empty()) {
    std::ofstream f(o.csv, std::ios::app);
    f << o.seed << "," << o.n << "," << writes << "," << probes << "," << fails << ","
      << first_fail << ",0x" << std::hex << o.mut << std::dec << "," << o.entries << ","
      << o.default_perms << "," << secs << "\n";
  }
  if (!o.cov.empty()) {
    std::ofstream f(o.cov);
    f << "kind,name,count\n";
    for (int i = 0; i < RULE_COUNT; ++i) f << "rule,\"" << rule_name(i) << "\"," << rule_cov[i] << "\n";
    for (int i = 0; i < ACT_COUNT; ++i) f << "action,\"" << act_name(i) << "\"," << act_cov[i] << "\n";
  }
  if (!o.quiet) {
    for (int i = 0; i < RULE_COUNT; ++i) {
      const bool cp_rule = i >= Q_FAULT_SET && i <= Q_ACK_IDLE;
      if (!rule_cov[i] && (cfg.cp_sticky || !cp_rule)) printf("UNCOVERED rule: %s\n", rule_name(i));
    }
    for (int i = 0; i < ACT_COUNT; ++i) if (!act_cov[i]) printf("UNCOVERED action: %s\n", act_name(i));
  }
  return fails ? 1 : 0;
}
