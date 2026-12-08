// Reference model of the checker's DCR setup interface and its access rule.
//
// Written from playground_2626/checker_operations.md ("the rules as built"),
// not from the SimX or RTL sources, so that a disagreement between this file
// and an implementation means something. Where the document is silent the
// choice made here is marked SPEC-GAP(n) and listed in README.md; each one was
// settled against the implementations and the outcome is recorded there.
//
// Standalone: no Vortex headers. Register offsets and constants are repeated
// here on purpose (and checked against VX_types.h by the drivers).

#pragma once

#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace dcrfuzz {

// ---- register map (VX_types.toml [dcr_checker]) ----
enum : uint32_t {
  R_BUF_BASE     = 0x300,
  R_BUF_SIZE     = 0x301,
  R_BUF_OWNER    = 0x302,
  R_BUF_PERMS    = 0x303,
  R_BUF_EPOCH    = 0x304,
  R_BUF_COMMIT   = 0x305,
  R_EPOCH        = 0x306,
  R_BUF_SHARED   = 0x307,
  R_REVOKE_OWNER = 0x308,   // retired: ignored
  R_BUF_JOINT    = 0x309,
  R_BUF_CONFINED = 0x30A,
  R_BUF_LEAVE    = 0x30B,
  R_BUF_GRANTEE  = 0x30C,
  R_WIN_BEGIN    = 0x300,
  R_WIN_END      = 0x340,
};

// The command processor's per-queue error word (Q_ERROR, queue offset 0x2C).
// A refused commit sets Q_ERR_SETUP_REFUSED on the issuing queue; until the
// host acknowledges by writing the bit back (write one to clear), the CP
// completes that queue's later commands without executing them.
constexpr uint32_t Q_ERROR_OFF = 0x2C;
constexpr uint32_t Q_ERR_SETUP_REFUSED = 1u << 0;

constexpr uint32_t PERM_R = 1, PERM_W = 2, PERM_X = 4, PERM_ALL = 7;
constexpr uint32_t OWNER_ANY  = 0xFFFFFFFFu;
constexpr uint32_t NO_EXPIRY  = 0xFFFFFFFFu;

// Mutations: a rule switched off, for the control runs (brief §3.D). A
// mutated model plays the part of a buggy implementation; the harness must
// catch it.
enum Mutation : uint32_t {
  MUT_NONE            = 0,
  MUT_NO_D2           = 1u << 0,  // foreign BUF_OWNER accepted
  MUT_NO_S1           = 1u << 1,  // claim over a claimed granule accepted
  MUT_NONSOLE_GRANT   = 1u << 2,  // a grant on a joint granule/claim accepted
  MUT_EPOCH_NONMONO   = 1u << 3,  // EPOCH accepts any value (can go down)
  MUT_NONOWNER_LEAVE  = 1u << 4,  // a leave by a non-owner is accepted (no-op)
  MUT_PARTIAL_INSTALL = 1u << 5,  // commit installs the granules that pass
  MUT_LEAVE_OTHER     = 1u << 6,  // BUF_LEAVE may remove another tenant (value != issuer)
  MUT_REVOKE_OWNER    = 1u << 7,  // retired REVOKE_OWNER honoured: EPOCH bumps its tenant
  MUT_GRANTEE_ANY     = 1u << 8,  // a grant serves any non-owner (pre-v2 semantics)
  MUT_SHARED_STAGING  = 1u << 9,  // one staging set for every issuer (no D3)
  MUT_NO_STICKY       = 1u << 10, // a refused commit raises no queue error (the claim squat)
  MUT_STICKY_GLOBAL   = 1u << 11, // a refused commit faults every queue
  MUT_STICKY_NO_HOLD  = 1u << 12, // the error is raised but later commands still run
  MUT_OUTCOME_SILENT  = 1u << 13, // a refused COMMIT/LEAVE reports as installed (pre-fix)
};

