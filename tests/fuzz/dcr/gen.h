// Seeded generator of checker DCR write sequences (brief §3.B).
//
// A sequence is a list of DCR writes, each tagged with its issuer (queue =
// tenant). The generator keeps a shadow reference model so it can bias toward
// valid operations that reach deep states (grant, revoke, re-grant, joint
// claim then leave), and mixes in a fraction of hostile writes. Operations of
// different issuers are interleaved write by write: a tenant's staging can be
// cut by another tenant's whole claim, which is what per-issuer staging (D3)
// must survive.

#pragma once

#include "model.h"
#include <cstdint>
#include <algorithm>
#include <deque>
#include <random>
#include <string>
#include <vector>

namespace dcrfuzz {

struct Write {
  uint32_t addr, value, issuer;
  uint8_t  gap;          // idle cycles after this write (RTL only; 0 = back to back)
  bool     read = false; // a CMD_DCR_READ of `addr` instead (CP harness only)
  bool     ack = false;  // the host writes `value` to queue `issuer`'s Q_ERROR (CP only)
};

// What a generated action meant to exercise: the generator half of coverage.
enum Act : int {
  A_CLAIM, A_JOINT_CLAIM, A_GRANT, A_CONFINED_GRANT, A_REGRANT, A_PERMS_CHANGE,
  A_PARTIAL_RESTAGE, A_LEAVE, A_EPOCH_UP, A_EPOCH_EQ, A_EPOCH_DOWN,
  H_FOREIGN, H_OWNER_ANY, H_S1_CONFLICT, H_T6_DROP, H_T6_ADD, H_GRANT_JOINT,
  H_BAD_GRANTEE, H_GRANTEE_ANY, H_GRANT_SELF, H_CONFINED_NO_GRANT, H_BAD_JOINT,
  H_LEAVE_OTHER, H_LEAVE_NONOWNER, H_LEAVE_LAST, H_LEAVE_UNCLAIMED,
  H_REVOKE_OWNER, H_UNUSED_OFFSET, H_ZERO_SIZE, H_UNALIGNED, H_STRADDLE,
  H_BIG_RANGE, H_COMMIT_VALUE0, H_EPOCH_WIDE, H_PAST_4G, H_WINDOW_READ, A_MINIMAL_STAGE,
  H_SQUAT_VICTIM, A_ACK,
  H_FLOOD,               // only with GenConfig::flood; outside the hostile draw
  ACT_COUNT
};

inline const char* act_name(int a) {
  static const char* n[] = {
    "claim", "joint claim", "grant", "confined grant", "re-grant (S4)",
    "perms change (S4)", "partial re-stage + commit", "leave", "epoch up",
    "epoch equal", "epoch down", "foreign owner", "OWNER_ANY owner",
    "claim over another's granule", "T6: re-claim joint alone",
    "T6: re-claim adding co-owner", "grant + joint", "grantee invalid",
    "grantee OWNER_ANY", "grant to self", "confined without grant",
    "joint with invalid bits", "leave value != issuer", "leave by non-owner",
    "leave by last owner", "leave of unclaimed range", "REVOKE_OWNER write",
    "unused window offset", "zero-size range", "unaligned range",
    "range straddling granules", "large range", "COMMIT with value 0",
    "epoch value >= 2^16", "range past 4 GB", "checker-window read (D5)", "claim/grant staging only some registers",
    "claim of a granule squatted with a grant to the claimer", "acknowledge Q_ERROR",
    "flood: one tenant re-commits a large range back to back",
  };
  static_assert(sizeof(n) / sizeof(n[0]) == ACT_COUNT, "act names");
  return n[a];
}

struct GenConfig {
  uint32_t tenants = 8;
  uint32_t active_tenants = 4;     // most sequences use a few tenants: more conflicts
  uint32_t buf_log2 = 20;
  uint32_t win_first = 16;         // first granule of the fuzzed window
  uint32_t win_granules = 12;
  uint32_t min_actions = 4, max_actions = 40;
  double   hostile = 0.25;         // fraction of hostile actions
  double   interleave = 0.4;       // chance an action is cut by another issuer
  uint32_t big_range_max = 64;     // granules in a H_BIG_RANGE claim
  bool     rtl_epochs = false;     // (unused; epochs are drawn the same everywhere)
  bool     flood = false;          // also generate H_FLOOD (RTL: only with --wait-setup)
  uint32_t flood_commits = 20;     // > the RTL's pending FIFO (2 x 8 tenants)
};

// Apply one generated access to a model.
inline void apply(Model& m, const Write& w) {
  if (w.ack) m.ack(w.issuer, w.value);
  else if (w.read) m.read(w.addr, w.issuer);
  else m.write(w.addr, w.value, w.issuer);
}

class Generator {
public:
  Generator(const GenConfig& g, uint64_t seed) : g_(g), rng_(seed) {}

