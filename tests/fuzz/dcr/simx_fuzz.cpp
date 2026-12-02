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
//                  [--cov FILE] [--max-fail K] [--min-out FILE] [--quiet]

#include "model.h"
#include "gen.h"

#include <mem_checker.h>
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

using namespace dcrfuzz;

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
  explicit SimxImpl(const Config& c) {
    vortex::MemChecker::Config sc;
    sc.buffer_log2 = c.buf_log2;
    sc.header_entries = c.header_entries;
    sc.enforce = true;
    sc.taint = true;
    sc.default_perms = c.default_perms;
    chk = vortex::MemChecker::Create("checker", sc);
  }
  ~SimxImpl() { chk.reset(); vortex::SimPlatform::instance().finalize(); }
  void write(const Write& w) override { chk->dcr_write(w.addr, w.value, w.issuer); }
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
    return c;
  }
};

struct ModelImpl : Impl {
  Model m;
  explicit ModelImpl(const Config& c) : m(c) {}
  void write(const Write& w) override { m.write(w.addr, w.value, w.issuer); }
  bool judge(uint32_t eid, uint64_t addr, uint32_t need, uint32_t* taint) override {
    return m.judge(eid, addr, need, taint, false);
  }
  Counters counters() override { return m.counters(); }
};

static std::string counters_str(const Counters& c) {
  char b[256];
  snprintf(b, sizeof b, "claims=%lu written=%lu reclaimed=%lu rejected=%lu aliased=%lu foreign=%lu "
           "unaligned=%lu bumps=%lu leaves=%lu leaves_refused=%lu",
           c.claims, c.headers_written, c.reclaimed, c.rejected, c.aliased, c.foreign,
           c.unaligned, c.epoch_bumps, c.leaves, c.leaves_refused);
  return b;
}

static std::string write_str(const Write& w) {
  static const char* names[] = {"BUF_BASE", "BUF_SIZE", "BUF_OWNER", "BUF_PERMS", "BUF_EPOCH",
    "BUF_COMMIT", "EPOCH", "BUF_SHARED", "REVOKE_OWNER", "BUF_JOINT", "BUF_CONFINED",
    "BUF_LEAVE", "BUF_GRANTEE"};
  char b[96];
  if (w.addr >= 0x300 && w.addr <= 0x30C)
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
  bool quiet = false;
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
  F(unaligned) F(epoch_bumps) F(leaves) F(leaves_refused)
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
  if (!(c == ref.counters())) {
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
    for (; k < cps[cp]; ++k) { ref.write(seq[k].addr, seq[k].value, seq[k].issuer); impl->write(seq[k]); }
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
    else { fprintf(stderr, "unknown option %s\n", a.c_str()); return 2; }
  }

  Config cfg;
  cfg.tenants = VX_CFG_CHECKER_TENANTS;
  cfg.buf_log2 = 20;
  cfg.header_entries = o.entries;
  cfg.default_perms = o.default_perms;
  cfg.literal = o.literal;
  GenConfig gc;
  gc.tenants = cfg.tenants;
  gc.buf_log2 = cfg.buf_log2;
  gc.hostile = o.hostile;

  // Implementation under test: SimX, or for a control the mutated model.
  Config mcfg = cfg; mcfg.mutations = o.mut;
  MakeImpl mk = o.mut ? MakeImpl([&] { return std::unique_ptr<Impl>(new ModelImpl(mcfg)); })
                      : MakeImpl([&] { return std::unique_ptr<Impl>(new SimxImpl(cfg)); });
  // For a control: SimX must agree with the unmutated model on the catching
  // sequence, so the catch is the mutant's and not a model/SimX gap.
  MakeImpl simx = [&] { return std::unique_ptr<Impl>(new SimxImpl(cfg)); };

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
    for (int i = 0; i < RULE_COUNT; ++i) if (!rule_cov[i]) printf("UNCOVERED rule: %s\n", rule_name(i));
    for (int i = 0; i < ACT_COUNT; ++i) if (!act_cov[i]) printf("UNCOVERED action: %s\n", act_name(i));
  }
  return fails ? 1 : 0;
}
