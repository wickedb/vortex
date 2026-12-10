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
| `plain_f4` | none | 8 Dec 2026 |
| `full_f4` | as `full` | 8 Dec 2026 |
| `enforce_f4` | as `enforce` | 8 Dec 2026 |
| `enforcent_f4` | as `notaint` | 8 Dec 2026 |
| `plain_f5` | none | 10 Dec 2026 |
| `full_f5` | as `full` | 10 Dec 2026 |
| `enforce_f5` | as `enforce` | 10 Dec 2026 |
| `enforcent_f5` | as `notaint` | 10 Dec 2026 |
| `plain_f6` | none | 10 Dec 2026 |
| `full_f6` | as `full` | 10 Dec 2026 |
| `enforce_f6` | as `enforce` | 10 Dec 2026 |
| `enforcent_f6` | as `notaint` | 10 Dec 2026 |
| `enforcelt_f6` | enforce + `CHECKER_LAUNCH_TAINT` | 10 Dec 2026 |

The first four builds are of `rtl-freeze-2026-12-04`. The four `_f4` builds
are of `rtl-freeze-2026-12-08`, which adds the setup-path fix (the checker
reports each claim's outcome to its issuer, in the control registers
`SETUP_SEQ` 0x30 and `SETUP_REFUSED` 0x34). They were built from branch
`setup-fix`: `full_f4` and `enforce_f4` at `ee7f23ad8`, `plain_f4` and
`enforcent_f4` at `2458ff627`. Both commits differ from the tag only in
documentation files. Each `_f4` folder also holds the build's `build.out`.

Per build:

| File | Command (from `project.tcl`, after `open_run impl_1`) |
|---|---|
| `utilization_synth.rpt` | `report_utilization -hierarchical -hierarchical_percentages`, synthesized design |
| `utilization_impl.rpt` | the same, routed design |
| `timing.rpt` | `report_timing_summary -max_paths 20` |
| `route.rpt` | `report_route_status` |
| `drc.rpt` | `report_drc` |

Vivado crashed after routing the `plain` build (4 Dec). Its routed reports were then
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
| `plain_f4` | `097cd9982d431999f491c3f9eb4e9e27` | `24354bf9650fcd7430b88d0c165201eb8d031b24f01bc06c12a5948acaebb72b` | `b8de40cb784ab4fd338dc9e756e3b9bfd2555fc28e92c524e371a58f3ce18f76` (172,328,277) |
| `full_f4` | `0dfaa6ed818d6ef9d511d94354f8f71c` | `3cf0524a3293774540289ba6fa5bc1ac14c458aad818195ca5d7758fc2a80f44` | `adc6c33ebbe07adc5abc1287efd99ce2fff5a8adbf986f5d2dc8a0e12f532d20` (180,383,938) |
| `enforce_f4` | `93410060f1b811194cccc6e223144c3b` | `5858cd6d7910c991a175187d8e5c045252bdd872ff8e16b8f140a68d0dac7d50` | `676e61c8001fa72d49d2997208988d51465b52fb79ef07b6e83c794ba1541a41` (181,725,079) |
| `enforcent_f4` | `9d397a719b28f7510271b9fd85bace27` | `b89f67d173fee0e35cd00ec09de0e3f0cf0ceb78966cdf6e3b6d288f89fd0c58` | `92b0113fc28bde181d2621a44c81b25894c3483f010b24c0003958adb5673422` (180,602,355) |
| `plain_f5` | `4f3d624a23220ca142d9d313d7f11f39` | `735a02faa5277a112f119ed1e56b05af27d06aaced0e1557e97c6f5dd7286185` | `16c36f0a53663a09bec99588eaad4c82e4082ab4227b475b9047bb12d167579e` (171,834,918) |
| `full_f5` | `3fe7a1638762de0df6ef2384978384d9` | `737622f7bc58b7ec8907fff13e331317155f4fce4b75c7e833e09c94a82e685a` | `97b05fa6a4a38dfdcea397afda0fc0a25e9ea2425ba3722498b884dbd57bb90f` (180,492,571) |
| `enforce_f5` | `b37e7bca7e20b5d6e855c88f779963e8` | `2d67e0de46ec058dbd374d3579ed8e438bec9a575ce9c2e18c1ff2b235a486eb` | `f34448be0751b620d737d93fba2fe6a61f4236b4751a48156ee013e941ab7251` (182,259,175) |
| `enforcent_f5` | `e1d82ede93fc7921c50854f372130162` | `c89d06a8ef80d59e788a984af2b2f8443ac2aa27e5315a6c4a33b4d69f79be35` | `2d8b68600af69ec5d74a100c88bf132436d3f09034f931c9516f00828bf91714` (181,451,790) |
| `plain_f6` | `95629176c1187ac8cb54f1d29691905d` | `b24ee4db6101d2b4b3c639c6b5d18a1653fd981424e71c3ab38659acd40e1574` | `958302465d85d3c90f3828d43d00e7290362957ea972e732371a968e6b740f64` (171,826,782) |
| `full_f6` | `a802b4f7d7a8fac562ca20485112bfd4` | `854fdf3a43ae8c4fc95295e9892ad7dd740f56db1210ec227035f1cbe6d92f0d` | `6151713afa58e62b44376468b70bbb62656e96c50ea3129d2c815561e6dcedb8` (180,489,813) |
| `enforce_f6` | `79d90b9cc71dbf1b3320ed5c04366044` | `a0279f9616288d814e2ea280ea92a1e09eb5387c8db20787fdd5aa9110a08bd2` | `5a93a4c4bbd7193dc2b4f253ee4ce105691da9b2b3709e65cdcd77bbee3e6d7a` (182,274,246) |
| `enforcent_f6` | `41f44c3980d3e1206656bb14a3d156ac` | `635395c4257a187994d1a1f799f5b621c184546b321e09ec9100b0a268fd50a8` | `462a0902848dce41052effee403fd002e04d39df59dc640db06e2ec7534e102c` (181,463,520) |
| `enforcelt_f6` | `3796794f45dc817b1be505a52e2a56e9` | `25c215d4d3548f34db3bffe900c711eb54a53eee8a0f963d688709aaa3dc8480` | `6a4af2682be0310464a99f2129a8544d7103c39c955026af91f50c2ac49e7c56` (181,300,045) |

