# DCR fuzzer (checker setup interface)

Differential fuzzing of the checker's DCR window (claim, grant, revoke,
confine, leave) against a reference model written from
`playground_2626/checker_operations.md`.

| File | What |
|---|---|
| `model.h` | Reference model: per-issuer staging, header store, per-owner epochs, `judge`, counters, rule coverage; mutations (controls), spec-literal gap switches (`Literal`), known-RTL-deviation switches (`RtlCompat`) |
| `gen.h` | Seeded generator: interleaved multi-issuer sequences, biased to valid deep states, ~25% hostile actions (39 action kinds, and the flood with `--flood`) |
| `model_test.cpp` | The model against the setup/judge cases of `hw/unittest/mem_checker` (75 checks) |
| `simx_fuzz.cpp` | Harness 1: model vs SimX `MemChecker`, directly or (`--via-cp`) through the C++ command processor's per-queue rings; ddmin minimisation |
| `../../../hw/unittest/dcr_fuzz/` | Harness 2: model vs the RTL checker (Verilator, the mem_checker TB's top); `ENTRIES`, `DEFAULT_PERMS` select the build; `--wait-setup` drives COMMIT/LEAVE as a waiting producer |
| `run_mutants.sh` | Mutation controls: 14 mutants x 20 seeds, all checks and verdicts only |
| `run_all.sh` | Every run behind the report |
| `repro_selfalias.cpp` | Reproducer for F1 (fixed on this branch) |

## Build and run

```sh
export VORTEX_HOME=<this worktree>          # always explicit
mkdir -p $VORTEX_HOME/build_fz && cd $VORTEX_HOME/build_fz && ../configure --xlen=32 --tooldir=<tools>
nice -n 19 make -C sim/simx -j8                       # SimX objects harness 1 links
make -C $VORTEX_HOME/tests/fuzz/dcr BUILD_DIR=$VORTEX_HOME/build_fz
# RTL TBs: one build directory per configuration
U=$VORTEX_HOME/build_fz/hw/unittest
for d in dcr_fuzz dcr_fuzz_e4 dcr_fuzz_d9; do mkdir -p $U/$d; cp $VORTEX_HOME/hw/unittest/dcr_fuzz/Makefile $U/$d/; done
sed -i 's/^ENTRIES ?= 0/ENTRIES ?= 4/' $U/dcr_fuzz_e4/Makefile
sed -i 's/^DEFAULT_PERMS ?= 7/DEFAULT_PERMS ?= 5/' $U/dcr_fuzz_d9/Makefile
sed -i 's#^SRC_DIR := .*#SRC_DIR := $(VORTEX_HOME)/hw/unittest/dcr_fuzz#' $U/dcr_fuzz_e4/Makefile $U/dcr_fuzz_d9/Makefile
for d in dcr_fuzz dcr_fuzz_e4 dcr_fuzz_d9; do (cd $U/$d && nice -n 19 make THREADS=8); done

cd $VORTEX_HOME/build_fz/tests/fuzz/dcr
./model_test
./simx_fuzz --seed 1 --n 100000                      # SimX, design point
./simx_fuzz --seed 1 --n 100000 --via-cp             # through the command processor
./simx_fuzz --seed 1 --n 100000 --entries 16         # small header store
./simx_fuzz --seed 1 --n 100000 --default-perms 5    # D9 R|X
./simx_fuzz --seed 1 --n 100000 --mut 0x1            # a control: must disagree
(cd $U/dcr_fuzz && ./dcr_fuzz --seed 1 --n 20000 --rtl-compat 0x3c --wait-setup)
$VORTEX_HOME/tests/fuzz/dcr/run_all.sh $VORTEX_HOME/build_fz <results dir>   # everything (~3 min)
```

Exit code 1 means a disagreement. `--mut` takes a `Mutation` mask, `--literal`
a `Literal` mask, `--rtl-compat` a `RtlCompat` mask (model.h). The RTL
harness's `--entries` must match the build's `ENTRIES`.

## Findings (details: playground_2626/eval/dcrfuzz_report.md)

| | Where | What | Status |
|---|---|---|---|
| F1 | SimX + RTL | a claim spanning more granules than a small header store has entries displaced its own granules (fail open) | fixed on this branch |
| R1 | RTL | `headers_written` also counts granules a leave rewrote | counter mapping in the harness |
| R2 | RTL | `BUF_GRANTEE` kept mod 8, never refused | open; `--rtl-compat 0x4` |
| R3 | RTL | epochs and grant epochs kept mod 2^16 | open; `--rtl-compat 0x8` |
| R4 | RTL | a range's end computed mod 2^32: ranges past 4 GB wrap to low granules | open; `--rtl-compat 0x10` |
| R5 | RTL | two leave refusals in one cycle count once in `leaves_refused` | open; `--rtl-compat 0x20` |

## The CP's sticky error on a refused commit (added 8 Dec)

The formal model (`playground_2626/formal/model.py`) found that a refused
claim is silent: a co-tenant can claim the range a victim is about to use, as
its own with an unconfined read-write grant to the victim. The victim's claim
is refused unnoticed, its upload lands under the grant, and the squatter
downloads it. Part of the fix (with the claim outcome) is a sticky queue
error, as CUDA's sticky errors and Vulkan's device-lost status:

- A commit the checker refuses (D2, S1, T6, alias, grant rules: anything that
  counts in `foreign`, `rejected` or `aliased`) sets `Q_ERR_SETUP_REFUSED`
  (bit 0) in the issuing queue's `Q_ERROR` (queue offset 0x2C).
- While it is set, the CP completes that queue's later commands without
  executing them: no DCR write, window read, transfer or launch takes effect.
  Other queues are unaffected.
- The host acknowledges by writing the bit back to `Q_ERROR` (write one to
  clear). Staging is as it was before the refusal: the held writes staged
  nothing, so the runtime restages before it commits again.
- A refused leave, an ignored epoch write and a zero-size commit do not fault.
- The bit tells the issuer only that its own commit was refused (in the
  squat, that someone else holds the granule): accepted.

In the fuzzer the rule is part of the model when it runs above the CP:
`--via-cp` (model vs SimX through its CP) and `--cp-sticky` (model vs a
mutated model). The generator acknowledges a faulted queue before 70% of its
next actions and otherwise runs into the hold; it also generates the squat
(`claim of a granule squatted with a grant to the claimer`). Checker-level
runs (SimX direct, the RTL harness) are unchanged: acknowledgements are the
CP's and are not driven there. Controls: mutants 0x400 (no error: the squat),
0x800 (every queue faults), 0x1000 (error raised, queue not held), in
`run_mutants.sh` with `--cp-sticky`.

SimX's CP implements the rule (`sim/common/cmd_processor.cpp`), and
`--via-cp` agrees with the model. The RTL harness drives the checker, not the
CP: the RTL CP's hold is covered by the `cp_engine`, `cp_dcr_proxy` and
`cp_axil_regfile` unit tests and by `tests/regression/squat` on xrtsim.
Adding two actions changed every seed's sequence: the totals in
`dcrfuzz_report.md` are for the generator before 8 Dec.

## The claim outcome (added 8 Dec)

The other half of the fix: the checker reports, per issuer, a 2-bit count of
its resolved COMMIT/LEAVE writes (`setup_seq`) and whether the latest was
refused (`setup_refused`); the CP waits for the count to move before it
retires the write. The model resolves every COMMIT (refused iff `foreign`,
`rejected` or `aliased` grew; a zero-size commit is not refused) and every
LEAVE (refused iff `leaves_refused` grew), and both harnesses compare the two
values with the counters (SimX `MemChecker::setup_seq/setup_refused`, the RTL
TB's ports). In the RTL harness:

- `--wait-setup` waits for the issuer's count after each COMMIT/LEAVE, as the
  CP does, and compares the outcome after every one.
- Without it the generated gaps stay, and only the count is compared, at the
  checkpoints: a refused leave resolves at once and a commit when it installs,
  so the refused bit is the last outcome to resolve, not necessarily the
  issuer's last write. A producer that waits never sees the difference.
- `--flood` (both harnesses) adds H_FLOOD, one tenant re-committing a large
  range 20 times back to back. With `--wait-setup` it agrees; without, it
  fills the pending FIFO (2 x tenants) and stops at the drop assertion, the
  flood bug at the checker.

Control: mutant 0x2000, a refused COMMIT/LEAVE reported as installed (the
checker before the fix), which also raises no queue error. Post-fix results:
`playground_2626/eval/results/dcrfuzz_f4/` (`eval/dcrfuzz_f4.sh`).

## Spec gaps and how they were settled

The model was first written from the document alone. Where the document is
silent the code says SPEC-GAP(n). Five of them disagreed with SimX on the first
run (`eval/results/dcrfuzz/spec_gaps/`). Each is settled as the
implementation does it; `--literal` brings the first reading back, and each
one alone reproduces its disagreements.

| Gap | Document | Settled as |
|---|---|---|
| 1 | COMMIT value | any value commits |
| 2 | range of a staged claim | granules `base>>L .. (base+size-1)>>L`, 64-bit end |
| 3 | BUF_JOINT bits naming no tenant | ignored (masked), not refused |
| 4 | "grant together with BUF_JOINT is refused" | refused iff the owner set is not {issuer}; JOINT = {issuer} is accepted |
| 5 | zero-size commit / leave | commit: no-op before D2, counted nowhere; leave: refused and counted |
| 6 | BUF_CONFINED value | any non-zero value |
| 7 | ignored EPOCH writes | not counted in epoch_bumps |
| 8 | `claims_unaligned` | counted once D2 and the grant checks pass, even if S1/T6/alias then refuse |
| 9 | staging reset values | 0, except BUF_EPOCH = NO_EXPIRY |
