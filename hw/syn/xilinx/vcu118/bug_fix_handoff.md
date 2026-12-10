# VCU118: handoff for the setup-path fix (rebuilds and board reruns)

For the two machines outside the development machine:

- **the licensed machine** (Vivado 2023.1 with an `xcvu9p` licence), which
  built the plain, full and enforce bitstreams (`SYNTH_HANDOFF.md`,
  `area_analysis.md`);
- **the board host** (Rocky Linux 9.7, Vivado Lab 2024.2, the VCU118 on
  USB-JTAG), which ran `board_run.md` §§5, 9 and 10.

It says what has to be redone once the RTL is reopened, in what order, and
which files to update. Read `SYNTH_HANDOFF.md` for the flow itself; nothing
in it changes except the revision and the list of builds.

**Superseded for builds by `launch_taint_handoff.md` (`rtl-freeze-2026-12-10`).**

## Status: tagged `rtl-freeze-2026-12-08`; start the rebuilds

The fix is built on vortex branch `setup-fix` (from `sec-mem-checker` @
`7bca44232`), in these commits:

| Commit | What |
|---|---|
| `d157cd523` | rtl: a claim's outcome goes back to its issuer, and the CP waits for it (A) |
| `76b898a46` | rtl/cp: a refused claim stops its queue until the host acknowledges (B) |
| `264269ad7` | sim: the C++ CP waits for a claim's outcome, as the RTL proxy does |
| `bb0db72f4` | sim/common: a refused claim stops its queue in the C++ CP |
| `f9aeb5310` | runtime: `VX_ERR_SETUP_REFUSED`, and `vx_queue_clear_error` to acknowledge it |
| `64f5c6f6a` | syn/xilinx/vcu118: read a claim's outcome, and hold a refused tenant |
| `3ba2f2f87` | syn/xilinx/vcu118: squat test for the board |
| `5602e9949` | tests/regression: squat |
| `bdaa8035c`, `c17724015`, `ad4804725` | tests that refuse a claim on purpose now expect the error (`authorship -m0`, `header_alias`, `sharepat -p4`) |
| `6ae8f0ef3`, `5ab3f0ec4` | DCR fuzzer: the sticky error, the claim outcome, the flood |
| `3220c5067` | SimX checker README |

Revalidation on the development machine is in "Validation done" at the end.
**The tag is `rtl-freeze-2026-12-08`** (annotated, on `4ece03874`, pushed
with the branch on 8 Dec). Check it out for every build below; later commits
on `setup-fix` change no RTL.

## What changes and why

The checker's setup path has two bugs (8 Dec), reproduced on `eval-v1` RTL
by `tests/regression/squat`:

- **Squat.** A refused claim is silent. A co-tenant M claims the granule a
  victim H is about to use, with a grant to H. H's claim is refused
  unnoticed, H's data lands under M's grant, and M reads it. If the granule
  is H's code slot, M's code runs as H.
- **Flood.** The checker queues commits in a 16-entry FIFO and drops one
  that finds it full. M can keep it full, so H's claim never installs and
  H's data lands in unclaimed memory.

