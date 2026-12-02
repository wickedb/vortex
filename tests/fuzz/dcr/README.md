# DCR fuzzer (checker setup interface)

Differential fuzzing of the checker's DCR window (claim, grant, revoke,
confine, leave) against a reference model written from
`playground_2626/checker_operations.md`.

| File | What |
|---|---|
| `model.h` | Reference model: per-issuer staging, headers, per-owner epochs, `judge`, counters, rule coverage, mutations (controls), spec-literal gap switches |
| `gen.h` | Seeded generator: interleaved multi-issuer sequences, biased to valid deep states, ~25% hostile actions |
| `model_test.cpp` | The model against the setup/judge cases of `hw/unittest/mem_checker` (50 checks) |
| `simx_fuzz.cpp` | Harness 1: model vs SimX `MemChecker` (linked from a SimX build tree), with ddmin minimisation |
| `repro_selfalias.cpp` | Reproducer for finding F1 (below) |

## Build and run

```sh
export VORTEX_HOME=<this worktree>
mkdir -p $VORTEX_HOME/build_fz && cd $VORTEX_HOME/build_fz && ../configure --xlen=32 --tooldir=<tools>
nice -n 19 make -C sim/simx -j8                 # SimX objects the harness links
make -C $VORTEX_HOME/tests/fuzz/dcr BUILD_DIR=$VORTEX_HOME/build_fz
cd tests/fuzz/dcr
./model_test
./simx_fuzz --seed 1 --n 100000 --csv simx.csv --cov cov.csv --min-out min.txt
./simx_fuzz --seed 3 --n 100000 --default-perms 5          # D9 R|X default
./simx_fuzz --seed 2 --n 100000 --entries 16               # small header store (see F1)
./simx_fuzz --seed 1 --n 100000 --mut 0x1                  # a control: must report a disagreement
./simx_fuzz --seed 1 --n 2000 --literal 0x200              # a spec-literal gap reading: must disagree
```

Options: `--mut` takes a `Mutation` mask from `model.h`, `--literal` a
`Literal` mask. Exit code 1 means a disagreement was found.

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
