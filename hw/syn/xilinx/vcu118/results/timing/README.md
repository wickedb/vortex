# VCU118 timing-path analysis outputs

The data behind `perf_analysis_prelim.md` §3–§5 (branch `sec-mem-checker`):
the 1,000 worst setup paths inside Vortex for each build, and the worst slack
into and out of the checker and the cache-label cells.

| File | What |
|---|---|
| `vx_paths.tcl` | the script, as quoted in `perf_analysis_prelim.md` §7 |
| `vx_paths_<b>.csv` | the 1,000 worst Vortex-internal setup paths: slack, logic levels, data-path and route delay, skew, whether a checker or label cell is on the path, start and end pins |
| `worst_slack_<b>.txt` | the script's console lines: number of checker (`*chk_inst*`) and label (`*label*`) cells, and the worst slack from and to them |

Run with Vivado 2023.1 (`unset LD_PRELOAD` first if the shell preloads a
system Tcl), on each build's routed checkpoint:

```
vivado -mode batch -nojournal -source vx_paths.tcl -tclargs <design_1_wrapper_routed.dcp> vx_paths_<b>.csv
```

**Regenerated.** The outputs of the original analysis were not kept. These
were produced on 8 Dec 2026 by running the same script on the same routed
checkpoints (SHA-256 in `../synth/README.md`). They match the figures in
`perf_analysis_prelim.md` §4:

| | plain | full | enforce |
|---|---|---|---|
| Worst Vortex path, slack | +1.845 ns | +0.736 ns | +1.450 ns |
| Median slack of the 1,000 | 2.681 ns | 1.932 ns | 2.292 ns |
| Checker/label paths among the 1,000 | 6 | 0 | 0 |
| Worst slack into or out of `chk_inst` | no cells | +2.255 ns | +3.198 ns |
| Worst slack into or out of label cells | +5.104 ns | +4.284 ns | +2.961 ns |

In plain, the 6 checker/label paths all pass through one register,
`l2cache/.../g_banks[2].bank/reg_s0/fbuf_label_r_reg[0]`. It is a label
register that holds a constant when there is no checker
(`perf_analysis_prelim.md` §4, note 1). The worst of the six has +2.85 ns
of slack.

## After the setup-path fix (`rtl-freeze-2026-12-08`)

The `_f4` files are the same analysis on the four builds at the fix tag
(`../synth/*_f4`, checkpoint SHA-256 in `../synth/README.md`), run on
8 Dec 2026 with the same `vx_paths.tcl`:

| | plain_f4 | full_f4 | enforce_f4 | enforcent_f4 |
|---|---|---|---|---|
| Worst Vortex path, slack | +2.091 ns | +1.594 ns | +0.838 ns | +0.864 ns |
| Median slack of the 1,000 | 2.939 ns | 2.349 ns | 2.601 ns | 1.965 ns |
| Checker/label paths among the 1,000 | 0 | 63 | 0 | 1 |
| Worst slack into or out of `chk_inst` | no cells | +2.323 ns | +3.113 ns | +2.475 ns |
| Worst slack into or out of label cells | +5.101 ns | +2.700 ns | +2.951 ns | +3.219 ns |

The 63 paths in full_f4 all run from the checker's pending-FIFO state to
the check stage (`s1_data`), +2.323 to +2.549 ns; the one in enforcent_f4
is the L1 memory arbiter's `scrubbed_r`, +1.988 ns.

Also:

