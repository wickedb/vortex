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
