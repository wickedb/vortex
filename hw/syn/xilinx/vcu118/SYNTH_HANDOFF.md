# VCU118 synthesis: handoff for a fresh machine

This is for an agent or person on a machine that has Vivado with an `xcvu9p`
licence and nothing else but a clone of this repo. Read `README.md` in this
directory for what the flow is. This file says how to run it from scratch and
what to bring back.

## Goal

Get post-route area and timing for five builds on the VCU118's device
(`xcvu9p-flga2104-2L-e`), using the same block design and settings for all:

| Build | `VX_CONFIGS` |
|---|---|
| **plain** | `-DVX_CFG_NUM_CORES=2 -DVX_CFG_L2_ENABLE -DVX_CFG_L3_ENABLE` |
| **full** (the default) | plain + `-DVX_CFG_CHECKER_ENABLE -DVX_CFG_CHECKER_TAINT_ENABLE -DVX_CFG_CHECKER_TENANT_FROM_LAUNCH` |
| **enforce** | full + `-DVX_CFG_CHECKER_ENFORCE=1` |
| **enforcent** | enforce without `-DVX_CFG_CHECKER_TAINT_ENABLE`: isolates taint's area |
| **enforcelt** | enforce + `-DVX_CFG_CHECKER_LAUNCH_TAINT`: isolates launch-wide taint's area and timing |

The paper reports enforce − plain for the checker's area, and enforce −
enforcent for taint's, and enforcelt − enforce for launch-wide taint's.
Each build also gives a bitstream. The board uses enforce and enforcelt
(step 7, `board_run.md` §13); up to `rtl-freeze-2026-12-09` it used full
(the report-only control) and enforce.

Revision: tag `rtl-freeze-2026-12-10` (`cd31f8696`) on branch `setup-fix`.
It adds launch-wide taint behind `VX_CFG_CHECKER_LAUNCH_TAINT`, off by
default (`launch_taint_handoff.md`); with it off, the first four builds
have the same configuration data as at the previous tag. The 10 Dec
builds of this tag are in trees `build_<build>_f6`.

`rtl-freeze-2026-12-09` (`8dd1b53bd`) is `rtl-freeze-2026-12-08` plus two changes of 9 Dec: the checker
refuses a tainted core's writes to the IO aperture (console, exit status),
and the scrub at a kernel change clears MCYCLE and MINSTRET. Its builds
are in trees `build_<build>_f5`.

`rtl-freeze-2026-12-08` (`4ece03874`, the 8 Dec builds) is
`rtl-freeze-2026-12-04` plus the setup-path fix of 8 Dec: a
claim's outcome goes back to its issuer, the command processor waits for
it, and a refused claim stops its queue (`bug_fix_handoff.md`). The fix
leaves every rtlsim benchmark cycle count unchanged. Before the fix, the
builds were made at `rtl-freeze-2026-12-04` on `sec-mem-checker`: plain and
full on 4 Dec, enforce on 7 Dec. That RTL equals `eval-v1` (`16f2c7ad2`)
plus F1 (a self-aliasing claim is refused).

## Rules

- Don't change anything under `hw/rtl`. If the flow needs a fix, keep it to
  this directory. Make it a separate commit and give the reason.
- Commits use author and committer `wickedb <wickedb@users.noreply.github.com>`,
  with no Co-Authored-By trailers. **Don't push.** The owner reviews first.
- Use the same `CLK_FREQ_MHZ`, directives and Vivado version for every
  build. If something has to change for one, change it for all of them.

## 1. Clone

```
git clone -b setup-fix <repo-url> vortex           # then: git checkout rtl-freeze-2026-12-10
cd vortex
```

No submodules are needed: the board build doesn't use `third_party/`.

## 2. Tools

- **Vivado.** The flow was written against 2019.2. The licence must cover
  `xcvu9p`. Check it before anything long:
  `echo 'create_project -in_memory -part xcvu9p-flga2104-2L-e; synth_design -top x -rtl -part xcvu9p-flga2104-2L-e' > /tmp/lic.tcl; vivado -mode batch -source /tmp/lic.tcl`
  should fail only on the missing top `x`, not on the part or the licence.
  The board files must include `xilinx.com:vcu118:part0:2.3`.
  `project.tcl` pins IP versions (`clk_wiz:6.0`, `proc_sys_reset:5.0`,
  `jtag_axi:1.2`, `smartconnect:1.0`, `axi_bram_ctrl:4.1`, `blk_mem_gen:8.4`).
  On a newer Vivado, `make bd` fails on the first one that no longer exists.
  Raise those version strings in `project.tcl` (one commit, all builds),
  or pass `VCU_BOARD_PART` for a newer board-file revision.
- **Verilator.** `gen_sources.sh` uses it to preprocess the RTL into
  `project_1/src`. Use the system one (`export VERILATOR_PATH=<prefix with bin/verilator>`)
  or `./ci/toolchain_install.sh --verilator` from a configured build tree
  (step 3). That installs into `$TOOLDIR/verilator`.
- **python3** (3.7 or later).

## 3. Configure the build trees

One tree per build (the `rtl-freeze-2026-12-10` trees were named `build_<build>_f6`, the 12-09 ones `build_<build>_f5`, the 8 Dec ones `build_<build>_f4`):