struct Header {
  uint32_t owners = 0;      // bitmask, empty = unclaimed
  uint32_t perms = 0;
  uint32_t grantee = 0;
  uint32_t grant_perms = 0;
  uint32_t grant_epoch = 0;
  bool     confined = false;
  bool operator==(const Header& o) const {
    return owners == o.owners && perms == o.perms && grantee == o.grantee &&
           grant_perms == o.grant_perms && grant_epoch == o.grant_epoch &&
           confined == o.confined;
  }
};

// SPEC-GAP(9): staging resets to zero except BUF_EPOCH, which resets to
// NO_EXPIRY (SimX Claim{}; RTL to be confirmed by the RTL harness).
struct Staging {
  uint32_t base = 0, size = 0, owner = 0, perms = 0, epoch = NO_EXPIRY;
  uint32_t shared = 0, joint = 0, confined = 0, grantee = 0;
};

// Counters, named after the implementations' (SimX PerfStats / RTL cnt_*).
struct Counters {
  uint64_t claims = 0;            // commits installed
  uint64_t headers_written = 0;   // granules those commits wrote
  uint64_t reclaimed = 0;         // granules re-committed by their sole owner (S4)
  uint64_t rejected = 0;          // commits refused by S1/S4/T6/grant rules
  uint64_t aliased = 0;           // commits refused for a header-store alias
  uint64_t foreign = 0;           // commits refused by D2
  uint64_t unaligned = 0;         // installed commits with unaligned base/size
  uint64_t epoch_bumps = 0;       // EPOCH writes applied
  uint64_t leaves = 0;
  uint64_t leaves_refused = 0;
  uint64_t leave_granules = 0;    // granules applied leaves rewrote (R1 mapping)
  uint64_t window_reads = 0;      // CMD_DCR_READs of the checker window (all refused, D5)
  uint64_t faulted_queues = 0;    // queues whose Q_ERROR holds Q_ERR_SETUP_REFUSED (a mask, CP only)
  // The checker's per-issuer outcome (VX_checker_dcr setup_seq/setup_refused):
  // 2 bits per issuer counting its resolved COMMIT/LEAVE writes mod 4, and a
  // mask of issuers whose latest one was refused.
  uint64_t setup_seq = 0;
  uint64_t setup_refused = 0;
  bool operator==(const Counters& o) const {
    return std::memcmp(this, &o, sizeof(*this)) == 0;
  }
};

// Which rule decided an operation: the coverage table (brief §3.E).
enum Rule : int {
  // commit outcomes
  C_FOREIGN_D2, C_ZERO_SIZE, C_INVALID_JOINT, C_GRANT_WITH_JOINT,
  C_GRANT_BAD_GRANTEE, C_S1_CLAIMED_OTHER, C_T6_OWNERSET_CHANGE, C_ALIAS,
  C_SELF_ALIAS, C_OK_CLAIM, C_OK_REGRANT, C_OK_MIXED, C_OK_WITH_GRANT, C_OK_CONFINED,
  C_CONFINED_DROPPED, C_UNALIGNED, C_JOINT_OK, C_GRANT_SELF,
  // leave outcomes
  L_NOT_ISSUER, L_UNCLAIMED, L_NOT_OWNER, L_LAST_OWNER, L_ZERO_SIZE, L_OK,
  // epoch
  E_UP, E_EQUAL, E_DOWN,
  // the CP's sticky error on a refused commit
  Q_FAULT_SET, Q_CMD_FAILED, Q_ACK_CLEARS, Q_ACK_IDLE,
  // misc writes
  W_REVOKE_OWNER, W_UNUSED, W_STAGE, W_WINDOW_READ,
  // judge outcomes
  J_UNCLAIMED_ALLOW, J_UNCLAIMED_DENY, J_OWNER_ALLOW, J_OWNER_DENY,
  J_OWNER_TAINT, J_GRANT_ALLOW, J_GRANT_CONFINED, J_GRANT_EXPIRED,
  J_GRANT_PERM_DENY, J_NOT_GRANTEE, J_NO_GRANT,
  RULE_COUNT
};

