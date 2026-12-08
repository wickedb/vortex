# VCU118 implementation reports

Post-route reports of the VCU118 builds, the data behind
`area_analysis.md` and `perf_analysis_prelim.md` (branch `sec-mem-checker`).
Vivado 2023.1, `xcvu9p-flga2104-2L-e`, default directives, 100 MHz, the
board harness of `hw/syn/xilinx/vcu118`. All builds share the base
configuration `-DVX_CFG_NUM_CORES=2 -DVX_CFG_L2_ENABLE -DVX_CFG_L3_ENABLE`,
plus `-DSYNTHESIS -DVIVADO -DVX_CFG_EXT_F_DISABLE`, which the flow always adds.

| Build | Extra `VX_CONFIGS` | Reports dated |
|---|---|---|
| `plain` | none | 4 Dec 2026 |
| `full` | `CHECKER_ENABLE CHECKER_TAINT_ENABLE CHECKER_TENANT_FROM_LAUNCH` | 4 Dec 2026 |
| `enforce` | full + `CHECKER_ENFORCE=1` | 7 Dec 2026 |
| `notaint` | `CHECKER_ENABLE CHECKER_TENANT_FROM_LAUNCH CHECKER_ENFORCE=1`: enforce without `CHECKER_TAINT_ENABLE` | 8 Dec 2026 |

Per build:

| File | Command (from `project.tcl`, after `open_run impl_1`) |
|---|---|
| `utilization_synth.rpt` | `report_utilization -hierarchical -hierarchical_percentages`, synthesized design |
| `utilization_impl.rpt` | the same, routed design |
| `timing.rpt` | `report_timing_summary -max_paths 20` |
| `route.rpt` | `report_route_status` |
| `drc.rpt` | `report_drc` |

Vivado crashed after routing the `plain` build. Its routed reports were then
written from the routed checkpoint by `plain/post_impl.tcl`, which runs the
same commands as `project.tcl`.

## Not included

The routed checkpoints and the bitstreams are not in the repository (the
checkpoints are over 100 MB each). They are on the licensed machine, in
`build_<b>/hw/syn/xilinx/vcu118/`. Their checksums:

| Build | `vcu118_vortex.bit` MD5 | `vcu118_vortex.bit` SHA-256 | `design_1_wrapper_routed.dcp` SHA-256 (bytes) |
|---|---|---|---|
| `plain` | `4a0537863554e1c88c54d94310384b83` | `32451e44f70ba5d3f72c3be8cb1f56d032e678a5f43545030bd8d0348eed58fa` | `eb44dfe2c8a2a651819523d97f70e20c254a542aa91a8cab470b9392d74c021b` (171,900,594) |
| `full` | `212f40a5c8e9fef95b0c073a3bef03ba` | `1620f0b64dafce52b32c513c6b024e6bab73018bbbecb47072eda948cf61806c` | `6e60bbe158e4ce650a622eea0ae624c62514f9abc4aabaa8c9a11c84ca7a3850` (181,023,018) |
| `enforce` | `042ab76b64519d94e2784d89a1efa964` | `f2f3e935ed5add8d7ae4d5a2729b5622f80dddeeaaf24b9679828a771fe706d8` | `c0cc4ca2b7b8ecf3ff75db79a73c81ba51da7597c6f17af28690c94f2a2cd3b8` (181,687,894) |
| `notaint` | `eec4c463a7af1aa38767917d7641f123` | `63266ae2e4f9af0d86e92972f3907a06857ef419bbe34e1a44d61557f91a665a` | `ed11cd54937a0695147aeeb2fa3058c6296357bbe554b3c4893c0d24f5a250c5` (181,035,841) |

All four builds share the same `vcu118_vortex.ltx`, MD5
`f92b6645262a80a21b10c66a29c06008`. The `full` and `enforce` bitstreams
are the ones in `board_run.md`.

The `notaint` build exists only to measure taint's area (enforce −
notaint, `area_analysis.md`). It was implemented, not run on the board.
It used the same kernel image as `enforce`. It meets timing at 100 MHz:
WNS +0.479 ns, WHS +0.010 ns, fully routed, and the same 31 DRC
violations as the other builds.