| File | What |
|---|---|
| `fix_cells.tcl`, `fix_cells_{full,enforce}_f4.txt` | worst slack from and to the registers the fix adds (`seq_r`, `refused_r`, `ins_iss`) and the pending FIFO, and to any `*ctrl*setup*` register (there are none: the control block reads the checker's outputs directly) |
| `power.tcl`, `power_{plain,enforce}_f4.rpt`, `…_hier.rpt` | `report_power` on the routed checkpoint with default (vectorless) activity: the tool's estimate only, see `perf_analysis_prelim.md` §5 |

## After the IO-aperture fix (`rtl-freeze-2026-12-09`)

The `_f5` files are the same analysis on the four builds at that tag
(`../synth/*_f5`, checkpoint SHA-256 in `../synth/README.md`), run on
10 Dec 2026 with the same `vx_paths.tcl`, `fix_cells.tcl` and `power.tcl`:

| | plain_f5 | full_f5 | enforce_f5 | enforcent_f5 |
|---|---|---|---|---|
| Worst Vortex path, slack | +1.358 ns | +1.599 ns | +1.207 ns | +1.393 ns |
| Median slack of the 1,000 | 2.505 ns | 2.722 ns | 2.049 ns | 2.266 ns |
| Checker/label paths among the 1,000 | 2 | 248 | 5 | 180 |
| Their slack | +2.627 to +2.668 ns | +2.243 to +2.902 ns | +2.186 to +2.281 ns | +2.053 to +2.475 ns |
| Worst slack into or out of `chk_inst` | no cells | +2.243 ns | +2.662 ns | +3.037 ns |
| Worst slack into or out of label cells | +3.286 ns | +3.332 ns | +2.654 ns | +2.053 ns |

- plain_f5: both paths start at the constant `fbuf_label_r` of L2 bank 3.
- full_f5: 229 run from the pending-FIFO state to `s1_data` (the stall
  path of full_f4), 11 from the DCR request issuer to the checker's
  `epoch_r`, 8 are in the L2 cache.
- enforce_f5: all 5 go through the stack check (`chk_stack_allow`) of the
  L2 bank 2 MSHR store.
- enforcent_f5: all 180 start at L2 bank 1's `fbuf_label_r[0]` and end in
  the same bank's `core_rsp_queue`.

`fix_cells_{full,enforce}_f5.txt`: the 8 Dec fix's registers have at
least +4.361 ns (full, into `refused_r`) and +4.669 ns (enforce, into
`seq_r`); the pending FIFO +2.243 and +3.103 ns.

`power_{plain,enforce}_f5.rpt`: 5.610 W and 5.385 W on chip (Vortex IP
2.071 and 1.861 W), vectorless, Medium confidence. As with `_f4`, the
estimate puts enforce below plain and is not a power cost for the checker.

## Launch-wide taint (`rtl-freeze-2026-12-10`)

The `_f6` files are the same analysis on the five builds at that tag
(`../synth/*_f6`), run on 10 Dec 2026 with the same scripts, plus
`lt_cells.tcl`: the worst setup slack from and to launch-wide taint's
registers, the pool in `Vortex` (`lt_r`, `lt_ctx_r`, `lt_ctx_valid_r`) and
each socket's `taint_r` (`lt_cells_{full,enforce,enforcelt}_f6.txt`).

For plain, full, enforce and enforcent the option is off, and every output
(`vx_paths`, worst slack, `fix_cells`, power) is identical to `_f5`.

| | enforce_f6 | enforcelt_f6 |
|---|---|---|
| Worst Vortex path, slack | +1.207 ns | +1.347 ns |
| Median slack of the 1,000 | 2.049 ns | 2.283 ns |
| Checker/label paths among the 1,000 | 5 | 0 |
| Worst slack into or out of `chk_inst` | +2.662 ns | +2.643 ns |
| Worst slack into or out of label cells | +2.654 ns | +2.576 ns |
| `lt_r` / `lt_ctx_r` / `lt_ctx_valid_r`, worst | no cells | +4.895 / +3.462 / +3.735 ns |
| socket `taint_r`, worst | +4.046 ns | +4.887 ns |

No launch-taint register is on any of enforcelt's 1,000 worst Vortex paths.
`power_enforcelt_f6.rpt`: 5.344 W on chip (Vortex IP 1.814 W), vectorless,
Medium confidence; like the others, not a power cost.
