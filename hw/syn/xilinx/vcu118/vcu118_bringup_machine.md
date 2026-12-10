# VCU118: synthesis results and board bring-up

Synthesis was run on the licensed machine as `SYNTH_HANDOFF.md` describes. This
file records the results, what was different from the handoff, and how to get
`vecadd` output from a real board.

## 1. What was built

| | |
|---|---|
| Revision | `rtl-freeze-2026-12-10` (`cd31f8696`, branch `setup-fix`): launch-wide taint, off by default. With it off, plain, full, enforce and enforcent have the same configuration data as at `rtl-freeze-2026-12-09` (`8dd1b53bd`, the IO-aperture fix and the counter scrub). Earlier: `rtl-freeze-2026-12-08`, the setup-path fix, and before it `rtl-freeze-2026-12-04` plus the XDC fix `1e18342db` (below) |
| Builds | plain, full, enforce, enforcent (enforce without taint, for area only) and enforcelt (enforce with launch-wide taint). The board uses enforce and enforcelt (full and enforce up to 12-09) |
| Tool | **Vivado 2023.1** (not 2019.2: the licensed machine has no 2019.2, and its 2020.2 has no xcvu9p device). Same version and settings for every build |
| Part / board | `xcvu9p-flga2104-2L-e`, board files `xilinx.com:vcu118:part0:2.3` |
| Clock | 100 MHz (`CLK_FREQ_MHZ` default), `OPT_LEVEL=3`, `MAX_JOBS=4` |
| Kernel image | `vecadd` from the `vcu118-kit` branch, preloaded into the CODE block RAM in every build |
| Run time | about 1h20m to 1h40m per build, two at a time |

## 2. Results

| | full | enforce | plain |
|---|---|---|---|
| WNS / TNS / WHS | +0.382 / 0 / +0.009 ns | +0.570 / 0 / +0.010 ns | +0.404 / 0 / +0.009 ns |
| Fmax ≈ 1000/(10−WNS) | 104.0 MHz | 106.0 MHz | 104.2 MHz |
| Routing | 285,302 nets, 0 errors | 286,271 nets, 0 errors | 269,690 nets, 0 errors |
| DRC | 0 critical or error | 0 critical or error | 0 critical or error |

The enforcent build: WNS +0.364 ns, 284,551 nets, 0 errors. The enforcelt
build: WNS +0.424 / 0 / +0.009 ns (≈ 104.4 MHz), 286,218 nets, 0 errors,
0 critical DRC; its critical path is the LOW block-RAM window's read data
(`low_mem` → `low_ctrl`, 2 LUT levels), also harness. Its Vortex IP has
115,409 LUTs and 141,937 FFs: +153 LUTs and −50 FFs against enforce after
place and route, +43 LUTs and +17 FFs after synthesis
(`area_analysis.md` §10). These figures are the same for the 12-09 and
12-10 builds of the first four configurations. 8 Dec builds:
full +0.546, enforce +0.444, plain +0.629, enforcent +0.605 ns.

`vortex` subtree, post-route. This is the board's Vortex IP: Vortex, its AXI
adapter and the harness control block. For Vortex alone, without the
control block, use `area_analysis.md` section 3 (+6.6% LUTs for full).

| | LUTs | LUTRAM | FFs | RAMB36 | RAMB18 | DSP |
|---|---|---|---|---|---|---|
| plain | 104,694 | 13,544 | 135,476 | 824 | 106 | 32 |
| full | 111,802 | 13,958 | 141,485 | 856 | 138 | 32 |
| Δ full − plain | +7,108 (+6.8%) | +414 (+3.1%) | +6,009 (+4.4%) | +32 (+3.9%) | +32 (+30%) | 0 |
| 8 Dec: Δ full − plain | +6,992 (+6.7%) | +414 (+3.1%) | +6,057 (+4.5%) | +32 | +32 | 0 |