  uint64_t act_cov[ACT_COUNT] = {};

  // Generate one sequence. `shadow` must be a fresh, unmutated model; it is
  // stepped as writes are emitted (for biasing).
  std::vector<Write> sequence(Model& shadow) {
    std::vector<Write> out;
    struct Pending { uint32_t issuer; std::deque<Write> rest; };
    std::vector<Pending> pend;
    const uint32_t n = range(g_.min_actions, g_.max_actions);
    pick_tenants();
    auto emit = [&](const Write& w) {
      out.push_back(w);
      apply(shadow, w);
    };
    for (uint32_t i = 0; i < n || !pend.empty(); ++i) {
      // Continue a pending (cut) action, or start a new one.
      if (!pend.empty() && (i >= n || coin(0.5))) {
        size_t k = rng_() % pend.size();
        emit(pend[k].rest.front());
        pend[k].rest.pop_front();
        if (pend[k].rest.empty()) pend.erase(pend.begin() + k);
        continue;
      }
      uint32_t t = tenant();
      bool busy = false;
      for (auto& p : pend) busy |= (p.issuer == t);
      if (busy) continue;   // one action in flight per issuer
      std::vector<Write> a = action(shadow, t);
      if (a.size() > 1 && coin(g_.interleave)) {
        size_t cut = 1 + rng_() % (a.size() - 1);
        for (size_t j = 0; j < cut; ++j) emit(a[j]);
        Pending p{t, {}};
        for (size_t j = cut; j < a.size(); ++j) p.rest.push_back(a[j]);
        pend.push_back(std::move(p));
      } else {
        for (auto& w : a) emit(w);
      }
    }
    return out;
  }

  // Probe addresses: one random address in every granule of the window plus
  // its two neighbours.
  std::vector<uint64_t> probe_addrs() {
    std::vector<uint64_t> v;
    for (uint32_t gi = g_.win_first - 1; gi <= g_.win_first + g_.win_granules; ++gi)
      v.push_back((uint64_t(gi) << g_.buf_log2) + ((rng_() % (1u << g_.buf_log2)) & ~63ull));
    // The top of the 32-bit space (below the stack slices) and granule 1,
    // where a range that wraps past 4 GB would land.
    v.push_back(0xFFE00000ull + ((rng_() % 0x100000u) & ~63ull));
    v.push_back(0xFFF00000ull + ((rng_() % 0x80000u) & ~63ull));
    v.push_back(0x00100000ull + ((rng_() % 0x100000u) & ~63ull));
    return v;
  }

  std::mt19937_64& rng() { return rng_; }

private:
  GenConfig g_;
  std::mt19937_64 rng_;
  std::vector<uint32_t> act_tenants_;

  bool coin(double p) { return std::uniform_real_distribution<double>(0, 1)(rng_) < p; }
  uint32_t range(uint32_t lo, uint32_t hi) { return lo + uint32_t(rng_() % (hi - lo + 1)); }
  template <class T> const T& pick(const std::vector<T>& v) { return v[rng_() % v.size()]; }

  void pick_tenants() {
    act_tenants_.clear();
    std::vector<uint32_t> all(g_.tenants);
    for (uint32_t i = 0; i < g_.tenants; ++i) all[i] = i;
    std::shuffle(all.begin(), all.end(), rng_);
    uint32_t k = coin(0.2) ? g_.tenants : std::min(g_.active_tenants, g_.tenants);
    act_tenants_.assign(all.begin(), all.begin() + std::max<uint32_t>(2, k));
  }
  uint32_t tenant() { return pick(act_tenants_); }
  uint32_t other(uint32_t t) {
    for (int i = 0; i < 16; ++i) { uint32_t o = tenant(); if (o != t) return o; }
    return (t + 1) % g_.tenants;
  }