inline const char* rule_name(int r) {
  static const char* n[] = {
    "commit: foreign owner refused (D2)", "commit: zero-size range",
    "commit: joint bits naming no tenant ignored", "commit: grant with BUF_JOINT refused",
    "commit: grant to invalid grantee refused", "commit: claimed by other refused (S1)",
    "commit: owner-set change refused (T6)", "commit: header-store alias refused",
    "commit: span > store entries refused (F1)", "commit: fresh claim installed", "commit: sole-owner re-commit (S4)",
    "commit: claim+re-commit mixed range", "commit: installed with grant",
    "commit: installed confined grant", "commit: confined bit dropped (no grant)",
    "commit: unaligned counted", "commit: joint claim installed",
    "commit: grant to self installed",
    "leave: value != issuer refused", "leave: unclaimed granule refused",
    "leave: issuer not an owner refused", "leave: last owner refused",
    "leave: zero-size range", "leave: applied",
    "epoch: advanced", "epoch: equal ignored", "epoch: lower ignored",
    "queue: refused commit raises the sticky error", "queue: command failed while faulted",
    "queue: acknowledge clears the error", "queue: acknowledge with no error",
    "write: REVOKE_OWNER ignored", "write: unused offset ignored", "write: staging",
    "read: checker window refused (D5)",
    "judge: unclaimed allow", "judge: unclaimed deny", "judge: owner allow",
    "judge: owner perm deny", "judge: joint owner taints", "judge: grantee allow",
    "judge: confined grant taints", "judge: grant expired (epoch)",
    "judge: grantee perm deny", "judge: grant names another", "judge: no grant",
  };
  static_assert(sizeof(n) / sizeof(n[0]) == RULE_COUNT, "rule names");
  return n[r];
}

// Spec-literal readings of the SPEC-GAPs that the first run against SimX
// showed to matter. Default (0): the gap is settled as the implementations
// do it. A bit set: the model takes the first reading written from the
// document instead, to reproduce and attribute the first-run disagreements.
enum Literal : uint32_t {
  LIT_G3 = 1u << 3,   // joint bits naming no tenant: refuse the commit
  LIT_G4 = 1u << 4,   // any non-zero BUF_JOINT with a grant: refuse
  LIT_G5 = 1u << 5,   // zero size: commit checks D2 first; leave is silent
  LIT_G8 = 1u << 8,   // unaligned counted only on an installed commit
  LIT_G9 = 1u << 9,   // staged BUF_EPOCH resets to 0
};

// Known RTL deviations (findings R1, R2, ... in the report). The RTL harness
// can tell the model to reproduce one, so fuzzing carries on past a reported
// finding instead of hitting it on every sequence. Never set for SimX.
enum RtlCompat : uint32_t {
  RTL_GRANTEE_TRUNC = 1u << 2,   // R2: BUF_GRANTEE is kept mod 2^3, never refused
  RTL_EPOCH16       = 1u << 3,   // R3: epochs and grant epochs are kept mod 2^16
  RTL_WRAP32        = 1u << 4,   // R4: a range's end is computed mod 2^32 and wraps
  RTL_LEAVE_CNT     = 1u << 5,   // R5: leaves_refused may under-count (harness only)
};

struct Config {
  uint32_t rtl = 0;
  uint32_t literal = 0;
  uint32_t tenants = 8;
  uint32_t buf_log2 = 20;
  uint32_t default_perms = PERM_ALL;
  uint32_t header_entries = 0;   // 0 = no aliasing (design point)
  uint32_t mutations = MUT_NONE;
  bool     cp_sticky = false;    // model the CP above the checker (the sticky error)
};

class Model {
public:
  explicit Model(const Config& c) : cfg_(c) {
    stage_.resize(cfg_.tenants);
    revoke_owner_.resize(cfg_.tenants);
    for (uint32_t i = 0; i < cfg_.tenants; ++i) revoke_owner_[i] = i;
    if (lit(LIT_G9)) for (auto& st : stage_) st.epoch = 0;
    epoch_.assign(cfg_.tenants, 0);
  }

  bool faulted(uint32_t q) const { return (cnt_.faulted_queues >> q) & 1; }

