// Differential DCR fuzzer, harness 2: reference model vs the RTL checker
// (VX_mem_checker through the mem_checker TB's top). Same generator and
// model as tests/fuzz/dcr/simx_fuzz.cpp. Each sequence starts from reset;
// writes are driven with the generator's idle gaps (0 = back to back, so
// COMMITs queue behind installs), and before every checkpoint the harness
// waits for the installer to drain. Verdicts (R, W, X) of every tenant at
// every probe address and the RTL's setup counters are compared. Taint is
// not observable at this top, and the RTL has no unaligned counter.
//
// usage: dcr_fuzz [--seed S] [--n N] [--entries E] [--csv FILE] [--cov FILE]
//                 [--max-fail K] [--min-out FILE] [--hostile F] [--rtl-compat MASK]
//                 [--wait-setup] [--flood]
//   --entries must match the ENTRIES the TB was built with.
//   --wait-setup drives a COMMIT/LEAVE the way a producer does since the claim
//   outcome (VX_checker_dcr setup_seq): it waits for the issuer's seq to move
//   and compares seq/refused with the model after every one. Without it the
//   writes keep their generated gaps, and only the seq is compared, at the
//   checkpoints: the refused bit is the last outcome to resolve, which need
//   not be the issuer's last write. --flood adds H_FLOOD (one tenant re-committing back to
//   back); without --wait-setup that overflows the pending FIFO, the pre-fix
//   producer, and is expected to disagree.

#include "vl_simulator.h"
#include "VVX_mem_checker_top.h"
#include <VX_types.h>
#include <VX_config.h>
#include "model.h"
#include "gen.h"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <string>

using namespace dcrfuzz;

static uint64_t timestamp = 0;
double sc_time_stamp() { return timestamp; }
static vl_simulator<VVX_mem_checker_top> sim;
static void tick(uint32_t n = 1) { timestamp = sim.step(timestamp, 2 * n); }

static constexpr uint64_t INSTALL_LIMIT = 200000;   // cycles; a hang is a disagreement

static void reset() {
  sim->dcr_wr_valid = 0; sim->req_valid = 0; sim->out_ready = 1; sim->rsp_ready = 1;
  sim->dram_rsp_valid = 0;
  timestamp = sim.reset(timestamp);
  tick(4);
}

static bool g_wait_setup = false;

static uint32_t issuer_seq(uint32_t q) { return uint32_t(sim->setup_seq >> (2 * q)) & 3; }

// false on a hang (a COMMIT/LEAVE that never resolves, with --wait-setup)
static bool dcr(const Write& w) {
  const bool setup = g_wait_setup && (w.addr == R_BUF_COMMIT || w.addr == R_BUF_LEAVE);
  const uint32_t snap = issuer_seq(w.issuer);
  sim->dcr_wr_valid = 1; sim->dcr_wr_addr = w.addr; sim->dcr_wr_data = w.value;
  sim->dcr_wr_issuer = w.issuer;
  tick();
  sim->dcr_wr_valid = 0;
  if (setup) {
    for (uint64_t i = 0; issuer_seq(w.issuer) == snap; ++i) {
      if (i == INSTALL_LIMIT) return false;
      tick();
    }
  } else if (w.gap) {
    tick(w.gap);
  }
  return true;
}

static bool drain() {   // wait for queued installs; false on a hang
  for (uint64_t i = 0; i < INSTALL_LIMIT; ++i) { if (sim->req_ready) return true; tick(); }
  return false;
}

// true = allowed
static bool access(uint64_t addr, uint32_t need, uint32_t eid) {
  sim->out_ready = 1;
  sim->req_valid = 1; sim->req_rw = need == PERM_W; sim->req_addr = uint32_t(addr);
  sim->req_owner = eid; sim->req_fetch = need == PERM_X; sim->req_core = eid;
  int g = 0;
  while (!sim->req_ready && g++ < 128) tick();
  tick();
  sim->req_valid = 0;
  bool denied = false;
  for (g = 0; g < 128; ++g) {
    if (sim->out_fault) { denied = true; break; }
    if (sim->out_valid) { denied = sim->out_deny != 0; break; }
    tick();
  }
  tick();
  return !denied;
}

