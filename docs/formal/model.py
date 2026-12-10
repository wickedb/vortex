#!/usr/bin/env python3
"""Executable model of the checker's rules, and an exhaustive check of the
unwinding conditions that give noninterference for one protected tenant H.

Usage:  python3 model.py            # every theorem and every mutant
        python3 model.py --quick    # theorems only

Tenants H, M, X: H is protected; M and X are adversarial and collude, so their
CVMs pool what they observe. The model follows checker_operations.md
(header v2, taint on). Fetch is a read that needs X; it is folded into load.
The setup path includes the 8 Dec fix: a COMMIT retires with its outcome and a
refused one holds the issuer's queue, so H's upload after a claim lands under
the header the claim installed or not at all (mutants blind_upload, flood_drop).
"""
import itertools, sys, time

H, M, X = 0, 1, 2
T = (H, M, X)
ADV = (M, X)
NAMES = "HMX"
R, W = 1, 2
PERMS = (R, W, R | W)
POISON = 2
VALS = (0, 1, POISON)
DEFAULT = R | W             # D9 as shipped: unclaimed memory is R|W(|X)
HB = 1 << H


def bit(t): return 1 << t
def has(mask, t): return (mask >> t) & 1
def tags(mask): return "{" + ",".join(NAMES[t] for t in T if has(mask, t)) + "}"
def pc(mask): return bin(mask).count("1")


# ---------------------------------------------------------------- headers
# (O, P, gte, Q, c, valid). O = owner mask (0 = unclaimed); P = owner perms;
# gte = grantee or -1; Q = grant perms; c = confined; valid = epoch(owner) <=
# grant_epoch, abstracted to a flag (revocation clears it; see check_r2).

def headers(allow_joint_grant=False):
    out = [(0, 0, -1, 0, False, False)]
    for O in range(1, 8):
        for P in (R, R | W):
            out.append((O, P, -1, 0, False, False))
            if pc(O) == 1 or allow_joint_grant:
                for g in T:
                    if has(O, g):
                        continue
                    for Q in PERMS:
                        for c in (False, True):
                            for v in (False, True):
                                out.append((O, P, g, Q, c, v))
    return out


def wf(h, mut):
    O, P, g, Q, c, v = h
    if O == 0:
        return g == -1
    if g != -1 and pc(O) != 1 and "joint_grant" not in mut:
        return False
    if g != -1 and O == HB and not c:
        return False          # H's policy: its grants are confined
    return True


def hstr(h):
    O, P, g, Q, c, v = h
    s = "unclaimed" if O == 0 else f"O={tags(O)} P={'RW' if P == 3 else 'R'}"
    if g != -1:
        s += f" grant->{NAMES[g]}:{ {1:'R',2:'W',3:'RW'}[Q] }{' confined' if c else ''}{'' if v else ' (expired)'}"
    return s


# ---------------------------------------------------------------- the rules
def judge(t, h, need, mut):
    """(allowed, contrib): the access rule of checker_operations.md."""
    O, P, g, Q, c, v = h
    if O == 0:
        return (need & DEFAULT) == need, 0
    if has(O, t):
        return (need & P) == need, O & ~bit(t)
    if g == t and (need & Q) == need and v:
        return True, (O if c else 0)
    return False, 0


def covers(theta, h, mut):
    if "cover_off" in mut or "taint_off" in mut:
        return True
    if "cover_skips_unclaimed" in mut and h[0] == 0:
        return True
    return (theta & ~h[0]) == 0


def contrib_of(c, mut):
    return 0 if "taint_off" in mut else c


# ---------------------------------------------------------------- relation
# Granule (h, v1, v2): headers are low; contents must agree unless H co-owns.
# Core (tau, th1, th2, r1, r2, s1, s2): tenant low; "H in taint" low; the rest
# may differ only when the core's label (taint plus its tenant) contains H.

def g_ok(h, v1, v2):
    return has(h[0], H) or v1 == v2


def c_ok(tau, th1, th2, r1, r2, s1, s2):
    if has(th1, H) != has(th2, H):
        return False
    if has(th1, H) or tau == H:
        return True
    return th1 == th2 and r1 == r2 and s1 == s2


def granule_pairs(mut):
    for h in headers("joint_grant" in mut):
        if not wf(h, mut):
            continue
        for v1 in VALS:
            for v2 in VALS:
                if g_ok(h, v1, v2):
                    yield h, v1, v2


