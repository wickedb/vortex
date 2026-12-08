// Unit tests for the reference model: the setup and access cases of the RTL
// directed testbench (hw/unittest/mem_checker/main.cpp), replayed against the
// model with the same expectations. Cases that test the datapath rather than
// the rules (IO bypass, verdict held across latency/back-pressure, stack
// slices, counter identities of the request path) have no model analogue and
// are listed as skipped. Plus a few cases straight from checker_operations.md.

#include "model.h"
#include <cstdio>

using namespace dcrfuzz;

static int errors = 0, checks = 0;
static void expect(bool ok, const char* what) {
  ++checks;
  if (!ok) { printf("*** FAIL: %s\n", what); ++errors; }
}

static constexpr uint64_t GR = 1ull << 20;
static Model* M;

static void dcr(uint32_t a, uint32_t v, uint32_t iss) { M->write(a, v, iss); }
static void stage(uint64_t base, uint64_t size, uint32_t owner, uint32_t perms, uint32_t shared,
                  uint32_t epoch, uint32_t iss, int grantee = -1, uint32_t joint = 0) {
  dcr(R_BUF_BASE, uint32_t(base), iss); dcr(R_BUF_SIZE, uint32_t(size), iss);
  dcr(R_BUF_OWNER, owner, iss); dcr(R_BUF_PERMS, perms, iss);
  dcr(R_BUF_SHARED, shared, iss); dcr(R_BUF_EPOCH, epoch, iss);
  dcr(R_BUF_GRANTEE, grantee < 0 ? (owner ^ 1u) : uint32_t(grantee), iss);
  dcr(R_BUF_JOINT, joint, iss);
}
static void commit(uint32_t iss) { dcr(R_BUF_COMMIT, 1, iss); }
static void claim(uint64_t base, uint64_t size, uint32_t owner, uint32_t perms, uint32_t shared,
                  uint32_t epoch, int issuer = -1, int grantee = -1, uint32_t joint = 0) {
  uint32_t iss = issuer < 0 ? owner : uint32_t(issuer);
  stage(base, size, owner, perms, shared, epoch, iss, grantee, joint);
  commit(iss);
}
static void leave(uint64_t base, uint64_t size, uint32_t eid, int issuer = -1) {
  uint32_t iss = issuer < 0 ? eid : uint32_t(issuer);
  dcr(R_BUF_BASE, uint32_t(base), iss); dcr(R_BUF_SIZE, uint32_t(size), iss);
  dcr(R_BUF_LEAVE, eid, iss);
}
static void revoke(uint32_t owner, uint32_t e, int issuer = -1) {
  uint32_t iss = issuer < 0 ? owner : uint32_t(issuer);
  dcr(R_REVOKE_OWNER, owner, iss); dcr(R_EPOCH, e, iss);
}
// true = DENIED, as in the TB
static bool access(uint64_t addr, bool w, uint32_t who, bool fetch = false) {
  uint32_t t;
  return !M->judge(who, addr, w ? PERM_W : fetch ? PERM_X : PERM_R, &t);
}
static uint32_t taint_of(uint64_t addr, uint32_t who) {
  uint32_t t; M->judge(who, addr, PERM_R, &t); return t;
}