static uint32_t g_rtl = 0;

static Counters rtl_counters(const Counters& model) {
  Counters c;
  c.claims = sim->cnt_claims; c.headers_written = sim->cnt_headers_written;
  c.reclaimed = sim->cnt_reclaimed; c.rejected = sim->cnt_rejected; c.aliased = sim->cnt_aliased;
  c.foreign = sim->cnt_foreign; c.epoch_bumps = sim->cnt_epoch_bumps; c.leaves = sim->cnt_leaves;
  c.leaves_refused = sim->cnt_leaves_refused;
  c.unaligned = model.unaligned;   // no RTL counter (counted host-side)
  // R1: the RTL counts the granules a leave rewrites in headers_written.
  c.leave_granules = model.leave_granules;
  c.window_reads = model.window_reads;   // the CP's rule, not the checker's
  c.headers_written -= model.leave_granules;
  c.setup_seq = sim->setup_seq;
  // A refused LEAVE resolves at once, a COMMIT when it installs, so only a
  // producer that waits for each outcome sees them in its own order.
  c.setup_refused = g_wait_setup ? sim->setup_refused : model.setup_refused;
  c.faulted_queues = model.faulted_queues;   // the CP's, not the checker's
  // R5: two leave refusals in one cycle count once. Accept an under-count only.
  if ((g_rtl & RTL_LEAVE_CNT) && c.leaves_refused <= model.leaves_refused) c.leaves_refused = model.leaves_refused;
  return c;
}

static std::string counter_diff(const Counters& a, const Counters& b) {
  std::string d;
  char buf[64];
#define F(x) if (a.x != b.x) { snprintf(buf, sizeof buf, #x "=%lu/%lu ", a.x, b.x); d += buf; }
  F(claims) F(headers_written) F(reclaimed) F(rejected) F(aliased) F(foreign)
  F(epoch_bumps) F(leaves) F(leaves_refused) F(setup_seq) F(setup_refused)
#undef F
  return d;
}

static std::string g_sig;

static std::string run_seq(const Config& cfg, const std::vector<Write>& seq,
                           const std::vector<uint64_t>& addrs, uint64_t* probes,
                           uint64_t* cov = nullptr) {
  reset();
  Model ref(cfg);
  const size_t cps[3] = {seq.size() / 3, 2 * seq.size() / 3, seq.size()};
  size_t k = 0;
  for (int cp = 0; cp < 3; ++cp) {
    for (; k < cps[cp]; ++k) {
      apply(ref, seq[k]);
      if (seq[k].read || seq[k].ack) continue;   // the CP's, not the checker's
      char at[64]; snprintf(at, sizeof at, " (at write %zu of %zu)", k + 1, seq.size());
      if (!dcr(seq[k])) { g_sig = "hang"; return std::string("setup write never resolved") + at; }
      if (g_wait_setup && (seq[k].addr == R_BUF_COMMIT || seq[k].addr == R_BUF_LEAVE)) {
        Counters c = rtl_counters(ref.counters()), m = ref.counters();
        if (c.setup_seq != m.setup_seq || c.setup_refused != m.setup_refused) {
          g_sig = "outcome";
          char b[160];
          snprintf(b, sizeof b, "outcome (model/rtl): setup_seq=0x%lx/0x%lx setup_refused=0x%lx/0x%lx%s",
                   m.setup_seq, c.setup_seq, m.setup_refused, c.setup_refused, at);
          return b;
        }
      }
    }

    char at[64]; snprintf(at, sizeof at, " (after write %zu of %zu)", k, seq.size());
    if (!drain()) { g_sig = "hang"; return std::string("installer still busy after ") + std::to_string(INSTALL_LIMIT) + " cycles" + at; }
    for (uint64_t a : addrs)
      for (uint32_t e = 0; e < cfg.tenants; ++e)
        for (uint32_t need : {PERM_R, PERM_W, PERM_X}) {
          uint32_t t;
          bool r = ref.judge(e, a, need, &t, true);
          bool i = access(a, need, e);
          ++*probes;
          if (r != i) {
            g_sig = std::string("judge:") + (need == PERM_R ? "R" : need == PERM_W ? "W" : "X") + (r ? ":model-allow" : ":model-deny");
            char b[200];
            snprintf(b, sizeof b, "judge(t%u, 0x%08lx [g%lu], %c): model %s, rtl %s%s", e, a, a >> cfg.buf_log2,
                     need == PERM_R ? 'R' : need == PERM_W ? 'W' : 'X', r ? "ALLOW" : "DENY", i ? "ALLOW" : "DENY", at);
            return b;
          }
        }
    Counters c = rtl_counters(ref.counters());
    if (!(c == ref.counters())) {
      std::string d = counter_diff(ref.counters(), c);
      g_sig = "counters:" + d.substr(0, d.find('='));
      return "counters (model/rtl): " + d + at;
    }
  }
  if (cov) for (int i = 0; i < RULE_COUNT; ++i) cov[i] += ref.coverage()[i];
  return "";
}