def core_pairs():
    for tau in T:
        thetas = [th for th in range(8) if not has(th, tau)]
        for th1 in thetas:
            for th2 in thetas:
                for r1, r2, s1, s2 in itertools.product(VALS, repeat=4):
                    if c_ok(tau, th1, th2, r1, r2, s1, s2):
                        yield tau, th1, th2, r1, r2, s1, s2


# ---------------------------------------------------------------- kernel step
def k_load(tau, th, r, h, v, mut):
    ok, c = judge(tau, h, R, mut)
    if ok:
        return th | contrib_of(c, mut), v
    return th, POISON


def k_store(tau, th, h, mut):
    ok, _ = judge(tau, h, W, mut)
    return ok and covers(th, h, mut)


def h_disciplined_store(tau, h):
    # H's own code is H's TCB: it writes H's data only where H co-owns.
    return tau != H or has(h[0], H)


class Fail(Exception):
    pass


def fail(rule, **kw):
    raise Fail((rule, kw))


def check_kernel(mut, stats):
    gps = list(granule_pairs(mut))
    for cp in core_pairs():
        tau, th1, th2, r1, r2, s1, s2 = cp
        # Core-only ops.
        for op in ("set0", "set1", "push", "pop"):
            a = (th1, r1, s1); b = (th2, r2, s2)
            def f(th, r, s):
                if op == "set0": return th, 0, s
                if op == "set1": return th, 1, s
                if op == "push": return th, r, r
                return th, s, s
            a2, b2 = f(*a), f(*b)
            stats["kernel"] += 1
            if not c_ok(tau, a2[0], b2[0], a2[1], b2[1], a2[2], b2[2]):
                fail("kernel " + op, core=cp, after=(a2, b2))
        for (h, v1, v2) in gps:
            for op in ("load", "cload", "store", "cstore0", "cstore1"):
                stats["kernel"] += 1
                C1 = [th1, r1, s1, v1]
                C2 = [th2, r2, s2, v2]
                for C in (C1, C2):
                    th, r, s, v = C
                    if op == "load" or (op == "cload" and r == 1):
                        C[0], C[1] = k_load(tau, th, r, h, v, mut)
                    elif op == "store" or (op.startswith("cstore") and r == 1):
                        if h_disciplined_store(tau, h) and k_store(tau, th, h, mut):
                            C[3] = r if op == "store" else int(op[-1])
                if not (c_ok(tau, C1[0], C2[0], C1[1], C2[1], C1[2], C2[2])
                        and g_ok(h, C1[3], C2[3])):
                    fail("kernel " + op, core=cp, granule=(hstr(h), v1, v2),
                         after=dict(core=(tags(C1[0]), tags(C2[0]), C1[1], C2[1]),
                                    mem=(C1[3], C2[3])))


def check_local_respect(mut, stats):
    """A core whose label holds H may run any instruction, chosen by data the
    other run does not share; each must change only H-labeled state. With
    step consistency this covers arbitrary control flow, not only cload/cstore."""
    hs = [h for h in headers("joint_grant" in mut) if wf(h, mut)]
    for tau in T:
        for th in range(8):
            if has(th, tau) or not (has(th, H) or tau == H):
                continue
            for r, s in itertools.product(VALS, repeat=2):
                for h in hs:
                    for v in VALS:
                        outs = [(th, 0, s, v), (th, 1, s, v), (th, r, r, v), (th, s, s, v)]
                        th2, r2 = k_load(tau, th, r, h, v, mut)
                        outs.append((th2, r2, s, v))
                        if h_disciplined_store(tau, h) and k_store(tau, th, h, mut):
                            for c in VALS:
                                outs.append((th, r, s, c))
                        for (a, b, cc, d) in outs:
                            stats["kernel"] += 1
                            if not (c_ok(tau, th, a, r, b, s, cc) and g_ok(h, v, d)):
                                fail("local respect", core=(NAMES[tau], tags(th), r, s),
                                     granule=(hstr(h), v), after=(tags(a), b, cc, d))


def check_stack_cross_core(mut, stats):
    """Stack slices carry no label (T12). Sound only while no other core can
    reach a slice: the mutant lets a core pop another core's slice."""
    if "stack_shared" not in mut:
        return
    cps = [cp for cp in core_pairs() if cp[0] == M]
    for a in cps:
        for b in cps:
            stats["kernel"] += 1
            # core a pops core b's slice
            ta, tha1, tha2, ra1, ra2, sa1, sa2 = a
            _, _, _, _, _, sb1, sb2 = b
            if not c_ok(M, tha1, tha2, sb1, sb2, sa1, sa2):
                fail("kernel pop of another core's stack slice", reader=a, owner=b)


