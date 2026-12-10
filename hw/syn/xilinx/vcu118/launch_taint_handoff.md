# VCU118: handoff for launch-wide taint (`rtl-freeze-2026-12-10`)

## Status: tagged `rtl-freeze-2026-12-10`; start the builds

What the tag adds over `rtl-freeze-2026-12-09`:

| Commit | What |
|---|---|
| `395a52f21` | hw/rtl: launch-wide taint behind `VX_CFG_CHECKER_LAUNCH_TAINT` (off by default) |
| `432d2fc10` | sim/simx: taint per core, or per launch with `VX_CHECKER_LAUNCH_TAINT` |
| `1f66f7bd2` | tests/regression: `xcore` |
| `b463db837`..`08a8d614e` | runtime only (flushes, argument slots) and tests: no RTL |

With the option off, the RTL is the same logic as at `rtl-freeze-2026-12-09`
(the stamp ORs a constant zero). With it on, each socket exports its taint
and its kernel's ctx_id; `Vortex.sv` pools the taints of the sockets in the
current launch into one register and returns it, and each socket stamps it
and absorbs it. Design and cost estimate:
`docs/proposals/launch_wide_taint_plan.md`.

## Part A: the licensed machine

Check out `rtl-freeze-2026-12-10` and configure five trees (`SYNTH_HANDOFF.md` §3):

| Tree | `VX_CONFIGS` | Why |
|---|---|---|
| `build_plain_f6` | `-DVX_CFG_NUM_CORES=2 -DVX_CFG_L2_ENABLE -DVX_CFG_L3_ENABLE` | Baseline, so every figure comes from one tag |
| `build_full_f6` | plain + `-DVX_CFG_CHECKER_ENABLE -DVX_CFG_CHECKER_TAINT_ENABLE -DVX_CFG_CHECKER_TENANT_FROM_LAUNCH` | Report-only control bitstream |
| `build_enforce_f6` | full + `-DVX_CFG_CHECKER_ENFORCE=1` | The paper's area figure and the board's main bitstream |
| `build_enforcent_f6` | enforce **without** `-DVX_CFG_CHECKER_TAINT_ENABLE` | Taint's area (enforce − enforcent) |
| `build_enforcelt_f6` | enforce + `-DVX_CFG_CHECKER_LAUNCH_TAINT` | **New.** Launch-wide taint's area and timing (enforcelt − enforce) |

Before each long run, confirm the defines in the generated source list:
`+define+VX_CFG_CHECKER_LAUNCH_TAINT` present only in `enforcelt`.
Expected, to be confirmed: enforcelt − enforce is about 17 FF and 30–50 LUTs,
and WNS is unchanged. The new logic is the pool (`lt_r`, `lt_ctx_r` in
`Vortex`), the per-socket ctx compare, and the stamp OR in each `VX_socket`.

Reports per build and the bring-back are as in `bug_fix_handoff.md` §§A3–A4,
into `reports/<build>_f6/`. For `enforcelt`, also run `vx_paths.tcl` and
report the worst slack from and to `lt_r`, `lt_ctx_r` and each socket's
`taint_r`, and whether any of them is among the 1,000 worst Vortex paths.

Files to update: as `bug_fix_handoff.md` §A5, with a new `enforcelt` row
and an "enforcelt − enforce" line in `area_analysis.md`. Keep the 9 Dec
numbers as the previous row.

## Part B: the board host

On the new **enforce** and **enforcelt** bitstreams, the runs of
`bug_fix_handoff.md` §B1 (`vecadd`, `twotenant`, `confine` ×4, `squat`):
expected unchanged on both, since those kernels run one tenant's work per
core. The board has no command processor and no `xcore` script yet, so the
exhibit itself is shown on rtlsim, xrtsim and SimX
(`eval/results/lt/`), not on the board.