static std::vector<Write> minimize(const Config& cfg, std::vector<Write> seq, const std::vector<uint64_t>& addrs) {
  uint64_t d = 0;
  run_seq(cfg, seq, addrs, &d);
  const std::string sig = g_sig;
  size_t chunk = seq.size() / 2;
  while (chunk >= 1) {
    bool removed = false;
    for (size_t i = 0; i < seq.size();) {
      std::vector<Write> t(seq.begin(), seq.begin() + i);
      t.insert(t.end(), seq.begin() + std::min(seq.size(), i + chunk), seq.end());
      if (!t.empty() && !run_seq(cfg, t, addrs, &d).empty() && g_sig == sig) { seq = t; removed = true; }
      else i += chunk;
    }
    if (!removed) chunk /= 2;
  }
  return seq;
}

static std::string wstr(const Write& w) {
  static const char* n[] = {"BUF_BASE", "BUF_SIZE", "BUF_OWNER", "BUF_PERMS", "BUF_EPOCH", "BUF_COMMIT",
    "EPOCH", "BUF_SHARED", "REVOKE_OWNER", "BUF_JOINT", "BUF_CONFINED", "BUF_LEAVE", "BUF_GRANTEE"};
  char b[96];
  if (w.ack) snprintf(b, sizeof b, "q%u ACK Q_ERROR  0x%08x (CP only, not driven)", w.issuer, w.value);
  else if (w.addr >= 0x300 && w.addr <= 0x30C) snprintf(b, sizeof b, "q%u %-12s 0x%08x gap=%u", w.issuer, n[w.addr - 0x300], w.value, w.gap);
  else snprintf(b, sizeof b, "q%u 0x%03x        0x%08x gap=%u", w.issuer, w.addr, w.value, w.gap);
  return b;
}