```
for b in build_plain build_full build_enforce build_enforcent build_enforcelt; do
  mkdir -p $b && (cd $b && ../configure --xlen=32 --tooldir=$HOME/tools)
done
export VORTEX_HOME=$PWD
source <vivado-install>/settings64.sh      # sets XILINX_VIVADO
```

## 4. The kernel image (vecadd)

`make build` depends on `kernel.bin.coe`, a block-RAM preload made from
`vecadd.bin`. You can get it either way:

- **Copy (preferred).** The owner has `vecadd.bin`, `kernel.bin.coe` and
  `vecadd.vxh`, built on the development machine
  (`playground_2626/eval/vcu118_kit/`). Put all three in
  `<tree>/hw/syn/xilinx/vcu118/` in every tree. The Makefile uses existing
  files as they are.
- **Build.** Install the RISC-V toolchain:
  `cd build_full && ./ci/toolchain_install.sh --llvm --riscv32 --libcrt32 --libc32`
  (it downloads several GB; `configure` must detect a supported OS). Then
  the Makefile builds `vecadd.bin` itself.

The preload only makes the bitstream self-contained. The board host loads
the kernel over JTAG anyway, so the image doesn't affect area or timing.

## 5. Check, then build

In each tree, from `<tree>/hw/syn/xilinx/vcu118`:

```
make bd                                   # block design + validate, a few minutes; no licence needed
nohup make build > build.out 2>&1 &       # full tree: synth, impl, bitstream at 100 MHz (hours)
```

The other trees are the same, each with its configuration from the table in
"Goal" (`B` is the plain set):

```
B="-DVX_CFG_NUM_CORES=2 -DVX_CFG_L2_ENABLE -DVX_CFG_L3_ENABLE"
nohup make build VX_CONFIGS="$B" > build.out 2>&1 &                                       # plain
nohup make build VX_CONFIGS="$B -DVX_CFG_CHECKER_ENABLE -DVX_CFG_CHECKER_TAINT_ENABLE \
  -DVX_CFG_CHECKER_TENANT_FROM_LAUNCH -DVX_CFG_CHECKER_ENFORCE=1" > build.out 2>&1 &       # enforce
nohup make build VX_CONFIGS="$B -DVX_CFG_CHECKER_ENABLE \
  -DVX_CFG_CHECKER_TENANT_FROM_LAUNCH -DVX_CFG_CHECKER_ENFORCE=1" > build.out 2>&1 &       # enforcent
```

Before a long run, check the defines in `project_1/sources.txt`
(`+define+VX_CFG_CHECKER_ENFORCE=1` where expected, and no
`CHECKER_TAINT_ENABLE` in enforcent). Each build takes about 1h30m with
`MAX_JOBS=4`. Two builds can run at once if the machine has the memory (budget about
32 GB each). Use `MAX_JOBS` (default 8) to limit cores. `build.out` ends with
`vcu118: build done`. On failure, look in
`project_1/project_1.runs/{synth_1,impl_1}/runme.log`.

## 6. What to bring back

From each tree's `hw/syn/xilinx/vcu118/`:

| File | What |
|---|---|
| `utilization_synth.rpt` | post-synthesis, hierarchical |
| `utilization_impl.rpt` | post-route, hierarchical: **the area numbers** |
| `timing.rpt` | WNS at 100 MHz: Fmax ≈ 1000 / (10 − WNS) MHz |
| `route.rpt`, `drc.rpt` | fully routed, no critical DRC |
| `build.out` | Vivado version, run times |
| `vcu118_vortex.bit`, `.ltx` | full and enforce, for the board |

Also run `vx_paths.tcl` (`perf_analysis_prelim.md` §7) on each routed
checkpoint for the timing inside Vortex. Record the MD5 and SHA-256 of
every bitstream and routed checkpoint. Neither goes in git.

The owner turns the reports into the paper's table: whole design and per
component (L2, L3, sockets, checkers), as was done for the U250 in `eval/syn`.
Note that the whole-chip numbers include the board harness (block RAM
windows, JTAG-to-AXI, SmartConnect), which is the same in every build. Compare
the `vortex` instance's subtree, not just the top line.

## 7. Board run (optional, after the bitstream)

With the VCU118 on USB-JTAG, in the full tree:

```
make board-run KERNEL=vecadd
```

This programs the bitstream and runs `vecadd.vxh` through Vivado's hardware
manager. It starts with `vx_selftest`, which settles the JTAG-to-AXI burst
word order and checks every memory window. The first board session (7 Dec)
needed it; see `board_run.md`. Keep `board_vecadd.log`.
The exit code at `0x8348` must be 0. The checker's counters aren't wired out
in the frozen RTL, so enforcement outcomes are read from memory (`expect32`,
`dump` in the host script).

## Known limits of this flow

- 100 MHz, chosen for the board rather than pushed for Fmax. The Fmax study
  is the U250 one (`eval/syn`, 12 recipes).
- No FPU IP: `VX_CFG_EXT_F_DISABLE`. The replayed regressions are integer
  kernels.
- Device memory is on-chip block RAM (1 MB + 2 MB + 512 KB windows), not DDR4.