def check_cross_core(mut, stats):
    """Two cores of one launch (one tenant) can pass a value to each other
    outside memory: a barrier's timing, bank contention. Model it as core a's
    register reaching core b's. Launch-wide taint pools the launch's taints,
    so both cores carry the union; the mutant keeps them per core (xcore)."""
    for tau in T:
        cps = [cp for cp in core_pairs() if cp[0] == tau]
        for a in cps:
            _, tha1, tha2, ra1, ra2, sa1, sa2 = a
            for b in cps:
                _, thb1, thb2, rb1, rb2, sb1, sb2 = b
                stats["kernel"] += 1
                if "per_core_taint" in mut:
                    nb1, nb2 = thb1, thb2
                else:
                    nb1, nb2 = thb1 | tha1, thb2 | tha2
                if not c_ok(tau, nb1, nb2, ra1, ra2, sb1, sb2):
                    fail("signal from another core of the launch",
                         sender=(NAMES[tau], tags(tha1), tags(tha2), ra1, ra2),
                         receiver=(tags(thb1), tags(thb2), rb1, rb2),
                         after=(tags(nb1), tags(nb2), ra1, ra2))


# ---------------------------------------------------------------- DMA (CP)
def check_dma(mut, stats):
    gps = list(granule_pairs(mut))
    # Downloads by the adversary: the observation.
    for i in ADV:
        for (h, v1, v2) in gps:
            stats["dma"] += 1
            ok, c = judge(i, h, R, mut)
            leak_ok = "s6_off" in mut or (c & ~bit(i)) == 0
            o1 = v1 if ok and leak_ok else POISON
            o2 = v2 if ok and leak_ok else POISON
            if o1 != o2:
                fail("download (S6)", issuer=NAMES[i], granule=(hstr(h), v1, v2))
    # Uploads: the adversary's are low constants; H's are the secret.
    for (h, v1, v2) in gps:
        for i in ADV:
            for k in (0, 1):
                stats["dma"] += 1
                ok, _ = judge(i, h, W, mut)
                if ok and covers(0, h, mut):
                    if not g_ok(h, k, k):
                        fail("upload", issuer=NAMES[i], granule=hstr(h))
    # H uploads its secret into a granule it already owns, or right after
    # claiming it on the same queue. The CP retires the claim only with its
    # outcome and holds the queue on a refusal, so the upload lands under the
    # header H's claim installed, or not at all.
    for h in {h for (h, _, _) in gps}:
        landing = [h] if has(h[0], H) else []
        for new in claims(H, mut, h_policy=True):
            if claim_allowed(H, h, new, mut):
                landing.append(new)
                if "flood_drop" in mut:
                    landing.append(h)       # dropped by the installer, unreported
            elif "blind_upload" in mut:
                landing.append(h)           # refused, but the queue runs on
        for hu in landing:
            stats["dma"] += 1
            ok, _ = judge(H, hu, W, mut)
            if ok and covers(0, hu, mut) and not g_ok(hu, 0, 1):
                fail("H's upload of its secret (claim not installed, upload not held)",
                     before=hstr(h), lands_under=hstr(hu))
    # Device copies, src -> dst, with a per-command taint.
    for i in T:
        for (hs, s1, s2) in gps:
            ok, c = judge(i, hs, R, mut)
            if not ok:
                continue
            c = 0 if "copy_no_taint" in mut else contrib_of(c, mut)
            for (hd, d1, d2) in gps:
                stats["dma"] += 1
                if i == H and not has(hd[0], H):
                    continue
                okw, _ = judge(i, hd, W, mut)
                if okw and covers(c, hd, mut):
                    n1, n2 = s1, s2
                else:
                    n1, n2 = d1, d2
                if not g_ok(hd, n1, n2):
                    fail("device copy", issuer=NAMES[i], src=(hstr(hs), s1, s2),
                         dst=(hstr(hd), d1, d2))


# ---------------------------------------------------------------- setup path
def claims(i, mut, h_policy):
    """Every commit tenant i can stage: (new header, precondition on old)."""
    for J in range(8):
        if has(J, i):
            continue
        O = bit(i) | J
        for P in (R, R | W):
            yield (O, P, -1, 0, False, False)
            if J and "joint_grant" not in mut:
                continue
            for g in T:
                if has(O, g):
                    continue
                for Q in PERMS:
                    for c in (False, True):
                        if h_policy and i == H and not c:
                            continue        # H's grants are confined
                        for v in (False, True):
                            yield (O, P, g, Q, c, v)


