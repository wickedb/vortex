# DCR fuzzer (checker setup interface)

Differential fuzzing of the checker's DCR window (claim, grant, revoke,
confine, leave) against a reference model written from
`playground_2626/checker_operations.md`.

| File | What |
|---|---|
| `model.h` | Reference model: per-issuer staging, header store, per-owner epochs, `judge`, counters, rule coverage; mutations (controls), spec-literal gap switches (`Literal`), known-RTL-deviation switches (`RtlCompat`) |
| `gen.h` | Seeded generator: interleaved multi-issuer sequences, biased to valid deep states, ~25% hostile actions (37 action kinds) |
| `model_test.cpp` | The model against the setup/judge cases of `hw/unittest/mem_checker` (50 checks) |
| `simx_fuzz.cpp` | Harness 1: model vs SimX `MemChecker`, directly or (`--via-cp`) through the C++ command processor's per-queue rings; ddmin minimisation |
| `../../../hw/unittest/dcr_fuzz/` | Harness 2: model vs the RTL checker (Verilator, the mem_checker TB's top); `ENTRIES`, `DEFAULT_PERMS` select the build |
| `run_mutants.sh` | Mutation controls: 10 mutants x 20 seeds, all checks and verdicts only |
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
(cd $U/dcr_fuzz && ./dcr_fuzz --seed 1 --n 20000 --rtl-compat 0x3c)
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