int main(int argc, char** argv) {
  Verilated::commandArgs(argc, argv);
  uint64_t seed = 1, n = 100;
  uint32_t entries = 0, max_fail = 5, rtl = 0;
  double hostile = 0.25;
  bool flood = false;
  std::string csv, covf, minf;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto nx = [&]() { return std::string(argv[++i]); };
    if (a == "--seed") seed = std::stoull(nx());
    else if (a == "--n") n = std::stoull(nx());
    else if (a == "--entries") entries = std::stoul(nx());
    else if (a == "--csv") csv = nx();
    else if (a == "--cov") covf = nx();
    else if (a == "--min-out") minf = nx();
    else if (a == "--max-fail") max_fail = std::stoul(nx());
    else if (a == "--rtl-compat") rtl = std::stoul(nx(), nullptr, 0);
    else if (a == "--hostile") hostile = std::stod(nx());
    else if (a == "--wait-setup") g_wait_setup = true;
    else if (a == "--flood") flood = true;
    else if (a[0] == '+') continue;   // verilator plusargs
    else { fprintf(stderr, "unknown option %s\n", a.c_str()); return 2; }
  }
  if (entries != VX_CFG_CHECKER_HEADER_ENTRIES) {
    fprintf(stderr, "--entries %u but the TB was built with ENTRIES=%u\n", entries, VX_CFG_CHECKER_HEADER_ENTRIES);
    return 2;
  }
  Config cfg; cfg.tenants = VX_CFG_CHECKER_TENANTS; cfg.buf_log2 = VX_CFG_CHECKER_BUF_LOG2;
  cfg.header_entries = entries; cfg.default_perms = VX_CFG_CHECKER_DEFAULT_PERMS;
  cfg.rtl = rtl; g_rtl = rtl;
  GenConfig gc; gc.tenants = cfg.tenants; gc.buf_log2 = cfg.buf_log2; gc.hostile = hostile;
  gc.flood = flood;

  std::ofstream mf; if (!minf.empty()) mf.open(minf, std::ios::app);
  uint64_t probes = 0, writes = 0, fails = 0, first_fail = 0, cov[RULE_COUNT] = {}, act[ACT_COUNT] = {};
  auto t0 = std::chrono::steady_clock::now();
  for (uint64_t s = 0; s < n; ++s) {
    const uint64_t sseed = seed * 1000003ull + s;
    Generator gen(gc, sseed);
    Model shadow(cfg);
    auto seq = gen.sequence(shadow);
    auto addrs = gen.probe_addrs();
    for (int i = 0; i < ACT_COUNT; ++i) act[i] += gen.act_cov[i];
    writes += seq.size();
    std::string d = run_seq(cfg, seq, addrs, &probes, cov);
    if (d.empty()) continue;
    if (++fails == 1) first_fail = s + 1;
    printf("DISAGREE seq %lu seed %lu [%s]: %s\n", s, sseed, g_sig.c_str(), d.c_str());
    fflush(stdout);
    if (fails <= max_fail) {
      auto m = minimize(cfg, seq, addrs);
      uint64_t dd = 0;
      std::string dm = run_seq(cfg, m, addrs, &dd);
      printf("  minimised to %zu writes: %s\n", m.size(), dm.c_str());
      for (auto& w : m) printf("    %s\n", wstr(w).c_str());
      if (mf.is_open()) { mf << "# rtl seed " << sseed << " entries " << entries << ": " << dm << "\n"; for (auto& w : m) mf << wstr(w) << "\n"; mf << "\n"; }
    }
    if (fails >= max_fail) break;
  }
  double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  printf("RESULT rtl seed=%lu sequences=%lu writes=%lu probes=%lu disagreements=%lu first_fail=%lu entries=%u secs=%.1f\n",
         seed, n, writes, probes, fails, first_fail, entries, secs);
  if (!csv.empty()) { std::ofstream f(csv, std::ios::app); f << seed << "," << n << "," << writes << "," << probes << "," << fails << "," << first_fail << ",0x0," << entries << "," << VX_CFG_CHECKER_DEFAULT_PERMS << "," << secs << "\n"; }
  if (!covf.empty()) {
    std::ofstream f(covf); f << "kind,name,count\n";
    for (int i = 0; i < RULE_COUNT; ++i) f << "rule,\"" << rule_name(i) << "\"," << cov[i] << "\n";
    for (int i = 0; i < ACT_COUNT; ++i) f << "action,\"" << act_name(i) << "\"," << act[i] << "\n";
  }
  return fails ? 1 : 0;
}