  // The host acknowledges queue q's error: a write of `bits` to its Q_ERROR.
  int ack(uint32_t q, uint32_t bits) {
    if (!cfg_.cp_sticky || q >= cfg_.tenants) return hit(W_UNUSED);
    if (!(bits & Q_ERR_SETUP_REFUSED) || !faulted(q)) return hit(Q_ACK_IDLE);
    cnt_.faulted_queues &= ~(uint64_t(1) << q);
    return hit(Q_ACK_CLEARS);
  }

  const Config& config() const { return cfg_; }
  const Counters& counters() const { return cnt_; }
  const uint64_t* coverage() const { return cov_; }
  uint32_t epoch(uint32_t t) const { return epoch_[t]; }

  Header header(uint64_t granule) const {
    auto it = hdr_.find(granule);
    return it == hdr_.end() ? Header{} : it->second;
  }
  const std::map<uint64_t, Header>& headers() const { return hdr_; }

  // A CMD_DCR_READ of the checker window from any queue: refused (D5), no
  // state change. (Reads elsewhere are outside this model.)
  int read(uint32_t addr, uint32_t issuer) {
    (void)addr;
    if (hold(issuer)) return hit(Q_CMD_FAILED);
    ++cnt_.window_reads;
    return hit(W_WINDOW_READ);
  }

  // One DCR write from queue `issuer`. Returns the rule that decided it.
  int write(uint32_t addr, uint32_t value, uint32_t issuer) {
    if (issuer >= cfg_.tenants) return hit(W_UNUSED);   // no such queue
    if (hold(issuer)) return hit(Q_CMD_FAILED);
    Staging& s = stage_[mut(MUT_SHARED_STAGING) ? 0 : issuer];
    switch (addr) {
    case R_BUF_BASE:     s.base = value;     return hit(W_STAGE);
    case R_BUF_SIZE:     s.size = value;     return hit(W_STAGE);
    case R_BUF_OWNER:    s.owner = value;    return hit(W_STAGE);
    case R_BUF_PERMS:    s.perms = value;    return hit(W_STAGE);
    case R_BUF_EPOCH:    s.epoch = value;    return hit(W_STAGE);
    case R_BUF_SHARED:   s.shared = value;   return hit(W_STAGE);
    case R_BUF_JOINT:    s.joint = value;    return hit(W_STAGE);
    case R_BUF_CONFINED: s.confined = value; return hit(W_STAGE);
    case R_BUF_GRANTEE:  s.grantee = value;  return hit(W_STAGE);
    case R_BUF_COMMIT: {   // SPEC-GAP(1): any value commits
      const uint64_t before = refusals();
      const int r = commit(issuer);
      // Pre-fix (MUT_OUTCOME_SILENT) nobody learns of a refusal, so nothing faults.
      const bool refused = refusals() != before && !mut(MUT_OUTCOME_SILENT);
      resolve(issuer, refused);
      if (refused) fault(issuer);
      return r;
    }
    case R_BUF_LEAVE: {
      const uint64_t before = cnt_.leaves_refused;
      const int r = leave(value, issuer);
      resolve(issuer, cnt_.leaves_refused != before && !mut(MUT_OUTCOME_SILENT));
      return r;
    }
    case R_EPOCH:        return set_epoch(mut(MUT_REVOKE_OWNER) ? revoke_owner_[issuer] : issuer, value);
    case R_REVOKE_OWNER:
      if (mut(MUT_REVOKE_OWNER) && value < cfg_.tenants) revoke_owner_[issuer] = value;
      return hit(W_REVOKE_OWNER);
    default:             return hit(W_UNUSED);
    }
  }