The planned fix (owner's plan, `bug_fix.md` in the paper workspace):

- **A, the claim's outcome.** The checker reports, per tenant, a 2-bit
  count of its resolved COMMIT/LEAVE operations (`setup_seq`) and whether
  the latest was refused (`setup_refused`). A producer snapshots the count,
  writes, and waits for it to move, so the FIFO cannot fill. Two new output
  vectors leave `Vortex_axi`; the board wrapper connects them to two
  read-only registers in `vx_vcu118_ctrl`: **`SETUP_SEQ` at 0x30** (2 bits
  per tenant) and **`SETUP_REFUSED` at 0x34** (1 bit per tenant).
- **B, sticky queue error.** The command processor stops a queue whose
  claim was refused until the host acknowledges. The board build has no
  command processor, so B isn't in the bitstreams. On the board the host
  script plays that role with the new `commit` op (below).

The fix touches only the setup path: no kernel-path logic, header or label
changes. The checker gains a few dozen FFs per instance (the per-tenant
count and bit, and the issuer in each FIFO entry), so expect the area
figures to move in the first decimal at most. Every benchmark cycle count on
rtlsim is unchanged (see the end).
The board wrapper and host scripts change with it; those changes come in the
tagged commits. **Don't change anything under `hw/rtl` or the wrapper
yourself.**

## Rules (as before)

- Commits by `wickedb <wickedb@users.noreply.github.com>`, no Co-Authored-By
  trailers, one atomic change per commit, in the style of the existing
  `syn/xilinx/vcu118:` commits. **Don't push.** The owner reviews first.
- Same Vivado (2023.1), directives, 100 MHz clock and harness for every
  build. If one build needs a change, make it for all of them.
- DCPs, bitstreams and the board bundle don't go in git (too big). Record
  their MD5 and SHA-256 in `board_run.md`. The owner archives them (one
  archive with a DOI for the artifact).

---

## Part A: the licensed machine

### A1. Trees

Check out `rtl-freeze-2026-12-08` and configure four trees from it (`SYNTH_HANDOFF.md` §3).
Use fresh tree names, so the 4 Dec trees stay as they are for comparison:

| Tree | `VX_CONFIGS` | Why |
|---|---|---|
| `build_plain_f4` | `-DVX_CFG_NUM_CORES=2 -DVX_CFG_L2_ENABLE -DVX_CFG_L3_ENABLE` | Baseline. The fix leaves it unchanged in principle, but rebuild it so every figure comes from one tag |
| `build_full_f4` | plain + `-DVX_CFG_CHECKER_ENABLE -DVX_CFG_CHECKER_TAINT_ENABLE -DVX_CFG_CHECKER_TENANT_FROM_LAUNCH` | The report-only control bitstream for the board |
| `build_enforce_f4` | full + `-DVX_CFG_CHECKER_ENFORCE=1` | The paper's area figure (enforce − plain) and the board's main bitstream |
| `build_enforcent_f4` | enforce **without** `-DVX_CFG_CHECKER_TAINT_ENABLE` | Was pending from 8 Dec: isolates confinement's (taint's) area. Not needed on the board |

The board flow adds `-DSYNTHESIS -DVIVADO -DVX_CFG_EXT_F_DISABLE` itself,
as before. Before each long run, confirm the defines in the generated source
list (`+define+VX_CFG_CHECKER_ENFORCE=1` where expected, and
`CHECKER_TAINT_ENABLE` absent in `enforcent`).

### A2. Build

As in `SYNTH_HANDOFF.md` §5 (`make bd`, then `make build`). The 4 Dec
builds took about 5 h for three, so budget about 7 h for four, or run two at
a time if memory allows (about 32 GB each). Also get the kernel preload as
in §4 of that file.

### A3. Reports per build

From each tree's `hw/syn/xilinx/vcu118/`:

- `utilization_impl.rpt` (hierarchical, post-route): the area numbers.
  Compare the `vortex` subtree **and** Vortex without the harness control
  block, as `area_analysis.md` §3 does (the control block grows by the two
  new registers, so subtract it again).
- `utilization_synth.rpt`, `timing.rpt`, `route.rpt`, `drc.rpt`, `build.out`.
- Timing inside Vortex: `vx_paths.tcl` over the routed DCP
  (`perf_analysis_prelim.md` §7) gives the CSV of the 1,000 worst Vortex
  paths and the worst slack from and to checker and label cells. Check that
  no checker cell appears among them, the new outcome logic (`seq_r`,
  `refused_r`, the FIFO's issuer field) included.
- Optional, was pending: `report_power` on the enforce and plain routed
  DCPs (vectorless, default activity). Report it only as the tool's estimate.

### A4. Bring back

- The reports and CSVs above, per build, into
  `hw/syn/xilinx/vcu118/reports/<build>_f4/`. If the owner prefers the
  layout used so far, put them wherever the 4 Dec reports went.
- `vcu118_vortex.bit` and `.ltx` for **full** and **enforce**, to the board
  host, with checksums.
- MD5 and SHA-256 of every bitstream and routed DCP.

### A5. Files to update (licensed machine)

| File | What changes |
|---|---|
| `area_analysis.md` | Every table in §§1, 3, 4 and 6 from the new builds. §2 gains the `enforcent` build. A new subsection gives the cost of the fix: the pending/refused logic in the checker units and the two harness registers. A new "full − enforcent" split gives taint's cost, the confinement mechanism the paper describes. State the tag in the first lines |
| `perf_analysis_prelim.md` | §2 builds, §3 whole-design timing (WNS per build), §4 inside-Vortex tables from the new `vx_paths` CSVs, §7 unchanged unless the script changed |
| `vcu118_bringup_machine.md` | §1 what was built, §2 results and "Timing: full vs plain" |
| `SYNTH_HANDOFF.md` | The revision paragraph (the new tag) and the build table (four builds) |
| `README.md` | "Status": the new tag and the bitstream set |

Keep the 4 Dec numbers in each file as a short "before the fix" row or
paragraph, so the paper's change can be read off.

---

## Part B: the board host

Every board run is first run in the Verilator testbench (`make tbsim`,
`tbsim/tb <script>.vxh`), and the board dumps must be byte-identical to the
testbench's, as in §10. Keep one folder per run under
`~/vcu118_board_bundle/`, with the log, dumps and checker output.

### B0. Now, on the existing bitstreams (before the fix)

This records the squat on the frozen RTL that the paper's current board
exhibits use (`rtl-freeze-2026-12-04`).

Scripts: `host/vxh_squat.py` and `host/check_squat.py` (commit `3ba2f2f87`,
the board version of `tests/regression/squat`). They use the twotenant
kernel in `-L` mode (`twotenant.bin`, MD5 `17f9cb87da9a5629d64f66f9d913d7af`,
built as for §9). The board has no command processor, so H's data is
written by H's kernel, not uploaded:

1. M claims the granule at `0x80100000` (`CODE + 1 MB`) as its own, with an
   R|W grant to H (issuer M).
2. H claims the same granule (issuer H). On this RTL the refusal is silent.
3. H's launch writes its mark (twotenant's `MARK_T0` pattern) into that
   granule.
