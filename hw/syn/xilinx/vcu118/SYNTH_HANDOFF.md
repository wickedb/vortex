# VCU118 synthesis: handoff for a fresh machine

This is for an agent or person on a machine that has Vivado with an `xcvu9p`
licence and nothing else but a clone of this repo. Read `README.md` in this
directory for what the flow is. This file says how to run it from scratch and
what to bring back.

## Goal

Get post-route area and timing for two builds on the VCU118's device
(`xcvu9p-flga2104-2L-e`), using the same block design and settings for both:

| Build | `VX_CONFIGS` |
|---|---|
| **full** (the default) | `-DVX_CFG_NUM_CORES=2 -DVX_CFG_L2_ENABLE -DVX_CFG_L3_ENABLE -DVX_CFG_CHECKER_ENABLE -DVX_CFG_CHECKER_TAINT_ENABLE -DVX_CFG_CHECKER_TENANT_FROM_LAUNCH` |
| **plain** | `-DVX_CFG_NUM_CORES=2 -DVX_CFG_L2_ENABLE -DVX_CFG_L3_ENABLE` |

The paper reports plain vs full. Each build also gives a bitstream, and the
full one is what the board run uses (step 7).

Revision: tag `rtl-freeze-2026-12-04` on branch `sec-mem-checker`. Its RTL
equals `eval-v1` (`16f2c7ad2`) plus one setup-path fix (F1, a self-aliasing
claim is refused). It was re-validated cycle-identical to `eval-v1` on
4 Dec 2026.

## Rules

- Don't change anything under `hw/rtl`. If the flow needs a fix, keep it to
  this directory. Make it a separate commit and give the reason.
- Commits use author and committer `wickedb <wickedb@users.noreply.github.com>`,
  with no Co-Authored-By trailers. **Don't push.** The owner reviews first.
- Use the same `CLK_FREQ_MHZ`, directives and Vivado version for plain and
  full. If something has to change for one, change it for both.

## 1. Clone

```
git clone -b sec-mem-checker <repo-url> vortex     # or: git checkout rtl-freeze-2026-12-04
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
  Raise those version strings in `project.tcl` (one commit, both builds),
  or pass `VCU_BOARD_PART` for a newer board-file revision.
- **Verilator.** `gen_sources.sh` uses it to preprocess the RTL into
  `project_1/src`. Use the system one (`export VERILATOR_PATH=<prefix with bin/verilator>`)
  or `./ci/toolchain_install.sh --verilator` from a configured build tree
  (step 3). That installs into `$TOOLDIR/verilator`.
- **python3** (3.7 or later).

## 3. Configure two build trees

```
for b in build_full build_plain; do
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
  `<tree>/hw/syn/xilinx/vcu118/` in both trees. The Makefile uses existing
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

The plain tree is the same, with its configuration:

```
nohup make build VX_CONFIGS="-DVX_CFG_NUM_CORES=2 -DVX_CFG_L2_ENABLE -DVX_CFG_L3_ENABLE" > build.out 2>&1 &
```

The two builds can run at once if the machine has the memory (budget about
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
| `vcu118_vortex.bit`, `.ltx` | full build only, for the board |

The owner turns the reports into the paper's table: whole design and per
component (L2, L3, sockets, checkers), as was done for the U250 in `eval/syn`.
Note that the whole-chip numbers include the board harness (block RAM
windows, JTAG-to-AXI, SmartConnect), which is the same in both builds. Compare
the `vortex` instance's subtree, not just the top line.

## 7. Board run (optional, after the bitstream)

With the VCU118 on USB-JTAG, in the full tree:

```
make board-run KERNEL=vecadd
```

This programs the bitstream and runs `vecadd.vxh` through Vivado's hardware
manager. It starts with `vx_selftest`, which settles the JTAG-to-AXI burst
word order and checks every memory window. **It has never run on real
hardware**, so treat the first session as bring-up: keep `board_vecadd.log`.
The exit code at `0x8348` must be 0. The checker's counters aren't wired out
in the frozen RTL, so enforcement outcomes are read from memory (`expect32`,
`dump` in the host script).

## Known limits of this flow

- 100 MHz, chosen for the board rather than pushed for Fmax. The Fmax study
  is the U250 one (`eval/syn`, 12 recipes).
- No FPU IP: `VX_CFG_EXT_F_DISABLE`. The replayed regressions are integer
  kernels.
- Device memory is on-chip block RAM (1 MB + 2 MB + 512 KB windows), not DDR4.