  // The access rule. `need` is one of PERM_R/W/X. `taint` gets the
  // contributors the access adds to the reader's taint (reads and fetches).
  bool judge(uint32_t eid, uint64_t addr, uint32_t need, uint32_t* taint,
             bool count = true) {
    const Header h = header(addr >> cfg_.buf_log2);
    *taint = 0;
    const uint32_t me = 1u << eid;
    if (h.owners == 0) {
      bool ok = (cfg_.default_perms & need) != 0;
      if (count) hit(ok ? J_UNCLAIMED_ALLOW : J_UNCLAIMED_DENY);
      return ok;
    }
    if (h.owners & me) {
      bool ok = (h.perms & need) != 0;
      if (ok && need != PERM_W) *taint = h.owners & ~me;
      if (count) hit(ok ? (*taint ? J_OWNER_TAINT : J_OWNER_ALLOW) : J_OWNER_DENY);
      return ok;
    }
    if (h.grant_perms == 0) { if (count) hit(J_NO_GRANT); return false; }
    if (h.grantee != eid && !mut(MUT_GRANTEE_ANY)) { if (count) hit(J_NOT_GRANTEE); return false; }
    if (!(h.grant_perms & need)) { if (count) hit(J_GRANT_PERM_DENY); return false; }
    const uint32_t owner = lowest(h.owners);
    if (epoch_[owner] > h.grant_epoch) { if (count) hit(J_GRANT_EXPIRED); return false; }
    if (h.confined && need != PERM_W) *taint = h.owners;
    if (count) hit(h.confined ? J_GRANT_CONFINED : J_GRANT_ALLOW);
    return true;
  }

  // Granules a staged range covers: [first, last]. SPEC-GAP(2): outward
  // rounding; a zero size covers nothing; the end is computed in 64 bits.
  bool range(const Staging& s, uint64_t* first, uint64_t* last) const {
    if (s.size == 0) return false;
    *first = uint64_t(s.base) >> cfg_.buf_log2;
    uint64_t end = uint64_t(s.base) + s.size - 1;
    if (cfg_.rtl & RTL_WRAP32) end &= 0xFFFFFFFFull;
    *last  = end >> cfg_.buf_log2;
    return true;
  }
  // The granules of [first, last], wrapping through the top of the 32-bit
  // granule space when last < first (only under RTL_WRAP32).
  std::vector<uint64_t> granules(uint64_t first, uint64_t last) const {
    std::vector<uint64_t> v;
    const uint64_t top = (uint64_t(1) << (32 - cfg_.buf_log2)) - 1;
    if (last >= first) { for (uint64_t g = first; g <= last; ++g) v.push_back(g); }
    else { for (uint64_t g = first; g <= top; ++g) v.push_back(g); for (uint64_t g = 0; g <= last; ++g) v.push_back(g); }
    return v;
  }

  const Staging& staging(uint32_t t) const { return stage_[t]; }

private:
  static uint32_t lowest(uint32_t m) { uint32_t i = 0; while (!(m & 1)) { m >>= 1; ++i; } return i; }
  int hit(int r) { ++cov_[r]; return r; }
  uint64_t refusals() const { return cnt_.rejected + cnt_.aliased + cnt_.foreign; }
  // Every COMMIT and LEAVE resolves exactly once, to its issuer. A zero-size
  // commit installs nothing and is not a refusal.
  void resolve(uint32_t q, bool refused) {
    const uint64_t seq = ((cnt_.setup_seq >> (2 * q)) + 1) & 3;
    cnt_.setup_seq = (cnt_.setup_seq & ~(uint64_t(3) << (2 * q))) | (seq << (2 * q));
    cnt_.setup_refused = (cnt_.setup_refused & ~(uint64_t(1) << q)) | (uint64_t(refused) << q);
  }
  // Commands of a faulted queue complete without effect.
  bool hold(uint32_t q) const {
    return cfg_.cp_sticky && faulted(q) && !mut(MUT_STICKY_NO_HOLD);
  }
  void fault(uint32_t q) {
    if (!cfg_.cp_sticky || mut(MUT_NO_STICKY)) return;
    const uint64_t all = (uint64_t(1) << cfg_.tenants) - 1;
    cnt_.faulted_queues |= mut(MUT_STICKY_GLOBAL) ? all : (uint64_t(1) << q);
    hit(Q_FAULT_SET);
  }
  bool mut(uint32_t m) const { return (cfg_.mutations & m) != 0; }
  bool lit(uint32_t m) const { return (cfg_.literal & m) != 0; }

