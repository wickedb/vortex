# VCU118 board run: vecadd on Vortex with the memory checker

First run of the VCU118 flow on real hardware, on 7 Dec 2026. Vortex
with the memory checker (full configuration) ran the `vecadd` bare-metal
kernel on a Xilinx VCU118. The kernel was loaded and launched, and its output
read back, over JTAG-to-AXI. The run passed: the result was correct and the
exit code was 0.

Synthesis results, the full-vs-plain area and timing comparison, and the
bring-up procedure are in `vcu118_bringup_machine.md`. This file records the
board run.

## 1. Summary

| | |
|---|---|
| Result | **PASSED**: `dst[i] = src0[i] + src1[i]` for all 16 elements, exit code 0 |
| Design | Vortex, 2 cores, L2 + L3, memory checker with taint and tenant-from-launch (full configuration) |
| Clock | 100 MHz (from the board's 250 MHz oscillator through `clk_wiz`) |
| Kernel run time | 12,486,638 cycles (`RUN_CYCLES`, from launch to idle) |
| Host link | USB-JTAG (Digilent), JTAG-to-AXI master, Vivado Lab 2024.2 Hardware Manager |
| Wall time | 30 s from Vivado Lab start to exit, including 27 s to program the FPGA |

## 2. Setup

### Hardware

| | |
|---|---|
| Board | Xilinx VCU118 evaluation kit |
| Device | XCVU9P (`xcvu9p-flga2104-2L-e`), JTAG device index 0, the only device on the chain |
| JTAG | the board's USB-JTAG: Digilent, FTDI FT232H (USB `0403:6014`), serial `210308B3AEDB` |
| Host connection | USB to the host only. No PCIe, no DDR4, no UART used |
| Clock / reset | 250 MHz `default_250mhz_clk1` (E12/D12) → `clk_wiz` → 100 MHz; CPU_RESET (L19) to `proc_sys_reset` |

### Host and tools

| | |
|---|---|
| Host OS | Rocky Linux 9.7, kernel 5.14.0-611.16.1.el9_7 |
| Programming / run | Vivado Lab Edition 2024.2 (SW Build 5239630), `hw_server` 2024.2, `cs_server` 2024.2.0. No licence used |
| Build tool | Vivado 2023.1 (SW Build 3865809, IP Build 3864474), on a separate licensed machine |
| Host script | `host/vx_host.tcl`, through `run_vecadd.sh` (see `vcu118_bringup_machine.md`) |

The bitstream was built with 2023.1 and programmed with 2024.2 Lab, which
worked without problems.

## 3. Design under test

### Revision

| | |
|---|---|
| RTL | tag `rtl-freeze-2026-12-04` (`8a22afd37`), branch `sec-mem-checker`. Nothing under `hw/rtl` changed |
| Board flow | the same, plus `1e18342db` (XDC clock port names). Only the board constraints changed |
| Kernel image | `vecadd` from branch `vcu118-kit` (`2b0eb1945`, `tmp/vcu118_kit/`) |

### Configuration

Build flags (the `VX_CONFIGS` default, "full"):

```
-DVX_CFG_NUM_CORES=2 -DVX_CFG_L2_ENABLE -DVX_CFG_L3_ENABLE
-DVX_CFG_CHECKER_ENABLE -DVX_CFG_CHECKER_TAINT_ENABLE -DVX_CFG_CHECKER_TENANT_FROM_LAUNCH
```

The board flow also adds `-DSYNTHESIS -DVIVADO -DVX_CFG_EXT_F_DISABLE`. There
is no FPU IP in this flow, and the kernel is integer only.

Resolved parameters (`ci/gen_config.py` over `VX_config.toml` with these
flags):

| Parameter | Value |
|---|---|
| ISA | RV32IMA (F disabled), `XLEN=32` |
| Clusters × cores | 1 × 2 (`SOCKET_SIZE=1`) |
| Warps × threads per core | 4 × 4 |
| Issue width | 1 |
| I-cache / D-cache per core | 16 KB, 4-way |
| L2 | 1 MB, 8-way, 1 bank, 128 B lines |
| L3 | 2 MB, 8-way, 1 bank, 128 B lines |
| Memory block | 64 B; platform memory 2 banks × 64 B |
| Checker | enabled; taint enabled; tenants from launch; 8 tenants; `CHECKER_BUF_LOG2=20`; `CHECKER_DEFAULT_PERMS=7` |

### Board harness and memory map

Device memory is on-chip block RAM, at the addresses of Vortex's default
memory map:

| Window | Base | Size | Holds |
|---|---|---|---|
| LOW | `0x00000000` | 1 MB | IO page (print buffer at 64, exit code at `0x8348`), user buffers |
| CODE | `0x80000000` | 2 MB | kernel image (preloaded from `kernel.bin.coe`, reloaded over JTAG) |
| STACK | `0xFFF80000` | 512 KB | per-thread stacks |
| control | `0x44A00000` | 64 KB | `vx_vcu118_ctrl` registers, host only |

The host reaches all of these through JTAG-to-AXI and a SmartConnect. Vortex
reaches the three memory windows through its AXI master.

### Implementation results (full build)

Post-route on `xcvu9p-flga2104-2L-e`, Vivado 2023.1, 100 MHz target:

| | |
|---|---|
| Timing | WNS +0.569 ns, TNS 0, WHS +0.009 ns; all constraints met |
| `vortex` subtree | 111,608 LUTs, 13,956 LUTRAM, 141,215 FFs, 856 RAMB36, 138 RAMB18, 32 DSP |
| Whole chip | 133,649 LUTs (11.3%), 177,765 FFs, 1,754 RAMB36 (81.2%), 139 RAMB18, 32 DSP |
| Routing / DRC | 285,017 nets fully routed, 0 errors; no critical or error DRCs |

The plain build, the full-vs-plain comparison and the timing analysis are in
`vcu118_bringup_machine.md`.

### Artifacts

| File | MD5 | SHA-256 |
|---|---|---|
| `vcu118_vortex.bit` | `212f40a5c8e9fef95b0c073a3bef03ba` | `1620f0b64dafce52b32c513c6b024e6bab73018bbbecb47072eda948cf61806c` |
| `vcu118_vortex.ltx` | `f92b6645262a80a21b10c66a29c06008` | |
| `vecadd.bin` | `3906214c84c24f78c62751f0fdcc2c26` | `eb27c040a7a4247f0ef7d56ea899af8fab9e0ab1e7dfce4c13470f6723afc665` |
| `vecadd.vxh` | `263042392b05ca736956089b96f3f871` | |
| `vx_host.tcl` | `181ce2df4b54dda3bb138cbe03824643` | |
| `run_vecadd.sh` | `271462553aa12f160225ba14955e3be3` | bundle helper, not in the repo; it runs the command in section 4 |

## 4. Procedure

On the board host, from the bundle folder:

```
source /tools/Xilinx/Vivado_Lab/2024.2/settings64.sh
./run_vecadd.sh
```

`run_vecadd.sh` unsets `LD_PRELOAD` and runs
`vivado_lab -mode batch -source vx_host.tcl -tclargs vecadd.vxh vcu118_vortex.bit vcu118_vortex.ltx`.
The steps are:

1. **Connect and program.** Start `hw_server`, open the Digilent target,
   program the XCVU9P (27 s), and find the JTAG-to-AXI core.
2. **Self-test (`vx_selftest`).**
   - Read the control block's ID register.
   - Find the JTAG-to-AXI burst word order with a two-word burst to scratch
     memory.
   - Write and read back a word at the top of each memory window.
3. **Run `vecadd.vxh`.** This follows the `sim/rtlsim/main.cpp` sequence:
   - hold Vortex in reset, load `vecadd.bin` (29,928 bytes) at `0x80000000`,
     clear the print buffer, release reset;
   - write the 17 launch DCRs (startup address, two arguments, grid, block
     and cluster sizes, local memory size, block size, warp steps);
   - pulse `start`;
   - poll `busy` until idle, reading the print buffer as it goes;
   - issue the cache-flush DCRs for 2 cores;
   - check the exit code at `0x8348`.

## 5. Results

Self-test:

```
vx_host: ID ok (56583138)
vx_host: burst word order: first word rightmost
vx_host: memory windows ok; 36552076 cycles since reset
vx_host: load 29928 bytes at 0x80000000
```

Kernel output, as printed (`#N` is the print slot, one per hardware thread):

```
#0: >> Starting host part of the code in hostless mode (coreid=0, warpid=0. threadid=0)
#0: >> Malloc Pool address: 80007504
#0: >> Malloc Pool size: 1048576
#0: >> Allocating buffers
#0: >> Initializing buffers
#0: >> src0 buffer [0x80007504]: 00 02 04 06 08 10 12 14 16 18 20 22 24 26 28 30
#0: >> src1 buffer [0x80007544]: 00 03 06 09 12 15 18 21 24 27 30 33 36 39 42 45
#0: >> kernel_arg.src0: 80007504
#0: >> kernel_arg.src1: 80007544
#0: >> kernel_arg.dst: 80007584
#0: >> kernel_arg.num_elements: 16
#0: >> Launching kernel (spawning lots of threads)
#0: [+] I am thread 0, I am adding 0 and 0
#4: [+] I am thread 4, I am adding 8 and 12
#8: [+] I am thread 8, I am adding 16 and 24
#12: [+] I am thread 12, I am adding 24 and 36
#1: [+] I am thread 1, I am adding 2 and 3
#2: [+] I am thread 2, I am adding 4 and 6
#5: [+] I am thread 5, I am adding 10 and 15
#6: [+] I am thread 6, I am adding 12 and 18
#9: [+] I am thread 9, I am adding 18 and 27
#10: [+] I am thread 10, I am adding 20 and 30
#13: [+] I am thread 13, I am adding 26 and 39
#14: [+] I am thread 14, I am adding 28 and 42
#0: >> Kernel finished executing
#0: >> we're back to single threaded execution (coreid=0, warpid=0. threadid=0)
#0: dst: 0 5 10 15 20 25 30 35 40 45 50 55 60 65 70 75
#3: [+] I am thread 3, I am adding 6 and 9
#7: [+] I am thread 7, I am adding 14 and 21
#11: [+] I am thread 11, I am adding 22 and 33
#15: [+] I am thread 15, I am adding 30 and 45
#0: *** Vortex successfully ran in hostless mode! ***
vx_host: run done, RUN_CYCLES=12486638 start_ack=1
vx_host: exit code 0
vx_host: DCR writes 17, PASSED
```

Checks:

| Check | Result |
|---|---|
| Control block ID | `0x56583138` ("VX18"), as expected |
| Memory windows (LOW, CODE, STACK) | write/read-back OK |
| Kernel result | `dst = 0 5 10 … 75`, i.e. `2i + 3i = 5i` for i = 0..15: correct |
| All 16 threads ran | 16 `[+] I am thread` lines, threads 0–15, each with the right operands |
| Exit code | 0 |
| DCR writes counted by the control block | 17, equal to the 17 `dcrw` lines in `vecadd.vxh` |
| Print bytes dropped | none (no `lost` reports) |
| `start_ack` | 1: the launch was accepted |

## 6. Observations

- **Burst word order.** On this board, JTAG-to-AXI puts the first word of a
  burst rightmost. The script's default assumed leftmost. `vx_selftest`
  detected this and corrected it before loading the kernel. On another
  board or Vivado version, the self-test must run first.
- **Order of printed lines.** Threads 3, 7, 11 and 15 appear after "Kernel
  finished executing". Each hardware thread has its own print slot, and the
  host drains the slots in turn, so lines from different slots come out in
  drain order, not execution order. The values are all correct, and
  `dst` was printed by thread 0 after the kernel had finished.
- **Cycle count.** `RUN_CYCLES` counts from the `start` pulse to `busy`
  falling, measured on the board at 100 MHz. It includes all `vx_printf`
  calls, which store the text byte by byte into block RAM. Prints never wait
  for the host: when a slot's buffer is full, bytes are dropped and counted
  (none were dropped here). So the JTAG host's speed does not affect the
  count, but the count is dominated by printing and is **not a performance
  measurement**.

## 7. Limitations

- **Functional demonstration only.** This run shows that the full design
  (checker, taint and tenant-from-launch included) boots, runs a multi-warp,
  multi-thread kernel, and returns correct results on the device.
- **Checker enforcement was not exercised.** `vecadd` runs as a single
  tenant with the default permissions and makes no accesses the checker
  should deny. No deny, fault or taint event was triggered or observed. The
  checker's counters are not connected in the frozen RTL. A board test of
  enforcement needs a kernel and host script that set up tenants and make
  accesses that should be denied, with the outcome read from memory
  (`expect32`, `dump`).
- **Memory system.** Device memory is on-chip block RAM, not the board's
  DDR4, so memory latency and bandwidth are not representative.
- **Clock.** The design runs at 100 MHz, chosen for the board. Fmax was not
  explored on this board; see the U250 study (`eval/syn`).
- **One run.** One program-and-run session. The run was not repeated.

## 8. Reproduction

1. Build: `SYNTH_HANDOFF.md`, at `rtl-freeze-2026-12-04` plus `1e18342db`,
   Vivado 2023.1, `make build` in a `build_full` tree with the kit's
   `vecadd.bin`, `vecadd.vxh` and `kernel.bin.coe`. Unset `LD_PRELOAD` if
   the shell preloads a system Tcl.
2. Copy `vcu118_vortex.bit`, `vcu118_vortex.ltx`, `vecadd.bin`, `vecadd.vxh`
   and `host/vx_host.tcl` into one folder on the board host. Check them
   against the checksums above.
3. On the board host: `source <Vivado Lab>/settings64.sh`, `unset LD_PRELOAD`,
   then run the `vivado_lab` command in section 4 from that folder.
   Compare with section 5. Keep `board_vecadd.log`.