All seventeen builds share the same `vcu118_vortex.ltx`, MD5
`f92b6645262a80a21b10c66a29c06008`. The `full` and `enforce` bitstreams
are the ones in `board_run.md` §§5, 9, 10 and the "before the fix" runs of
§11. The `full_f4` and `enforce_f4` bitstreams are the ones the board runs
after the fix use (`../board/f4_*`). The `_f4` checkpoints are in
`build_<b>_f4/hw/syn/xilinx/vcu118/project_1/project_1.runs/impl_1/` of
the `setup-fix` worktree on the licensed machine.

The `notaint` build exists only to measure taint's area (enforce −
notaint, `area_analysis.md`). It was implemented, not run on the board.
It used the same kernel image as `enforce`. It meets timing at 100 MHz:
WNS +0.479 ns, WHS +0.010 ns, fully routed, and the same 31 DRC
violations as the other builds.

The `_f4` builds all meet timing at 100 MHz, are fully routed and have the
same 31 DRC violations as the earlier builds:

| Build | WNS | WHS | Routed nets |
|---|---|---|---|
| `plain_f4` | +0.629 ns | +0.009 ns | 269,837, 0 errors |
| `full_f4` | +0.546 ns | +0.009 ns | 285,455, 0 errors |
| `enforce_f4` | +0.444 ns | +0.009 ns | 286,105, 0 errors |
| `enforcent_f4` | +0.605 ns | +0.009 ns | 284,530, 0 errors |

`enforcent_f4` is `notaint` rebuilt at the new tag (enforce without taint,
for `area_analysis.md` §7). It was not run on the board.

## After the IO-aperture fix (`rtl-freeze-2026-12-09`)

The four `_f5` builds are of `rtl-freeze-2026-12-09` (`8dd1b53bd`), built
at that commit. The tag adds two RTL changes to `rtl-freeze-2026-12-08`:
the checker refuses a write to the IO aperture (console, exit status) from
a tainted core, and the scrub at a kernel change clears MCYCLE and
MINSTRET. Same configurations, flow, Vivado version and kernel image as
the `_f4` builds. All meet timing at 100 MHz, are fully routed and have
the same 31 DRC violations:

| Build | WNS | WHS | Routed nets |
|---|---|---|---|
| `plain_f5` | +0.404 ns | +0.009 ns | 269,690, 0 errors |
| `full_f5` | +0.382 ns | +0.009 ns | 285,302, 0 errors |
| `enforce_f5` | +0.570 ns | +0.010 ns | 286,271, 0 errors |
| `enforcent_f5` | +0.364 ns | +0.010 ns | 284,551, 0 errors |

The `full_f5` and `enforce_f5` bitstreams are the ones in `../board/f5_*`.
`enforcent_f5` was not run on the board. The `_f5` checkpoints are in
`build_<b>_f5/hw/syn/xilinx/vcu118/project_1/project_1.runs/impl_1/` of
the `setup-fix` worktree on the licensed machine.

## Launch-wide taint (`rtl-freeze-2026-12-10`)

The five `_f6` builds are of `rtl-freeze-2026-12-10` (`cd31f8696`), built
at that commit. The tag adds launch-wide taint behind
`VX_CFG_CHECKER_LAUNCH_TAINT`, off by default; `enforcelt_f6` is enforce
with it on. With the option off, `plain_f6`, `full_f6`, `enforce_f6` and
`enforcent_f6` have the same configuration data as their `_f5` builds:
their bitstreams differ from `_f5` only in the 5–6 header bytes holding
the build date, and their timing and utilization reports give the same
figures. All meet timing at 100 MHz, are fully routed and have the same
31 DRC violations:

| Build | WNS | WHS | Routed nets |
|---|---|---|---|
| `plain_f6` | +0.404 ns | +0.009 ns | 269,690, 0 errors |
| `full_f6` | +0.382 ns | +0.009 ns | 285,302, 0 errors |
| `enforce_f6` | +0.570 ns | +0.010 ns | 286,271, 0 errors |
| `enforcent_f6` | +0.364 ns | +0.010 ns | 284,551, 0 errors |
| `enforcelt_f6` | +0.424 ns | +0.009 ns | 286,218, 0 errors |

The `enforce_f6` and `enforcelt_f6` bitstreams are the ones in
`../board/f6_*`. The `_f6` checkpoints are in
`build_<b>_f6/hw/syn/xilinx/vcu118/project_1/project_1.runs/impl_1/` of
the `setup-fix` worktree on the licensed machine.