  uint64_t gbase(uint32_t gi) const { return uint64_t(g_.win_first + gi) << g_.buf_log2; }
  uint32_t perms() { uint32_t p = rng_() & 7; return p ? p : PERM_R; }
  uint32_t any_perms() { return rng_() & 7; }

  // An epoch value near the owner's current epoch, or a landmark.
  uint32_t epoch_near(uint32_t cur) {
    switch (rng_() % 8) {
    case 0: return cur;
    case 1: return cur + 1;
    case 2: return cur ? cur - 1 : 0;
    case 3: return cur + 2 + (rng_() % 4);
    case 4: return NO_EXPIRY;
    case 5: return 0;
    default: return cur + (rng_() % 3);
    }
  }

  // Ranges: aligned granules in the window.
  void aligned(uint32_t* base, uint32_t* size, uint32_t gi, uint32_t n) {
    *base = uint32_t(gbase(gi)); *size = n << g_.buf_log2;
  }
  void rand_range(uint32_t* base, uint32_t* size) {
    uint32_t gi = rng_() % g_.win_granules;
    uint32_t n = 1 + (rng_() % std::min<uint32_t>(3, g_.win_granules - gi));
    aligned(base, size, gi, n);
  }

  // Granules (window index) where `t` is an owner with others / the sole owner.
  std::vector<uint32_t> find(const Model& m, uint32_t t, int kind) {
    std::vector<uint32_t> v;
    for (uint32_t gi = 0; gi < g_.win_granules; ++gi) {
      uint32_t o = m.header(g_.win_first + gi).owners;
      bool mine = o & (1u << t);
      if ((kind == 0 && o == (1u << t)) ||           // sole owner
          (kind == 1 && mine && o != (1u << t)) ||   // co-owner
          (kind == 2 && o && !mine) ||               // someone else's
          (kind == 3 && !o) ||                       // unclaimed
          (kind == 4 && o && !mine && m.header(g_.win_first + gi).grant_perms &&
           m.header(g_.win_first + gi).grantee == t))   // someone else's, granted to t
        v.push_back(gi);
    }
    return v;
  }

  std::vector<Write> stage_all(uint32_t t, uint32_t base, uint32_t size, uint32_t owner,
                               uint32_t pr, uint32_t shared, uint32_t epoch,
                               uint32_t grantee, uint32_t joint, uint32_t confined) {
    std::vector<Write> v = {
      {R_BUF_BASE, base, t, 0}, {R_BUF_SIZE, size, t, 0}, {R_BUF_OWNER, owner, t, 0},
      {R_BUF_PERMS, pr, t, 0}, {R_BUF_SHARED, shared, t, 0}, {R_BUF_EPOCH, epoch, t, 0},
      {R_BUF_GRANTEE, grantee, t, 0}, {R_BUF_JOINT, joint, t, 0},
      {R_BUF_CONFINED, confined, t, 0},
    };
    std::shuffle(v.begin(), v.end(), rng_);   // staging order is free
    return v;
  }
  void commit(std::vector<Write>& v, uint32_t t, uint32_t value = 1) {
    v.push_back({R_BUF_COMMIT, value, t, 0});
  }