def claim_allowed(i, old, new, mut):
    Oo, On = old[0], new[0]
    if Oo == 0:
        return True                                   # S1
    if Oo == bit(i) and On == Oo:
        return True                                   # S4 re-grant
    if "t6_off" in mut and has(Oo, i):
        return True                                   # co-owner rewrites the set
    if "s1_off" in mut:
        return True                                   # takes over a foreign claim
    return False


def leave_result(issuer, who, h, mut):
    O = h[0]
    if who != issuer and "leave_other" not in mut:
        return None
    if O == 0 or not has(O, who) or O == bit(who):
        return None
    return (O & ~bit(who),) + h[1:]


def check_setup(mut, stats, release):
    gps = list(granule_pairs(mut))
    for (h, v1, v2) in gps:
        for i in T:
            for new in claims(i, mut, h_policy=True):
                if not claim_allowed(i, h, new, mut):
                    continue
                stats["setup"] += 1
                if not wf(new, mut):
                    fail("claim breaks well-formedness", old=hstr(h), new=hstr(new))
                if not g_ok(new, v1, v2):
                    fail("claim", issuer=NAMES[i], old=(hstr(h), v1, v2), new=hstr(new))
            for who in T:
                new = leave_result(i, who, h, mut)
                if new is None:
                    continue
                stats["setup"] += 1
                if i == H and who == H:
                    if not release:
                        continue      # strict mode: H never releases
                    if v1 != v2:
                        continue      # gradual release: runs that release
                                      # different contents may differ
                if not g_ok(new, v1, v2):
                    fail("leave", issuer=NAMES[i], leaving=NAMES[who],
                         old=(hstr(h), v1, v2))
            # Revocation only clears valid flags: headers stay equal.


def check_launch(mut, stats):
    for cp in itertools.chain(core_pairs(),
                              [(-1, 0, 0, 0, 0, 0, 0)]):
        tau, th1, th2, r1, r2, s1, s2 = cp
        for i in T:
            for clean in (False, True):
                stats["launch"] += 1
                C = []
                for th, r, s in ((th1, r1, s1), (th2, r2, s2)):
                    if tau != i:
                        if "no_scrub" in mut:
                            C.append((0, r, s))
                        else:
                            C.append((0, 0, 0))
                    elif clean:
                        C.append((0, r, s) if "no_scrub" in mut else (0, 0, 0))
                    elif "clear_taint_same_tenant" in mut:
                        C.append((0, r, s))
                    else:
                        C.append((th, r, s))
                (a, b) = C
                if not c_ok(i, a[0], b[0], a[1], b[1], a[2], b[2]):
                    fail("launch" + (" with clean boundary" if clean else ""),
                         tenant=NAMES[i], core=cp)


# ---------------------------------------------------------------- R2, R1-integrity
def check_r2(mut, stats):
    """Authority over access, checked on single states.
    A1 a tenant gains access to g only by a claim of unclaimed g or by g's sole
       owner's own commit; A2 a tenant leaves O(g) only by its own leave;
    A3 revocation: after o's epoch write, o's grants with older epochs are
       invalid, and nobody else can move o's epoch; A4 R1 integrity: a granule
       owned by H alone, with no grant, changes content only by H's action."""
    hs = [h for h in headers("joint_grant" in mut) if wf(h, mut)]
    def acc(h):
        return {t for t in T if judge(t, h, R, mut)[0] or judge(t, h, W, mut)[0]}
    for h in hs:
        for i in T:
            for new in claims(i, mut, h_policy=False):
                if not claim_allowed(i, h, new, mut):
                    continue
                stats["r2"] += 1
                if h[0] != 0:
                    if acc(new) - acc(h) and h[0] != bit(i):
                        fail("A1 access added by a non-owner", issuer=NAMES[i],
                             old=hstr(h), new=hstr(new))
                    lost = [t for t in T if has(h[0], t) and not has(new[0], t) and t != i]
                    if lost:
                        fail("A2 owner removed by another", issuer=NAMES[i],
                             old=hstr(h), new=hstr(new))
            for who in T:
                new = leave_result(i, who, h, mut)
                if new is None:
                    continue
                stats["r2"] += 1
                if who != i:
                    fail("A2 owner removed by another", issuer=NAMES[i],
                         leaving=NAMES[who], old=hstr(h))
    # A3 on concrete epochs.
    EP = range(4)
    for o in T:
        for Eo in EP:
            for w in EP:
                for issuer in T:
                    stats["r2"] += 1
                    target = issuer if "revoke_other" not in mut else o
                    newE = w if (target == o and w > Eo) or \
                        ("epoch_nonmono" in mut and target == o) else Eo
                    if issuer != o and newE != Eo:
                        fail("A3 another tenant moved an owner's epoch",
                             owner=NAMES[o], issuer=NAMES[issuer])
                    if newE < Eo:
                        fail("A3 epoch moved back: revoked grants revalidated",
                             owner=NAMES[o], old=Eo, new=newE)
                    for e in EP:
                        if e < newE and newE <= e:
                            fail("A3")  # unreachable; kept as the definition
    # A4: one-state integrity of H's private granules.
    priv = [h for h in hs if h[0] == HB and h[2] == -1]
    for h in priv:
        for i in ADV:
            stats["r2"] += 1
            if judge(i, h, W, mut)[0]:
                fail("A4 another tenant writes H's private granule", issuer=NAMES[i])
            for new in claims(i, mut, h_policy=False):
                if claim_allowed(i, h, new, mut):
                    fail("A4 another tenant re-labels H's private granule",
                         issuer=NAMES[i], new=hstr(new))