4. M's launch reads the granule into its probe buffer in the LOW window.
5. The host dumps `sq_probe_m.bin`, `sq_origin_h.bin` and `sq_granule.bin`.

Generate with `--old` (plain DCR COMMITs; the 4 Dec bitstreams have no
outcome registers):

```sh
python3 host/vxh_squat.py --bin twotenant.bin --types <tree>/sw/VX_types.h \
  --cores 2 --warps 4 --threads 4 --entry 0x80000024 --old [--no-squat] --out squat.vxh
python3 host/check_squat.py --dir <run dir> --expect leak|denied
```

| Bitstream (4 Dec) | Script | `check_squat --expect` | Testbench (8 Dec, pre-fix enforce RTL) |
|---|---|---|---|
| enforce `042ab76b…` | `--old` | **`leak`**, 64/64: the attack lands on the frozen RTL | leak, 64/64 (`.vxh` MD5 `51536874…`) |
| enforce | `--old --no-squat` | `denied`: H's claim installs, M reads poison | denied, 64/64 poison (`3aa9f8a7…`) |
| control (full) `212f40a5…` | `--old` | `leak` | not run |

### B1. After the tag: reprogram and recheck

On the new **enforce** and **full** bitstreams:

| Run | Script | Expected |
|---|---|---|
| `vecadd` | `vecadd.vxh` (unchanged) | PASSED, exit code 0 (§5) |
| `twotenant` enforce / control | `twotenant.vxh` (unchanged: no grants) | as §9: enforce refuses, control leaks; cross-checks fail as before |
| `confine` ×4 | `confine.vxh` as on 8 Dec (unchanged: plain COMMITs, which the new RTL still accepts) | as §10, every column, on both bitstreams |
| `squat` | `vxh_squat.py` (default) | enforce: `--expect held`. H's `commit` is refused, H is held, H's launch never runs, M reads none of H's marks |
| `squat --ignore` | H carries on past the refusal | enforce: `--expect leak`, 64/64. The control: stopping on the refusal is what blocks it |
| `squat --no-squat` | baseline | enforce: `--expect denied`. H's claim installs, M reads poison |
| `squat` on full (ENFORCE=0) | default | `--expect held`, as enforce: a claim is refused whether or not enforcement is on. (`--no-squat` and `--ignore` leak on full: report-only) |

Testbench results for these (`build_vcu118_fx`, 8 Dec, fixed RTL; `.vxh`
MD5 prefixes): enforce squat held (`29210262…`), `--no-squat` denied
(`aa4ae808…`), `--ignore` leak (`d65a628a…`); full squat held
(`24579ca7…`), `--no-squat` leak (`08e6acac…`), `--ignore` leak
(`64eb4f74…`). The board dumps must be byte-identical to the testbench's.