Whole chip: full 133,836 LUTs and 1,754 RAMB36 (81%); plain 126,733 LUTs and
1,722 RAMB36. Most of the whole-chip block RAM is the board's memory windows.
The split per component (L2, L3, sockets, checkers), enforce and the cost
of each fix are in `area_analysis.md`.

Reports, per tree, in `build_{plain,full,enforce,enforcent,enforcelt}_f6/hw/syn/xilinx/vcu118/`
of the `setup-fix` worktree on the licensed machine, and checked in on
branch `vcu118-kit` under `results/synth/<build>_f6/` (the 12-09 builds
under `<build>_f5/`, the 8 Dec builds under `<build>_f4/`): `utilization_synth.rpt`, `utilization_impl.rpt`,
`timing.rpt`, `route.rpt`, `drc.rpt`, `build.out`. The board bitstreams
are the enforce and enforcelt builds' `vcu118_vortex.bit` + `vcu118_vortex.ltx`
(MD5 in `board_run.md`).

### Timing: full vs plain

**The whole-design critical path is in the board harness in every build.**
A `code_ctrl` address register drives the address pins of the 2 MB CODE
block RAM, with 0 logic levels and about 99% wire delay:

| | worst path | data delay (wire) | WNS |
|---|---|---|---|
| full | `code_ctrl …bram_addr_int_reg[12]` → `code_mem ramloop[286]` ADDR | 9.39 ns (9.31) | +0.382 |
| enforce | `code_ctrl …bram_addr_int_reg[12]_replica_1` → `code_mem ramloop[235]` ADDR | 9.23 ns (9.15) | +0.570 |
| plain | `code_ctrl …bram_addr_int_reg[7]_replica` → `code_mem ramloop[34]` ADDR | 9.41 ns (9.33) | +0.404 |

The harness RTL is the same in every build, so the 103.8–106.0 MHz spread
(enforcent to enforce) is placement on that path. Enforce had the least
slack on 8 Dec and has the most now. These runs were constrained at 100
MHz, and Vivado does not improve a path once it meets that target, so
slack beyond it is not a measure of Fmax.

**Inside Vortex**, from the 1,000 worst paths that start and end in `vortex`:

| | worst slack | ≈ Fmax | paths through checker/taint logic | worst slack through checker/label logic |
|---|---|---|---|---|
| full | +1.599 ns | 119.0 MHz | 248 of 1000 | +2.243 ns |
| enforce | +1.207 ns | 113.7 MHz | 5 of 1000 | +2.186 ns |
| enforcent | +1.393 ns | 116.2 MHz | 180 of 1000 | +2.053 ns |
| plain | +1.358 ns | 115.7 MHz | 2 of 1000 ¹ | — |

¹ Constant label registers that the plain build keeps.