  int commit(uint32_t issuer) {
    const Staging s = stage_[mut(MUT_SHARED_STAGING) ? 0 : issuer];
    uint64_t first, last;
    // SPEC-GAP(5): a zero-size commit is a no-op, checked first, counted nowhere.
    if (!lit(LIT_G5) && !range(s, &first, &last)) { return hit(C_ZERO_SIZE); }
    if (s.owner != issuer && !mut(MUT_NO_D2)) { ++cnt_.foreign; return hit(C_FOREIGN_D2); }
    if (!range(s, &first, &last)) { return hit(C_ZERO_SIZE); }
    const uint32_t tmask = (1u << cfg_.tenants) - 1;
    const uint32_t ownerbit = (s.owner < cfg_.tenants) ? (1u << s.owner) : 0;
    // SPEC-GAP(3): BUF_JOINT bits that name no tenant are ignored (masked).
    if (s.joint & ~tmask) {
      if (lit(LIT_G3)) { ++cnt_.rejected; return hit(C_INVALID_JOINT); }
      hit(C_INVALID_JOINT);
    }
    const uint32_t owners = ownerbit | (s.joint & tmask);
    const uint32_t gperms = s.shared & PERM_ALL;
    const bool grant = gperms != 0;
    // SPEC-GAP(4): "a grant together with BUF_JOINT is refused" is applied as
    // the invariant it protects: a grant only when the owner set is {issuer}.
    // BUF_JOINT = {issuer} or naming only non-tenants is therefore accepted.
    if (grant && (lit(LIT_G4) ? s.joint != 0 : owners != ownerbit) && !mut(MUT_NONSOLE_GRANT)) { ++cnt_.rejected; return hit(C_GRANT_WITH_JOINT); }
    const uint32_t grantee = (cfg_.rtl & RTL_GRANTEE_TRUNC) ? (s.grantee & (cfg_.tenants - 1)) : s.grantee;
    if (grant && grantee >= cfg_.tenants) { ++cnt_.rejected; return hit(C_GRANT_BAD_GRANTEE); }
    // SPEC-GAP(8): alignment is counted once the commit passes authorship and
    // the grant checks, whether or not the granule checks then refuse it.
    const bool unaligned = (s.base & gmask()) || (s.size & gmask());
    if (unaligned && !lit(LIT_G8)) { ++cnt_.unaligned; hit(C_UNALIGNED); }

    // F1 (found by this fuzzer, fixed on dcr-fuzz): a claim spanning more
    // granules than the header store has entries would alias with itself;
    // refused whole as an alias, before the per-granule checks.
    const bool wrapped = last < first;   // RTL_WRAP32 only; the RTL's span test sees a huge span
    if ((wrapped && cfg_.header_entries) || (!wrapped && last - first + 1 > entries())) {
      ++cnt_.aliased; return hit(C_SELF_ALIAS);
    }
    const std::vector<uint64_t> span = granules(first, last);

    // Check every granule before writing any (all or nothing).
    bool any_claim = false, any_regrant = false;
    int refuse = -1;
    std::vector<uint64_t> ok_granules;
    for (uint64_t g : span) {
      const Header h = header(g);
      int why = -1;
      if (h.owners == 0) {
        any_claim = true;
      } else if (h.owners == (1u << issuer) && owners == h.owners) {
        any_regrant = true;
      } else if (mut(MUT_NO_S1) && !(h.owners & (1u << issuer))) {
        any_claim = true;   // mutant: a foreign claimed granule taken over
      } else {
        why = (h.owners & (1u << issuer)) ? C_T6_OWNERSET_CHANGE : C_S1_CLAIMED_OTHER;
      }
      if (why < 0 && alias(g)) why = C_ALIAS;
      if (why >= 0) { if (refuse < 0) refuse = why; continue; }
      ok_granules.push_back(g);
    }
    if (refuse >= 0 && !(mut(MUT_PARTIAL_INSTALL) && !ok_granules.empty())) {
      if (refuse == C_ALIAS) ++cnt_.aliased; else ++cnt_.rejected;
      return hit(refuse);
    }
    Header nh;
    nh.owners = owners;
    nh.perms = s.perms & PERM_ALL;
    if (grant) {
      nh.grant_perms = gperms;
      nh.grantee = grantee;
      nh.grant_epoch = (cfg_.rtl & RTL_EPOCH16) ? (s.epoch & 0xFFFF) : s.epoch;
      nh.confined = s.confined != 0;   // SPEC-GAP(6): any non-zero value
    }
    for (uint64_t g : ok_granules) {
      if (header(g).owners != 0) ++cnt_.reclaimed;
      hdr_[g] = nh;
      tag_[entry(g)] = g;
      ++cnt_.headers_written;
    }
    ++cnt_.claims;
    if (unaligned && lit(LIT_G8)) { ++cnt_.unaligned; hit(C_UNALIGNED); }
    if (refuse >= 0) hit(refuse);   // mutant partial install still notes the rule
    if (grant && grantee == issuer) hit(C_GRANT_SELF);
    if (!grant && s.confined) hit(C_CONFINED_DROPPED);
    if (grant) hit(nh.confined ? C_OK_CONFINED : C_OK_WITH_GRANT);
    if (s.joint & ~ownerbit) hit(C_JOINT_OK);
    return hit(any_claim && any_regrant ? C_OK_MIXED : any_regrant ? C_OK_REGRANT : C_OK_CLAIM);
  }