int main() {
  Config cfg;
  Model m(cfg);
  M = &m;
  const uint32_t RW = PERM_R | PERM_W, RWX = RW | PERM_X;
  const uint64_t A = 4 * GR, B = 8 * GR;

  expect(!access(A, false, 0), "1 unclaimed read allowed");
  expect(!access(A, true, 1), "1 unclaimed write allowed");
  claim(A, GR, 0, RW, 0, NO_EXPIRY);
  expect(!access(A, false, 0) && !access(A, true, 0), "2 owner r/w");
  expect(access(A, false, 1) && access(A, true, 1), "3 non-owner denied");
  claim(A, GR, 0, RW, PERM_R, 0);
  expect(!access(A, false, 1), "4 grantee read");
  expect(access(A, true, 1), "4 grant is read-only");
  expect(!access(A, true, 0), "4 owner write while granted");
  revoke(0, 1);
  expect(access(A, false, 1), "5 revoked");
  expect(!access(A, false, 0) && !access(A, true, 0), "5 owner keeps access");
  revoke(0, 0);
  expect(access(A, false, 1), "6 revoke irreversible");
  claim(B, GR, 1, RW, PERM_R, 0);
  expect(!access(B, false, 0), "7 owner 1's grant live");
  revoke(0, 2);
  expect(!access(B, false, 0), "7 scoped revoke");
  {
    uint64_t b0 = m.counters().epoch_bumps;
    dcr(R_REVOKE_OWNER, 1, 3); dcr(R_EPOCH, 99, 3);
    expect(m.counters().epoch_bumps == b0 + 1, "8 EPOCH bumps issuer's own");
    expect(!access(B, false, 0), "8 owner 1's grant intact");
  }
  uint64_t rej = m.counters().rejected;
  claim(A, GR, 1, RW, 0, NO_EXPIRY);
  expect(m.counters().rejected == rej + 1, "9 cross-owner claim rejected");
  expect(!access(A, false, 0) && access(A, false, 1), "9 victim untouched");
  uint64_t rec = m.counters().reclaimed; rej = m.counters().rejected;
  claim(A, GR, 0, RW, PERM_R, 5);
  expect(m.counters().rejected == rej, "10 re-claim not rejected");
  expect(m.counters().reclaimed > rec, "10 re-claim counted");
  expect(!access(A, false, 1), "10 re-grant at fresh epoch live");
  const uint64_t C = 16 * GR;
  claim(C, 3 * GR, 0, RW, 0, NO_EXPIRY);
  expect(access(C, false, 1) && access(C + GR, false, 1) && access(C + 2 * GR, false, 1), "12 multi-granule");
  expect(m.counters().aliased == 0, "no aliasing at the design point");

  // authorship
  {
    const uint64_t E = 32 * GR, F = 36 * GR, G = 40 * GR, H = 44 * GR;
    uint64_t f0 = m.counters().foreign;
    claim(E, GR, 0, RW, 0, NO_EXPIRY);
    expect(access(E, false, 1), "auth: private");
    claim(E, GR, 0, RW, PERM_R, NO_EXPIRY, 1);
    expect(m.counters().foreign == f0 + 1, "auth A1 foreign counted");
    expect(access(E, false, 1) && !access(E, false, 0), "auth A1 nothing installed");
    claim(G, GR, OWNER_ANY, RW, 0, NO_EXPIRY, 0);
    expect(m.counters().foreign == f0 + 2, "auth A2 OWNER_ANY foreign");
    const uint64_t G3 = 72 * GR;
    claim(G3, GR, 3, RW, 0, NO_EXPIRY, 3);
    expect(m.counters().foreign == f0 + 2 && !access(G3, false, 3) && access(G3, false, 1) && !access(G, false, 1),
           "auth A3 tenant 3");
    stage(G, GR, 0, RW, 0, NO_EXPIRY, 0);
    claim(H, GR, 1, RW, 0, NO_EXPIRY, 1);
    commit(0);
    expect(access(G, false, 1) && !access(G, false, 0) && access(H, false, 0) && !access(H, false, 1),
           "auth A4 per-issuer staging");
    const uint64_t I = 48 * GR, J = 52 * GR, K = 56 * GR;
    stage(I, GR, 1, RW, 0, NO_EXPIRY, 1);
    stage(J, GR, 0, RW, 0, NO_EXPIRY, 0);
    dcr(R_BUF_COMMIT, 1, 1); dcr(R_BUF_BASE, uint32_t(K), 1);
    dcr(R_BUF_COMMIT, 1, 0); dcr(R_BUF_BASE, uint32_t(K), 0);
    expect(access(I, false, 0) && !access(I, false, 1) && access(J, false, 1) && !access(J, false, 0) &&
           !access(K, false, 1) && !access(K, false, 0), "auth A4b back-to-back");
    claim(F, GR, 0, RW, PERM_R, 100);
    expect(!access(F, false, 1), "auth A5 grant live");
    revoke(0, 200, 1);
    expect(!access(F, false, 1), "auth A5 other can't revoke");
    revoke(0, 200);
    expect(access(F, false, 1), "auth A5 owner revokes");
  }
  // D7 tenant 2
  {
    const uint64_t L = 60 * GR, Mm = 64 * GR, N = 68 * GR;
    claim(L, GR, 0, RW, 0, NO_EXPIRY);
    claim(Mm, GR, 0, RW, PERM_R, NO_EXPIRY);
    expect(!access(L, false, 0) && access(L, false, 2) && access(L, true, 2), "t2 L");
    expect(!access(Mm, false, 1) && access(Mm, false, 2), "t2 grant names 1");
    expect(!access(N, false, 2) && !access(N, true, 2), "t2 unclaimed default");
  }
  // header v2
  {
    const uint64_t P = 76 * GR, Q = 80 * GR, J = 84 * GR, K = 88 * GR, T = 92 * GR;
    claim(P, GR, 0, RW, 0, NO_EXPIRY);
    claim(Q, GR, 0, RWX, 0, NO_EXPIRY);
    expect(access(P, false, 0, true) && !access(P, false, 0) && !access(Q, false, 0, true) &&
           !access(68 * GR, false, 1, true), "v2 V1 X");
    uint64_t r0 = m.counters().rejected;
    claim(J, GR, 0, RW, 0, NO_EXPIRY, -1, -1, 0x2);
    expect(!access(J, false, 0) && !access(J, true, 0) && !access(J, false, 1) && !access(J, true, 1) &&
           access(J, false, 2), "v2 V2 joint");
    claim(96 * GR, GR, 0, RW, PERM_R, NO_EXPIRY, -1, 2, 0x2);
    expect(m.counters().rejected == r0 + 1 && !access(96 * GR, true, 2), "v2 V3 grant on joint refused");
    claim(J, GR, 0, RW, 0, NO_EXPIRY);
    expect(m.counters().rejected == r0 + 2 && !access(J, false, 1), "v2 V4 re-claim joint refused");
    claim(K, GR, 0, RW, 0, NO_EXPIRY);
    claim(K, GR, 0, RW, 0, NO_EXPIRY, -1, -1, 0x2);
    expect(m.counters().rejected == r0 + 3 && access(K, false, 1), "v2 V4 adding co-owner refused");
    uint64_t lv0 = m.counters().leaves, lr0 = m.counters().leaves_refused;
    leave(J, GR, 0, 1);
    expect(m.counters().leaves_refused == lr0 + 1 && !access(J, false, 0), "v2 V5 leave for other refused");
    leave(J, GR, 0);
    expect(m.counters().leaves == lv0 + 1 && access(J, false, 0) && !access(J, true, 1), "v2 V5 leave");
    leave(J, GR, 1);
    expect(m.counters().leaves_refused == lr0 + 2 && !access(J, false, 1), "v2 V5 last owner");
    leave(K, GR, 1);
    expect(m.counters().leaves_refused == lr0 + 3, "v2 V5 non-owner");
    claim(T, GR, 0, RW, PERM_R, NO_EXPIRY, -1, 2);
    expect(!access(T, false, 2) && access(T, true, 2) && access(T, false, 1), "v2 V6 named grantee");
  }
  // From checker_operations.md, not in the TB.
  {
    Model m2(cfg); M = &m2;
    const uint64_t X = 10 * GR, Y = 11 * GR;
    // confined without a grant is dropped silently
    stage(X, GR, 0, RW, 0, NO_EXPIRY, 0); dcr(R_BUF_CONFINED, 1, 0); commit(0);
    expect(!m2.header(10).confined && m2.counters().rejected == 0, "ops: confined bit without grant dropped");
    // a confined grant taints the reader with the owner
    stage(Y, GR, 0, RW, PERM_R, NO_EXPIRY, 0, 1); dcr(R_BUF_CONFINED, 1, 0); commit(0);
    expect(taint_of(Y, 1) == 0x1, "ops: confined read taints with owner");
    // joint read taints with the other owners
    const uint64_t Z = 12 * GR;
    stage(Z, GR, 2, RW, 0, NO_EXPIRY, 2, -1, 0x8 | 0x10); dcr(R_BUF_CONFINED, 0, 2); commit(2);
    expect(taint_of(Z, 3) == 0x14 && taint_of(Z, 2) == 0x18, "ops: joint read taints others");
    // lease order: epoch e expires every grant with grant_epoch < e
    const uint64_t U = 13 * GR, V = 14 * GR;
    claim(U, GR, 5, RW, PERM_R, 3, -1, 6);
    claim(V, GR, 5, RW, PERM_R, 7, -1, 6);
    revoke(5, 4);
    expect(access(U, false, 6) && !access(V, false, 6), "ops: lease order");
    // a leave is all or nothing over the range
    const uint64_t W0 = 20 * GR;
    claim(W0, GR, 0, RW, 0, NO_EXPIRY, -1, -1, 0x2);
    claim(W0 + GR, GR, 0, RW, 0, NO_EXPIRY);
    leave(W0, 2 * GR, 0);
    expect(!access(W0, false, 0), "ops: leave all or nothing");
    // a commit is all or nothing: one claimed granule refuses the range
    claim(30 * GR, GR, 1, RW, 0, NO_EXPIRY);
    claim(29 * GR, 3 * GR, 0, RW, 0, NO_EXPIRY);
    expect(!access(29 * GR, true, 1) && !access(31 * GR, true, 1), "ops: commit all or nothing");
  }
  {
    // The CP's sticky error on a refused commit (the claim squat).
    Config sc; sc.cp_sticky = true;
    Model q(sc);
    M = &q;
    const uint32_t RW = PERM_R | PERM_W;
    const uint64_t G = 40 * GR, G2 = 41 * GR, G3 = 42 * GR;
    claim(G, GR, 1, RW, RW, NO_EXPIRY, -1, 0);   // M squats: its own, granted RW to H
    claim(G, GR, 0, RW, 0, NO_EXPIRY);           // H's claim: refused (S1)
    expect(q.faulted(0) && !q.faulted(1), "sticky: refused claim faults the issuer's queue only");
    expect(!access(G, true, 0), "sticky: H could still write the squatted granule (the hold must stop its upload)");
    claim(G2, GR, 0, RW, 0, NO_EXPIRY);
    expect(q.header(G2 >> 20).owners == 0, "sticky: a held queue's later commit does not install");
    dcr(R_EPOCH, 5, 0);
    expect(q.epoch(0) == 0, "sticky: a held queue's epoch write does not apply");
    const uint64_t wr = q.counters().window_reads;
    q.read(0x300, 0);
    expect(q.counters().window_reads == wr, "sticky: a held queue's window read is failed, not counted");
    claim(G3, GR, 1, RW, 0, NO_EXPIRY);
    expect(q.header(G3 >> 20).owners == 2, "sticky: another tenant's queue runs on");
    q.ack(0, 0x2);
    expect(q.faulted(0), "sticky: acknowledging another bit does not clear");
    q.ack(0, Q_ERR_SETUP_REFUSED);
    expect(!q.faulted(0), "sticky: acknowledging clears");
    q.ack(0, Q_ERR_SETUP_REFUSED);
    expect(!q.faulted(0), "sticky: acknowledging with no error is harmless");
    commit(0);   // the held writes staged nothing: this re-commits the refused claim of G
    expect(q.faulted(0) && q.header(G2 >> 20).owners == 0,
           "sticky: staging is as before the hold, so a bare re-commit is refused again");
    q.ack(0, Q_ERR_SETUP_REFUSED);
    claim(G2, GR, 0, RW, 0, NO_EXPIRY);
    expect(q.header(G2 >> 20).owners == 1 && !q.faulted(0), "sticky: after the acknowledgement the queue runs");
    claim(G2, GR, 1, RW, 0, NO_EXPIRY, 0);       // D2: foreign owner
    expect(q.faulted(0), "sticky: a D2 refusal faults");
    q.ack(0, Q_ERR_SETUP_REFUSED);
    claim(43 * GR, GR, 0, RW, RW, NO_EXPIRY, -1, 1, 0x2);   // grant with joint
    expect(q.faulted(0), "sticky: a grant-rule refusal faults");
    q.ack(0, Q_ERR_SETUP_REFUSED);
    leave(G2, GR, 0);                              // last owner: refused, but a leave
    dcr(R_EPOCH, 0, 0);                            // ignored epoch write
    stage(44 * GR, 0, 0, RW, 0, NO_EXPIRY, 0); commit(0);   // zero-size no-op
    expect(!q.faulted(0), "sticky: refused leave, ignored epoch and zero-size commit do not fault");

    Config nc = sc; nc.mutations = MUT_NO_STICKY;
    Model n(nc); M = &n;
    claim(G, GR, 1, RW, RW, NO_EXPIRY, -1, 0);
    claim(G, GR, 0, RW, 0, NO_EXPIRY);
    expect(!n.faulted(0), "mutant: no sticky error (the squat goes unnoticed)");
    Config gc2 = sc; gc2.mutations = MUT_STICKY_GLOBAL;
    Model g(gc2); M = &g;
    claim(G, GR, 1, RW, RW, NO_EXPIRY, -1, 0);
    claim(G, GR, 0, RW, 0, NO_EXPIRY);
    expect(g.faulted(1), "mutant: a refusal faults every queue");
    Config hc = sc; hc.mutations = MUT_STICKY_NO_HOLD;
    Model h(hc); M = &h;
    claim(G, GR, 1, RW, RW, NO_EXPIRY, -1, 0);
    claim(G, GR, 0, RW, 0, NO_EXPIRY);
    claim(G2, GR, 0, RW, 0, NO_EXPIRY);
    expect(h.faulted(0) && h.header(G2 >> 20).owners == 1, "mutant: error raised but the queue not held");
  }
  {
    // The claim outcome (VX_checker_dcr setup_seq/setup_refused), per issuer.
    const uint32_t RW = PERM_R | PERM_W;
    Model o{Config{}}; M = &o;
    auto seq = [&](uint32_t q) { return uint32_t(o.counters().setup_seq >> (2 * q)) & 3; };
    auto ref = [&](uint32_t q) { return (o.counters().setup_refused >> q) & 1; };
    const uint64_t G = 50 * GR;
    claim(G, GR, 1, RW, RW, NO_EXPIRY, -1, 0);
    expect(seq(1) == 1 && !ref(1) && seq(0) == 0, "outcome: an install resolves to its issuer only");
    claim(G, GR, 0, RW, 0, NO_EXPIRY);
    expect(seq(0) == 1 && ref(0), "outcome: the squatted claim is refused, and its issuer is told");
    stage(G, GR, 1, RW, 0, NO_EXPIRY, 0); commit(0);
    expect(seq(0) == 2 && ref(0), "outcome: a foreign-owner (D2) commit is refused");
    stage(51 * GR, 0, 0, RW, 0, NO_EXPIRY, 0); commit(0);
    expect(seq(0) == 3 && !ref(0), "outcome: a zero-size commit resolves, not refused");
    leave(G, GR, 1);
    expect(seq(1) == 2 && ref(1), "outcome: the last owner's leave is refused");
    dcr(R_BUF_BASE, 0, 0); dcr(R_EPOCH, 0, 0);
    expect(seq(0) == 3, "outcome: staging and epoch writes do not resolve");
    claim(52 * GR, GR, 0, RW, 0, NO_EXPIRY);
    expect(seq(0) == 0 && !ref(0), "outcome: the seq wraps mod 4 and the refusal clears");
    Config sc; sc.mutations = MUT_OUTCOME_SILENT;
    Model s(sc); M = &s;
    claim(G, GR, 1, RW, RW, NO_EXPIRY, -1, 0);
    claim(G, GR, 0, RW, 0, NO_EXPIRY);
    expect(((s.counters().setup_seq >> 0) & 3) == 1 && !(s.counters().setup_refused & 1),
           "mutant: the refusal resolves as installed (pre-fix)");
  }
  printf("skipped TB cases (datapath, no model analogue): 11 IO bypass, 13/14 verdict hold, "
         "counter identities, T12 stack slices\n");
  if (errors) { printf("%d/%d checks FAILED\n", errors, checks); return 1; }
  printf("PASSED! (%d checks)\n", checks);
  return 0;
}