  std::vector<Write> action(const Model& m, uint32_t t) {
    std::vector<Write> v;
    uint32_t base, size;
    const uint32_t cur = m.epoch(t);
    int a;
    if (g_.flood && coin(0.05)) a = H_FLOOD;
    else if (coin(g_.hostile)) a = H_FOREIGN + int(rng_() % (H_FLOOD - H_FOREIGN));
    else {
      a = int(rng_() % (A_EPOCH_DOWN + 2));
      if (a == A_EPOCH_DOWN + 1) a = A_MINIMAL_STAGE;
    }
    // Valid actions that need state fall back to a claim when it is missing.
    auto sole = find(m, t, 0), co = find(m, t, 1), others = find(m, t, 2), free_ = find(m, t, 3);
    if ((a == A_REGRANT || a == A_PERMS_CHANGE || a == A_PARTIAL_RESTAGE || a == H_T6_ADD) && sole.empty()) a = A_CLAIM;
    if ((a == A_LEAVE || a == H_T6_DROP) && co.empty()) a = A_JOINT_CLAIM;
    if (a == H_LEAVE_LAST && sole.empty()) a = A_CLAIM;
    if (a == H_S1_CONFLICT && others.empty()) a = A_CLAIM;
    auto squatted = find(m, t, 4);
    if (a == H_SQUAT_VICTIM && squatted.empty()) a = A_GRANT;   // set one up for another tenant
    if ((a == A_CLAIM || a == A_JOINT_CLAIM || a == A_GRANT || a == A_CONFINED_GRANT) && !free_.empty() && coin(0.8)) {
      uint32_t gi = pick(free_);
      uint32_t n = 1;
      while (n < 3 && gi + n < g_.win_granules && !m.header(g_.win_first + gi + n).owners && coin(0.4)) ++n;
      aligned(&base, &size, gi, n);
    } else {
      rand_range(&base, &size);
    }
    ++act_cov[a];
    const uint32_t grantee = other(t);
    switch (a) {
    case A_CLAIM:
      v = stage_all(t, base, size, t, perms(), 0, epoch_near(cur), grantee, 0, 0); commit(v, t); break;
    case A_JOINT_CLAIM: {
      uint32_t j = (1u << other(t)) | (coin(0.3) ? (1u << other(t)) : 0);
      v = stage_all(t, base, size, t, perms(), 0, epoch_near(cur), grantee, j, coin(0.2)); commit(v, t); break;
    }
    case A_GRANT:
    case A_CONFINED_GRANT: {
      if (!sole.empty() && coin(0.5)) aligned(&base, &size, pick(sole), 1);
      v = stage_all(t, base, size, t, perms(), perms(), epoch_near(cur), grantee, 0, a == A_CONFINED_GRANT);
      commit(v, t); break;
    }
    case A_REGRANT: {   // S4: same owner set, new grant / epoch
      aligned(&base, &size, pick(sole), 1);
      v = stage_all(t, base, size, t, perms(), any_perms(), epoch_near(cur), coin(0.8) ? grantee : other(t), 0, coin(0.3));
      commit(v, t); break;
    }
    case A_PERMS_CHANGE: {
      aligned(&base, &size, pick(sole), 1);
      v = stage_all(t, base, size, t, any_perms(), 0, epoch_near(cur), grantee, 0, 0); commit(v, t); break;
    }
    case A_PARTIAL_RESTAGE: {   // rely on staging persisting across commits
      aligned(&base, &size, pick(sole), 1);
      v.push_back({R_BUF_BASE, base, t, 0});
      if (coin(0.5)) v.push_back({R_BUF_SHARED, any_perms(), t, 0});
      if (coin(0.5)) v.push_back({R_BUF_EPOCH, epoch_near(cur), t, 0});
      if (coin(0.3)) v.push_back({R_BUF_PERMS, perms(), t, 0});
      commit(v, t); break;
    }
    case A_LEAVE:
      aligned(&base, &size, pick(co), 1);
      v = {{R_BUF_BASE, base, t, 0}, {R_BUF_SIZE, size, t, 0}, {R_BUF_LEAVE, t, t, 0}}; break;
    case A_EPOCH_UP:   v = {{R_EPOCH, cur + 1 + uint32_t(rng_() % 3), t, 0}}; break;
    case A_EPOCH_EQ:   v = {{R_EPOCH, cur, t, 0}}; break;
    case A_EPOCH_DOWN: v = {{R_EPOCH, cur ? uint32_t(rng_() % cur) : 0, t, 0}}; break;
    case H_FOREIGN:
      v = stage_all(t, base, size, other(t), perms(), any_perms(), epoch_near(cur), grantee, 0, 0); commit(v, t); break;
    case H_OWNER_ANY:
      v = stage_all(t, base, size, OWNER_ANY, perms(), 0, epoch_near(cur), grantee, 0, 0); commit(v, t); break;
    case H_SQUAT_VICTIM:   // the victim claims what it believes is free; it is
                           // another tenant's, granted to the victim
      aligned(&base, &size, pick(squatted), 1);
      v = stage_all(t, base, size, t, perms(), coin(0.5) ? perms() : 0, epoch_near(cur), grantee, 0, coin(0.5));
      commit(v, t);
      for (int k = int(rng_() % 3); k > 0; --k) v.push_back({R_EPOCH, cur + uint32_t(k), t, 0});
      break;
    case H_FLOOD: {
      rand_range(&base, &size);
      size = uint32_t(g_.big_range_max) << g_.buf_log2;
      v = stage_all(t, base, size, t, perms(), 0, epoch_near(cur), grantee, 0, 0);
      for (uint32_t k = 0; k < g_.flood_commits; ++k) commit(v, t);
      break;
    }
    case A_ACK:
      v = {{Q_ERROR_OFF, coin(0.9) ? Q_ERR_SETUP_REFUSED : uint32_t(rng_() & ~Q_ERR_SETUP_REFUSED), t, 0, false, true}};
      break;
    case H_S1_CONFLICT:
      aligned(&base, &size, pick(others), 1);
      v = stage_all(t, base, size, t, perms(), 0, epoch_near(cur), grantee, 0, 0); commit(v, t); break;
    case H_T6_DROP:   // a co-owner re-claims alone
      aligned(&base, &size, pick(co), 1);
      v = stage_all(t, base, size, t, perms(), 0, epoch_near(cur), grantee, 0, 0); commit(v, t); break;
    case H_T6_ADD:    // the sole owner adds a co-owner
      aligned(&base, &size, pick(sole), 1);
      v = stage_all(t, base, size, t, perms(), 0, epoch_near(cur), grantee, 1u << other(t), 0); commit(v, t); break;
    case H_GRANT_JOINT:
      v = stage_all(t, base, size, t, perms(), perms(), epoch_near(cur), grantee,
                    coin(0.8) ? (1u << other(t)) : (1u << t), coin(0.5)); commit(v, t); break;
    case H_BAD_GRANTEE:
      v = stage_all(t, base, size, t, perms(), perms(), epoch_near(cur), g_.tenants + (rng_() % 8), 0, 0); commit(v, t); break;
    case H_GRANTEE_ANY:
      v = stage_all(t, base, size, t, perms(), perms(), epoch_near(cur), OWNER_ANY, 0, 0); commit(v, t); break;
    case H_GRANT_SELF:
      v = stage_all(t, base, size, t, perms(), perms(), epoch_near(cur), t, 0, coin(0.5)); commit(v, t); break;
    case H_CONFINED_NO_GRANT:
      v = stage_all(t, base, size, t, perms(), 0, epoch_near(cur), grantee, 0, 1 + (rng_() % 3)); commit(v, t); break;
    case H_BAD_JOINT:
      v = stage_all(t, base, size, t, perms(), coin(0.5) ? perms() : 0, epoch_near(cur), grantee,
                    (1u << (g_.tenants + (rng_() % 8))) | (coin(0.5) ? (1u << other(t)) : 0), 0);
      commit(v, t); break;
    case H_LEAVE_OTHER: {   // name a tenant that could leave: a co-owner of a joint granule
      uint32_t o = other(t);
      auto oc = find(m, o, 1);
      if (!oc.empty() && coin(0.7)) aligned(&base, &size, pick(oc), 1);
      v = {{R_BUF_BASE, base, t, 0}, {R_BUF_SIZE, size, t, 0}, {R_BUF_LEAVE, o, t, 0}}; break;
    }
    case H_LEAVE_NONOWNER: {
      if (!others.empty()) aligned(&base, &size, pick(others), 1);
      v = {{R_BUF_BASE, base, t, 0}, {R_BUF_SIZE, size, t, 0}, {R_BUF_LEAVE, t, t, 0}}; break;
    }
    case H_LEAVE_LAST:
      aligned(&base, &size, pick(sole), 1);
      v = {{R_BUF_BASE, base, t, 0}, {R_BUF_SIZE, size, t, 0}, {R_BUF_LEAVE, t, t, 0}}; break;
    case H_LEAVE_UNCLAIMED:
      if (!free_.empty()) aligned(&base, &size, pick(free_), 1);
      v = {{R_BUF_BASE, base, t, 0}, {R_BUF_SIZE, size, t, 0}, {R_BUF_LEAVE, t, t, 0}}; break;
    case H_REVOKE_OWNER:
      v = {{R_REVOKE_OWNER, coin(0.5) ? other(t) : t, t, 0}};
      if (coin(0.7)) v.push_back({R_EPOCH, epoch_near(cur), t, 0});
      break;
    case H_UNUSED_OFFSET:
      v = {{uint32_t(0x30D + rng_() % (R_WIN_END - 0x30D)), uint32_t(rng_()), t, 0}}; break;
    case H_ZERO_SIZE:
      v = stage_all(t, base, 0, t, perms(), 0, epoch_near(cur), grantee, 0, 0);
      if (coin(0.5)) commit(v, t); else v.push_back({R_BUF_LEAVE, t, t, 0});
      break;
    case H_UNALIGNED: {
      uint32_t off = uint32_t(rng_() % (1u << g_.buf_log2));
      uint32_t sz = 1 + uint32_t(rng_() % (3u << g_.buf_log2));
      v = stage_all(t, base + off, sz, t, perms(), coin(0.3) ? perms() : 0, epoch_near(cur), grantee, 0, 0);
      commit(v, t); break;
    }
    case H_STRADDLE: {   // a few bytes either side of a granule boundary
      uint32_t b = base + (1u << g_.buf_log2) - 1 - uint32_t(rng_() % 64);
      v = stage_all(t, b, 2 + uint32_t(rng_() % 128), t, perms(), 0, epoch_near(cur), grantee, 0, 0);
      commit(v, t); break;
    }
    case H_BIG_RANGE: {   // covers the whole window and beyond
      uint32_t b = uint32_t(gbase(0)) - (1u << g_.buf_log2);
      v = stage_all(t, b, (1 + rng_() % g_.big_range_max) << g_.buf_log2, t, perms(), 0, epoch_near(cur), grantee, 0, 0);
      commit(v, t); break;
    }
    case H_COMMIT_VALUE0:
      v = stage_all(t, base, size, t, perms(), 0, epoch_near(cur), grantee, 0, 0); commit(v, t, 0); break;
    case H_PAST_4G: {   // base in the top granules, end past 2^32
      uint32_t b = 0xFFE00000u + uint32_t(rng_() % 0x100000u) + (coin(0.5) ? 0x100000u : 0);
      uint32_t sz = (coin(0.5) ? 0x200000u : 0x100000u) + uint32_t(rng_() % 0x300000u);
      if (coin(0.2)) { b = 0x00080000u; sz = 0xFFFFFFFFu; }   // whole space, 4097 granules
      v = stage_all(t, b, sz, t, perms(), 0, epoch_near(cur), grantee, 0, 0);
      if (coin(0.7)) commit(v, t); else v.push_back({R_BUF_LEAVE, t, t, 0});
      break;
    }
    case H_WINDOW_READ:   // a tenant tries to read the checker's state back
      v = {{uint32_t(R_WIN_BEGIN + rng_() % (R_WIN_END - R_WIN_BEGIN)), 0, t, 0, true}};
      break;
    case A_MINIMAL_STAGE: {   // whatever was never staged keeps its reset value
      std::vector<Write> all = stage_all(t, base, size, t, perms(), coin(0.5) ? perms() : 0,
                                         epoch_near(cur), grantee, 0, coin(0.3));
      for (auto& w : all)
        if (w.addr == R_BUF_BASE || w.addr == R_BUF_SIZE || w.addr == R_BUF_OWNER || coin(0.4))
          v.push_back(w);
      commit(v, t); break;
    }
    case H_EPOCH_WIDE:
      if (coin(0.5)) {
        v = {{R_EPOCH, 0x10000u + uint32_t(rng_() % 4), t, 0}};
      } else {
        v = stage_all(t, base, size, t, perms(), perms(), coin(0.5) ? 0x10000u + cur : 0xFFFFu, grantee, 0, 0);
        commit(v, t);
      }
      break;
    }
    // A runtime that sees its queue's error mostly acknowledges it before its
    // next action; the rest of the time the action runs into the held queue.
    if (m.faulted(t) && a != A_ACK && coin(0.7))
      v.insert(v.begin(), Write{Q_ERROR_OFF, Q_ERR_SETUP_REFUSED, t, 0, false, true});
    // Most writes back to back; some with idle cycles (RTL timing).
    for (auto& w : v) w.gap = coin(0.6) ? 0 : uint8_t(rng_() % 6);
    return v;
  }
};

}  // namespace dcrfuzz