The `commit ISSUER [ignore]` op (in `vx_host.tcl` and the testbench,
`64f5c6f6a`) snapshots `SETUP_SEQ`, writes the COMMIT, waits until the
issuer's count moves, and on a refused bit in `SETUP_REFUSED` holds that
tenant: its later `dcrw` and `start` lines are skipped and a `waitidle`
after a skipped start is a no-op. With `ignore` it only logs. Record those
log lines. This is the host-side stand-in for the command processor's hold;
the hold itself is tested on xrtsim (`squat`, all modes), since the board
has no command processor.

### B2. Bring back

- Logs, dumps (`sq_*.bin`, `cf_*.bin`, `tt_*.bin`), `check_*.py` outputs and
  the testbench comparisons. They are small, so they go in the repo under
  `hw/syn/xilinx/vcu118/board/<run>/`, or wherever the 7–8 Dec ones went.
- MD5 of every `.bin` and `.vxh` used.
- `RUN_CYCLES` per launch, though they are not performance data (§10
  caveats).

### B3. Files to update (board host)

| File | What changes |
|---|---|
| `board_run.md` | Top paragraph: the new tag. §1 summary and §3 revision, configuration (add the claim status registers to the checker row), implementation results and artifacts (new checksums). §9: the enforce-build table (new WNS, LUT/FF), artifacts, and the results table rerun. §10: artifacts (`confine.vxh` MD5s, unchanged), results rerun. **New §11 "Squatting (8 Dec fix)"**: the B0 runs on the old bitstreams and the B1 runs on the new, with the same structure as §§9–10 (test, procedure, results, cross-checks, caveats) |
| `README.md` | "Host scripts": the `commit` op, `vxh_squat.py`, `check_squat.py` |
| `vcu118_bringup_machine.md` | The two new registers (0x30, 0x34) and the `commit` op |

The 4 Dec bitstreams' results stay in `board_run.md` as history, marked
"before the fix". The paper will cite the new tag for area and every board
exhibit.

---

## What the owner does with it (development machine, for reference)

- Moves the paper's area figures (abstract, intro, evaluation, Overleaf
  notes), the December review and the eval plan to the new numbers.
- Adds the squat and flood rows, with their controls, to the security
  analysis and the board exhibits.
- Archives the DCPs, bitstreams and board bundle with their checksums.

---

## Validation done (development machine, 8 Dec, `setup-fix`)

- Unit TBs: `mem_checker` (outcome cases, 105 checks), `cp_dcr_proxy`
  (the wait), `cp_engine` (the hold), `cp_axil_regfile` (write one to
  clear), all pass. (`cp_axil_regfile` T11 fails on `sec-mem-checker`
  already, before this work.)
- `squat`: SimX taint 0 and 1, every mode PASS except `-D -I` (FAIL, the
  control). rtlsim L2+L3 (taint off and on): code, `-J`, `-N` PASS; `-D -F`
  installs H's claim with no drop (66 claims, 66,561 headers), though M's
  download still reads it because rtlsim's DMA is unchecked (known). xrtsim
  L2 (taint off and on): all PASS, `-D -I` FAIL as the control.
  (`playground_2626/eval/results/f4/squat.out`)
- SimX gate at `5602e9949` (126 runs): 116 verdicts as before the fix (the
  12 expected control failures included). The other 10 were `header_alias`
  and `authorship -m0` (with and without `-L`), which refuse a claim on
  purpose and failed on the new error; with the tests fixed they pass on
  SimX L1 and L2+L3 (rerun individually). `sharepat -p4`, outside the gate,
  likewise.
- DCR fuzzer: 0 disagreements (SimX 22 × 100k sequences, RTL 11 × 20k with a
  waiting producer, with and without the flood); 14 mutants caught 40/40;
  without waiting, the flood stops at the drop assertion, as the control.
- Board testbench: as in B0 and B1 above.
- Cycle identity (`eval/revalidate_f4.sh`, fresh `f4` trees at
  `c17724015`): the headline benchmarks (L2+L3, base and full, 12 rows) and
  the L2 and L3 appendix (8 rows) are identical to `eval-v1` in cycles and
  DRAM requests. The fix moves no measured number.
- Attack table, RTL half: rtlsim gate (52 runs), taint (33), `-L` (51),
  codeswap (2) and xrtsim (5): every verdict, cycle count and DRAM request
  count identical to `eval-v1`; 8-core `residue -t` passes.
  (`playground_2626/eval/results/f4/`; a first attempt whose builds failed on
  Vitis's `libstdc++` is kept in `results/f4_bad_ldpath/`.)