"Through checker/taint logic" means a cell or net on the path whose name
matches the checker and taint signals: taint, tenant, chk, checker, scrub,
epoch, label, poison, sec_. Most of full's 248 are the checker's existing
stall while a claim is pending (pending FIFO → check stage); enforcent's
180 all start at one L2 fill-buffer label register. They fall among the
1,000 because those builds' Vortex paths have more slack, not because they
got worse (full's stall path: +2.243 ns now, +2.323 ns on 8 Dec). The
registers of the 8 Dec fix have at least +4.36 ns, and no path through the
scrub logic is among any build's 1,000.

The worst Vortex path is a stream-buffer or queue path in the L2 or L3 in
every build, 1–5 LUT levels and over 90% wire. The 8 Dec outliers in
enforce and enforcent (+0.84 and +0.86 ns) are gone in the same
configurations, so they were placement, not the checker.

**What the data supports:** the checker adds no logic to any timing-critical
path. In every build the overall critical path is in the board harness, and
the spread in estimated Fmax is placement on a path whose RTL is the same in
all of them.

**What it does not support:** "the checker has no Fmax impact", or using
these MHz figures as an Fmax comparison. For Fmax, use the U250 study
(`eval/syn`). Backing the placement argument on this board would take
several implementation runs per configuration with different placer
directives. Details in `perf_analysis_prelim.md`.

## 3. Problems found, and what was done

1. **XDC clock port names (flow bug, fixed in `1e18342db`).** `vcu118.xdc`
   constrained `clk_250_p/n`, but the block design exports the `clk_250`
   interface as `clk_250_clk_p/n`. The 250 MHz input had no pin or IOSTANDARD,
   and `write_bitstream` failed DRC (NSTD-1, UCIO-1) after routing. The pins
   (E12/D12, DIFF_SSTL12) were checked against the 2.3 board file.
2. **`LD_PRELOAD` breaks block designs (machine setup).** On the licensed
   machine, `/scratch1/ci_tools.sh` (sourced from `~/.bashrc`) exports
   `LD_PRELOAD=/usr/lib/x86_64-linux-gnu/libtcl8.6.so`. Vivado then runs on the
   system Tcl and `create_bd_*` fails with `can't find package math::bignum`.
   Run `unset LD_PRELOAD` before sourcing `settings64.sh`. Check any other
   machine for the same thing.
3. **Plain build: Vivado segfault after implementation (tool crash).** The
   implementation run finished (routed, bitstream written), then the parent
   Vivado crashed in `open_run impl_1` with an empty crash log. The reports
   were made from `impl_1/design_1_wrapper_routed.dcp` with the same report
   commands as `project.tcl` (`post_impl.tcl` in the plain tree). WNS/TNS/WHS
   match the run's own `design_1_wrapper_timing_summary_routed.rpt`. Flow not
   changed. The full build did not crash.
4. **Remaining critical warnings, harmless:**
   - `BD 41-237 MASTER_TYPE` on the three block RAMs: they are `Stand_Alone`
     next to `axi_bram_ctrl`.
   - `Constraints 18-1055/1056`: the XDC `create_clock` on `clk_250_clk_p`
     overrides the one from the block design. Both are 4.000 ns.

## 4. Board bring-up: getting vecadd output

### Do you need JTAG? Yes.

In this design, JTAG is the only way in and out:

- **Programming.** The bitstream is loaded over the board's USB-JTAG. A
  flash boot image would avoid this, but writing the flash also goes over
  JTAG, and the flow has no flash step.
- **Starting the run.** `vx_vcu118_ctrl` comes out of reset with
  `CTRL.vx_reset = 1`, so Vortex is held in reset even though `vecadd` is
  preloaded. Releasing reset, writing the launch DCRs and pulsing `start`
  all go through the JTAG-to-AXI master.
- **Seeing output.** There is no UART or PCIe (see below). `vx_printf` writes to a ring
  buffer (COUT) in the LOW block RAM, and the exit code goes to `0x8348`. The
  host reads both over JTAG-to-AXI. Without JTAG, the only sign of life is
  GPIO_LED_0 (busy), and it never lights because reset is never released.

### Where prints appear (no UART, no baud rate)

Kernel prints do **not** come out on a serial port, so gtkterm or PuTTY will
show nothing. The VCU118's USB-UART (the CP2105 port) is not connected in this
design: the only top-level ports are `clk_250_clk_p/n`, `cpu_reset` and
`led_busy`.

`vx_printf` writes into the COUT ring in the LOW block RAM. During `waitidle`,
`vx_host.tcl` polls that ring over JTAG-to-AXI and prints each completed line
to the Vivado console, prefixed with the slot that wrote it (`#<slot>: ...`).
The same lines go to `board_vecadd.log`. Printing is slow (each poll is a JTAG
transaction), but `vecadd` prints only a few lines.

A real UART would need a board-harness change: for example an AXI UART Lite
on the SmartConnect, pinned to the USB-UART, with something to move the COUT
ring to it. Nothing under `hw/rtl` would change. That is not in this flow.

The cable is the VCU118's own USB-JTAG (micro-USB, Digilent FTDI on the
board). No external pod is needed. JTAG access needs no Vivado licence;
Vivado Lab Edition is enough.

### Steps

On the machine the board is plugged into, with the board powered and USB-JTAG
connected:

1. Copy the board bundle `vcu118_board_bundle.tar.gz` from the licensed
   machine (`/scratch1/shyer/`) and unpack it. It holds `vcu118_vortex.bit`,
   `vcu118_vortex.ltx` (both from the full build), `vecadd.bin`, `vecadd.vxh`,
   `vx_host.tcl`, `run_vecadd.sh`, this file and `MD5SUMS`. Check the files
   with `md5sum -c MD5SUMS`. `vx_host.tcl` needs nothing else from the repo.

   **No licence is needed.** Programming the device and JTAG-to-AXI
   (`hw_axi`) are Hardware Manager functions, and they do not check out a
   licence. Full Vivado with no licence, or the free Vivado Lab Edition, both
   work. Use 2023.1 or newer to match the build.
2. Check that the board can be seen: start `hw_server`, then in Vivado
   (or Vivado Lab) Hardware Manager, *Open Target → Auto Connect*. You should
   see an `xcvu9p` device. On Linux, the Digilent/Xilinx cable drivers must be
   installed (`<vivado>/data/xicom/cable_drivers/lin64/install_script`).
3. Run `./run_vecadd.sh` from the bundle folder, which does the same as:
   ```
   unset LD_PRELOAD    # see section 3.2
   vivado -mode batch -nojournal -log board_vecadd.log \
     -source <path>/host/vx_host.tcl -tclargs vecadd.vxh vcu118_vortex.bit vcu118_vortex.ltx
   ```
   This is what `make board-run KERNEL=vecadd` runs from a configured tree.
   With Vivado Lab, use `vivado_lab` for `vivado`.
4. What `vx_host.tcl` does:
   - it programs the device and finds the JTAG-to-AXI master;
   - `vx_selftest`: reads the control ID (`0x56583138`, "VX18"), sets the
     burst word order, and writes then reads every memory window;
   - it replays `vecadd.vxh`: holds reset, loads `vecadd.bin` at
     `0x80000000`, clears COUT, releases reset, writes the launch DCRs,
     `start`, waits for `busy` to fall while printing COUT, flushes the
     caches, and checks the exit code.
   - for the checker scripts (`board_run.md` §§9–11) it also issues the
     claims with the `commit ISSUER [ignore]` op: it snapshots the
     issuer's 2-bit count in `SETUP_SEQ` (control register `0x30`, 2 bits
     per tenant), writes the COMMIT, waits for the count to move, and reads
     the issuer's bit in `SETUP_REFUSED` (`0x34`, 1 bit per tenant). A
     refused claim holds that tenant: its later `dcrw` and `start [TENANT]`
     lines are skipped. `ignore` only logs the refusal. Both registers read
     zero on a bitstream without the checker, and do not exist in the
     bitstreams of `rtl-freeze-2026-12-04` (use `--old` scripts there).
5. Success: lines like `>> Starting host part of the code in hostless mode`,
   the `src0`/`src1` buffer dumps and `[+] I am thread ...` in the output,
   `exitcode 0`, and Vivado exiting with status 0. Keep `board_vecadd.log`.

### If it fails

The first board session passed (see `board_run.md`). If a new board or setup fails:

| Symptom | Look at |
|---|---|
| No `xcvu9p` in the hardware manager | cable drivers, USB cable, board power, `hw_server` running |
| `no JTAG-to-AXI master found` | wrong bitstream, or the `.ltx` was not passed |
| ID read wrong | the clock is not running: `clk_wiz` locked? CPU_RESET (L19) held? |
| Window check fails | burst word order: `vx_selftest` should settle it; check its output |
| Hangs in `waitidle` | GPIO_LED_0 stays on: Vortex is running but not finishing. Dump LOW memory around COUT and `0x8348` |
| Exit code not 0 | read COUT (`dump`) and compare with the Verilator testbench (`make tbrun KERNEL=vecadd`) |

`vx_host.tcl` connects to `hw_server` on `localhost:3121`. If the board is on
another machine, either run Vivado there, or tunnel the port
(`ssh -L 3121:localhost:3121 <board-host>` with `hw_server` running on the
board host) and run the script where the files are.