# ---------------------------------------------------------------- driver
def run(mut=frozenset(), release=False):
    stats = dict(kernel=0, dma=0, setup=0, launch=0, r2=0)
    try:
        check_kernel(mut, stats)
        check_local_respect(mut, stats)
        check_stack_cross_core(mut, stats)
        check_cross_core(mut, stats)
        check_dma(mut, stats)
        check_setup(mut, stats, release)
        check_launch(mut, stats)
        check_r2(mut, stats)
    except Fail as e:
        return False, e.args[0], stats
    return True, None, stats


MUTANTS = [
    ("taint_off",               "no taint: confined reads raise nothing, no covering check"),
    ("cover_off",               "taint raised but writes not checked for cover"),
    ("cover_skips_unclaimed",   "unclaimed memory (default perms) exempt from cover"),
    ("s6_off",                  "downloads ignore the contributor mask (no S6)"),
    ("copy_no_taint",           "device copy carries no per-command taint"),
    ("no_scrub",                "tenant change clears the taint but not the core"),
    ("clear_taint_same_tenant", "taint cleared at every kernel change, no scrub (the proof of concept)"),
    ("stack_shared",            "a stack slice readable by another core"),
    ("per_core_taint",          "taint per core, with a channel between cores of a launch (xcore)"),
    ("joint_grant",             "a grant allowed on a jointly owned granule"),
    ("leave_other",             "a tenant may remove another from the owner set"),
    ("t6_off",                  "a co-owner may re-commit and change the owner set"),
    ("s1_off",                  "a claim may take over a foreign claimed granule"),
    ("revoke_other",            "a tenant may advance another owner's epoch (REVOKE_OWNER)"),
    ("epoch_nonmono",           "epoch writes need not increase"),
    ("blind_upload",            "a refused claim does not hold H's queue (no claim outcome, or no hold): the squat"),
    ("flood_drop",              "the installer drops a commit unreported: the flood"),
]


def show(ce):
    rule, kw = ce
    s = f"    step: {rule}\n"
    for k, v in kw.items():
        s += f"      {k}: {v}\n"
    return s


def main():
    quick = "--quick" in sys.argv
    print("Theorems (unwinding conditions, exhaustive over the finite domain)")
    for name, release in (("R3/R1 strict: H never releases", False),
                          ("R3 gradual release: H may leave", True)):
        t0 = time.time()
        ok, ce, st = run(release=release)
        n = sum(st.values())
        print(f"  {name:40s} {'HOLDS' if ok else 'FAILS'}  ({n:,} step pairs, {time.time()-t0:.0f}s)")
        if not ok:
            print(show(ce))
    if quick:
        return
    print("\nMutants (each rule removed or weakened; a counterexample is expected)")
    for m, why in MUTANTS:
        ok, ce, st = run(frozenset([m]), release=False)
        print(f"  {m:24s} {'no counterexample' if ok else 'COUNTEREXAMPLE'}   {why}")
        if not ok:
            print(show(ce))


if __name__ == "__main__":
    main()