  int leave(uint32_t eid, uint32_t issuer) {
    if (eid != issuer && !(mut(MUT_LEAVE_OTHER) && eid < cfg_.tenants)) { ++cnt_.leaves_refused; return hit(L_NOT_ISSUER); }
    const Staging& s = stage_[mut(MUT_SHARED_STAGING) ? 0 : issuer];
    issuer = eid;   // the tenant leaving (== issuer unless mutated)
    uint64_t first, last;
    // SPEC-GAP(5): a zero-size leave is refused and counted.
    if (!range(s, &first, &last)) {
      if (!lit(LIT_G5)) ++cnt_.leaves_refused;
      return hit(L_ZERO_SIZE);
    }
    const uint32_t me = 1u << issuer;
    const std::vector<uint64_t> span = granules(first, last);
    for (uint64_t g : span) {
      const Header h = header(g);
      int why = -1;
      if (h.owners == 0) why = L_UNCLAIMED;
      else if (!(h.owners & me)) why = mut(MUT_NONOWNER_LEAVE) ? -1 : L_NOT_OWNER;
      else if (h.owners == me) why = L_LAST_OWNER;
      if (why >= 0) { ++cnt_.leaves_refused; return hit(why); }
    }
    for (uint64_t g : span) { hdr_[g].owners &= ~me; ++cnt_.leave_granules; }
    ++cnt_.leaves;
    return hit(L_OK);
  }

  int set_epoch(uint32_t issuer, uint32_t v) {
    if (cfg_.rtl & RTL_EPOCH16) v &= 0xFFFF;
    const uint32_t cur = epoch_[issuer];
    if (v > cur || (mut(MUT_EPOCH_NONMONO) && v != cur)) {
      int r = v > cur ? E_UP : E_DOWN;
      epoch_[issuer] = v; ++cnt_.epoch_bumps; return hit(r);
    }
    return hit(v == cur ? E_EQUAL : E_DOWN);   // SPEC-GAP(7): ignored writes not counted
  }

  uint64_t gmask() const { return (uint64_t(1) << cfg_.buf_log2) - 1; }
  // The store: direct-mapped and tagged, header_entries entries, or (0) one
  // per granule of the 32-bit address space.
  uint64_t entries() const {
    return cfg_.header_entries ? cfg_.header_entries : (uint64_t(1) << (32 - cfg_.buf_log2));
  }
  uint64_t entry(uint64_t g) const { return g & (entries() - 1); }
  bool alias(uint64_t g) const {
    auto it = tag_.find(entry(g));
    return it != tag_.end() && it->second != g;
  }

  Config cfg_;
  std::vector<Staging> stage_;
  std::vector<uint32_t> epoch_;
  std::vector<uint32_t> revoke_owner_;   // MUT_REVOKE_OWNER only
  std::map<uint64_t, Header> hdr_;
  std::map<uint64_t, uint64_t> tag_;
  Counters cnt_;
  uint64_t cov_[RULE_COUNT] = {};
};

}  // namespace dcrfuzz
