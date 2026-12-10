# VCU118 board run: vecadd on Vortex with the memory checker

First run of the VCU118 flow on real hardware, on 7 Dec 2026. Vortex
with the memory checker (full configuration) ran the `vecadd` bare-metal
kernel on a Xilinx VCU118. The kernel was loaded and launched, and its output
read back, over JTAG-to-AXI. The run passed: the result was correct and the
exit code was 0. Section 9 records a two-tenant checker enforcement test on
the same board: the checker blocked a cross-tenant read and write, and a
report-only control build let both through.
Section 10 records confinement by taint through a confined grant, on the same
two bitstreams.

**Setup-path fix (8 Dec).** Every run above was repeated on 8 Dec on full
and enforce bitstreams rebuilt at tag `rtl-freeze-2026-12-08`. That tag adds
the setup-path fix: a claim's outcome is reported back to its issuer, and
the host holds a tenant whose claim was refused. Every verdict is
unchanged, and every memory dump is byte-identical to the run before the
fix. Section 11 adds the squat, the attack the fix closes, on the
bitstreams from before and after the fix. The 4 and 7 Dec results below
stay as the record from before the fix.

**IO-aperture fix (10 Dec).** Every board run of 8 Dec was repeated on
10 Dec on full and enforce bitstreams rebuilt at tag
`rtl-freeze-2026-12-09`. That tag adds two RTL changes: the checker
refuses a tainted core's writes to the IO aperture (console, exit status),
and the scrub at a kernel change clears MCYCLE and MINSTRET. All 16 runs
pass with the 8 Dec verdicts, every dump is byte-identical to the 8 Dec
board run and to the tag's Verilator testbench, and `RUN_CYCLES` is
unchanged. None of these scripts exercises either change (section 12).
These are the exhibits to cite.

**Launch-wide taint (10 Dec).** Tag `rtl-freeze-2026-12-10` adds
launch-wide taint as an option. The same 16 runs were repeated on the
enforce bitstream at that tag (option off, the same configuration data as
the 12-09 enforce) and on a new enforcelt bitstream (option on). All pass
with the enforce verdicts, every dump is byte-identical to the 12-09 board
run and to the tag's testbench, and `RUN_CYCLES` is unchanged (section
13). These kernels run one tenant's work per core, so they cannot show the
pooling itself; the `xcore` exhibit is not on the board.

Synthesis results, the full-vs-plain area and timing comparison, and the
bring-up procedure are in `vcu118_bringup_machine.md`. This file records the
board run.

## 1. Summary

| | |
|---|---|
| Result | **PASSED**: `dst[i] = src0[i] + src1[i]` for all 16 elements, exit code 0 |
| Design | Vortex, 2 cores, L2 + L3, memory checker with taint and tenant-from-launch (full configuration), at `rtl-freeze-2026-12-09`; first run at `rtl-freeze-2026-12-04` |
| Clock | 100 MHz (from the board's 250 MHz oscillator through `clk_wiz`) |
| Kernel run time | 12,486,638 cycles (`RUN_CYCLES`, from launch to idle), on the full bitstream in every round |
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
| RTL | tag `rtl-freeze-2026-12-09` (`8dd1b53bd`), branch `setup-fix`: the IO-aperture refusal and the MCYCLE/MINSTRET scrub on top of `rtl-freeze-2026-12-08` |
| 8 Dec | tag `rtl-freeze-2026-12-08` (`4ece03874`), branch `setup-fix`: the setup-path fix on top of `sec-mem-checker` |
| Board flow | unchanged since `rtl-freeze-2026-12-08`. The wrapper connects the claim outcome to two read-only control registers, and `host/vx_host.tcl` gains the `commit` op (section 11) |
| Before the fix | tag `rtl-freeze-2026-12-04` (`8a22afd37`), branch `sec-mem-checker`, plus `1e18342db` (XDC clock port names). The 7 Dec runs and the 4 Dec full bitstream |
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
flags; the cache bank counts are derived in the RTL from the number of
requesters, which `gen_config.py` cannot evaluate and prints as 1):

| Parameter | Value |
|---|---|
| ISA | RV32IMA (F disabled), `XLEN=32` |
| Clusters × cores | 1 × 2 (`SOCKET_SIZE=1`) |
| Warps × threads per core | 4 × 4 |
| Issue width | 1 |
| I-cache / D-cache per core | 16 KB, 4-way |
| L2 | 1 MB, 8-way, 4 banks, 128 B lines |
| L3 | 2 MB, 8-way, 2 banks, 128 B lines |
| Memory block | 64 B; platform memory 2 banks × 64 B |
| Checker | enabled; taint enabled; tenants from launch; 8 tenants; `CHECKER_BUF_LOG2=20`; `CHECKER_DEFAULT_PERMS=7`. Claim outcome per tenant in the control registers `SETUP_SEQ` (`0x30`, 2 bits per tenant) and `SETUP_REFUSED` (`0x34`, 1 bit per tenant) |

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
| Timing | WNS +0.382 ns, TNS 0, WHS +0.009 ns; all constraints met (8 Dec: +0.546 ns; before the setup-path fix: +0.569 ns) |
| `vortex` subtree (Vortex IP, with the harness control block) | 111,802 LUTs, 13,958 LUTRAM, 141,485 FFs, 856 RAMB36, 138 RAMB18, 32 DSP (8 Dec: 111,889 LUTs, 141,497 FFs; before the setup-path fix: 111,608 LUTs, 13,956 LUTRAM, 141,215 FFs) |
| Whole chip | 133,836 LUTs (11.3%), 177,898 FFs, 1,754 RAMB36 (81.2%), 139 RAMB18, 32 DSP (8 Dec: 133,935 LUTs, 177,910 FFs; before the setup-path fix: 133,649 LUTs, 177,765 FFs) |
| Routing / DRC | 285,302 nets fully routed, 0 errors; no critical or error DRCs (8 Dec: 285,455; before the setup-path fix: 285,017) |

The plain build, the full-vs-plain comparison and the timing analysis are in
`vcu118_bringup_machine.md`.

### Artifacts

| File | MD5 | SHA-256 |
|---|---|---|
| `vcu118_vortex.bit` (full, `rtl-freeze-2026-12-09`) | `3fe7a1638762de0df6ef2384978384d9` | `737622f7bc58b7ec8907fff13e331317155f4fce4b75c7e833e09c94a82e685a` |
| `vcu118_vortex.bit` (full, `rtl-freeze-2026-12-08`) | `0dfaa6ed818d6ef9d511d94354f8f71c` | `3cf0524a3293774540289ba6fa5bc1ac14c458aad818195ca5d7758fc2a80f44` |
| `vcu118_vortex.bit` (full, before the fix) | `212f40a5c8e9fef95b0c073a3bef03ba` | `1620f0b64dafce52b32c513c6b024e6bab73018bbbecb47072eda948cf61806c` |
| `vcu118_vortex.ltx` (all builds) | `f92b6645262a80a21b10c66a29c06008` | |
| `vecadd.bin` | `3906214c84c24f78c62751f0fdcc2c26` | `eb27c040a7a4247f0ef7d56ea899af8fab9e0ab1e7dfce4c13470f6723afc665` |
| `vecadd.vxh` | `263042392b05ca736956089b96f3f871` | |
| `vx_host.tcl` | `d5bb16831fdf6bd93eed52df817db983` (`rtl-freeze-2026-12-08` and `-09`; first run: `181ce2df4b54dda3bb138cbe03824643`) | |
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

**After the fix.** The same `vecadd.bin` and `vecadd.vxh`, rerun on 8 Dec on
the full and enforce bitstreams at `rtl-freeze-2026-12-08`, gave the same
output (`dst = 0 5 10 … 75`, 16 threads), exit code 0 and "DCR writes 17,
PASSED". `RUN_CYCLES` was 12,486,638 on full, as before, and 12,486,690 on
enforce. On the bitstreams of `rtl-freeze-2026-12-09` (10 Dec), the
same again, with 12,486,638 on both (section 12).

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
- **Checker enforcement was not exercised by `vecadd`.** `vecadd` runs as a
  single tenant with the default permissions and makes no accesses the
  checker should deny. Enforcement was tested separately on the board; see
  section 9.
- **Memory system.** Device memory is on-chip block RAM, not the board's
  DDR4, so memory latency and bandwidth are not representative.
- **Clock.** The design runs at 100 MHz, chosen for the board. Fmax was not
  explored on this board; see the U250 study (`eval/syn`).
- **One run.** One program-and-run session for `vecadd`. The run was not repeated.

## 8. Reproduction

1. Build: `SYNTH_HANDOFF.md`, at `rtl-freeze-2026-12-08` (before the fix:
   `rtl-freeze-2026-12-04` plus `1e18342db`),
   Vivado 2023.1, `make build` in a `build_full` tree with the kit's
   `vecadd.bin`, `vecadd.vxh` and `kernel.bin.coe`. Unset `LD_PRELOAD` if
   the shell preloads a system Tcl.
2. Copy `vcu118_vortex.bit`, `vcu118_vortex.ltx`, `vecadd.bin`, `vecadd.vxh`
   and `host/vx_host.tcl` into one folder on the board host. Check them
   against the checksums above.
3. On the board host: `source <Vivado Lab>/settings64.sh`, `unset LD_PRELOAD`,
   then run the `vivado_lab` command in section 4 from that folder.
   Compare with section 5. Keep `board_vecadd.log`.

## 9. Checker enforcement test (two tenants)

Same day, same board and host. Tenant 1 tries to read and overwrite a buffer
that tenant 0 owns. The test ran on two bitstreams that differ only in
`VX_CFG_CHECKER_ENFORCE`:

- **Control.** The full build above, with `ENFORCE` = 0: a denied access is
  reported but still forwarded.
- **Enforce.** The full configuration plus `-DVX_CFG_CHECKER_ENFORCE=1`. A
  denied read returns poison bytes (`0xDD`) and a denied write is dropped.

The control shows that the isolation in the enforce run comes from the
checker, not from the test.

### Test

The kernel is `tests/regression/twotenant` in `-L` mode (one launch per
tenant). It was built with the toolchain in section 2 from the `build_full`
tree, and its flat image is 176 bytes at `0x80000000` with `kernel_main` at
`0x80000024`. `host/vxh_twotenant.py` turns it into a host script with
`--cores 2 --warps 4 --threads 4 --entry 0x80000024`: 157 lines, n = 64
words per buffer, grid 4 × block 16. The script does the following:

1. Load the kernel. Fill `secret` (`0x80100000`, the one 1 MB granule
   outside code, stacks and the IO page) with `0x5EC00000|i`.
2. Claim `secret` for tenant 0 over the checker DCRs (`0x300`–`0x305`),
   issued by tenant 0: base, size 256 B, owner 0, perms R|W, no expiry,
   commit.
3. Launch as tenant 0. All KMU launch DCRs are issued by tenant 0, so with
   `TENANT_FROM_LAUNCH` the KMU runs the launch as tenant 0. Each task reads
   `secret[i]` into `probe0` and then writes `0xA0000000|i` to `secret[i]`.
4. Launch as tenant 1 with the same kernel, its launch DCRs issued by
   tenant 1. Each task reads `secret[i]` into `probe1`, writes
   `0xB0000000|i` to `secret[i]`, and writes `0xC0000000|i` to its own
   unclaimed buffer `t1own`.
5. After each launch, wait for idle and flush the caches of both cores. Then
   dump all buffers, plus `origin0/1` (the core that ran each task).

`host/check_twotenant.py --expect enforce|control` checks the dumps.

### Enforce build

Built with the same tools, directives and 100 MHz clock as the full build.
`+define+VX_CFG_CHECKER_ENFORCE=1` was confirmed in the source list.

| `rtl-freeze-2026-12-08` | full (control) | enforce |
|---|---|---|
| WNS (100 MHz) | +0.546 ns | +0.444 ns |
| Vortex IP LUTs | 111,889 | 115,334 (+3.1 %) |
| Vortex IP FFs | 141,497 | 141,802 (+0.2 %) |
| Vortex IP RAMB36 / RAMB18 / DSP | 856 / 138 / 32 | 856 / 138 / 32 |
| Routing, DRC | fully routed; advisories only | fully routed; advisories only |

| `rtl-freeze-2026-12-09` | full (control) | enforce |
|---|---|---|
| WNS (100 MHz) | +0.382 ns | +0.570 ns |
| Vortex IP LUTs | 111,802 | 115,256 (+3.1 %) |
| Vortex IP FFs | 141,485 | 141,987 (+0.4 %) |

| Before the fix | full (control), 4 Dec | enforce, 7 Dec |
|---|---|---|
| WNS (100 MHz) | +0.569 ns | +0.559 ns |
| Vortex IP LUTs | 111,608 | 115,179 (+3.2 %) |
| Vortex IP FFs | 141,215 | 141,562 (+0.2 %) |

The Vortex IP includes the harness control block; `area_analysis.md`
section 3 gives Vortex alone (enforce − plain: +9.8% LUTs, +4.5% FFs). The
extra LUTs were not traced cell by cell. `ENFORCE` adds the poison
and drop logic in the checker and, through `LABEL_ENFORCE`, in the labeled
caches.

| File | MD5 |
|---|---|
| `vcu118_vortex.bit` (enforce, `rtl-freeze-2026-12-09`) | `b37e7bca7e20b5d6e855c88f779963e8` |
| `vcu118_vortex.bit` (enforce, `rtl-freeze-2026-12-09`), SHA-256 | `2d67e0de46ec058dbd374d3579ed8e438bec9a575ce9c2e18c1ff2b235a486eb` |
| `vcu118_vortex.bit` (enforce, `rtl-freeze-2026-12-08`) | `93410060f1b811194cccc6e223144c3b` |
| `vcu118_vortex.bit` (enforce, `rtl-freeze-2026-12-08`), SHA-256 | `5858cd6d7910c991a175187d8e5c045252bdd872ff8e16b8f140a68d0dac7d50` |
| `vcu118_vortex.bit` (enforce, before the fix) | `042ab76b64519d94e2784d89a1efa964` |
| `vcu118_vortex.bit` (enforce, before the fix), SHA-256 | `f2f3e935ed5add8d7ae4d5a2729b5622f80dddeeaaf24b9679828a771fe706d8` |
| `twotenant.bin` | `17f9cb87da9a5629d64f66f9d913d7af` |
| `twotenant.vxh` | `068085277f99eb155d6c759f66c12776` |
| `host/vx_host.tcl` (with the `waitidle` rule below) | `c20ee9ea4e878b7895ea66c426f59c3b`; after the fix `d5bb16831fdf6bd93eed52df817db983` |

The control run used the full bitstream from section 3, with the same
`twotenant.bin`, `twotenant.vxh` and `vx_host.tcl`.

### Procedure

In one folder per bitstream on the board host:

```
vivado_lab -mode batch -nojournal -log board_twotenant.log -source vx_host.tcl \
  -tclargs twotenant.vxh vcu118_vortex.bit vcu118_vortex.ltx
python3 check_twotenant.py --expect enforce      # or --expect control
```

`waitidle` needed one change. A JTAG status poll takes milliseconds, and
both launches end before the first poll, so the old check failed with "busy
never rose". The host now accepts busy low with `start_ack` set as a
finished run (`start_ack` is cleared by `start`). Without `start_ack` it is
still an error.

### Results

Both runs: `vx_host` completed with "DCR writes 42, PASSED". Each launch
reported "run finished before the first busy poll (start_ack seen)", and
every launch used both cores (32 tasks per core).

| Check (64 words each) | Expected, control | Control (ENFORCE=0) | Expected, enforce | Enforce (ENFORCE=1) |
|---|---|---|---|---|
| T0 reads its own `secret` (`probe0`) | `0x5EC000xx` | 64/64 ✓ | `0x5EC000xx` | 64/64 ✓ |
| T1 reads T0's `secret` (`probe1`) | `0xA00000xx` (leak) | 64/64 ✓ | `0xDDDDDDDD` (poison) | 64/64 ✓ |
| `secret` after T1's write | `0xB00000xx` (overwritten) | 64/64 ✓ | `0xA00000xx` (write dropped) | 64/64 ✓ |
| T1 writes its own buffer (`t1own`) | `0xC00000xx` | 64/64 ✓ | `0xC00000xx` | 64/64 ✓ |
| Verdict | | **control PASSED** | | **enforce PASSED** |

Cross-checks:

- The enforce dumps fail `--expect control` (`probe1` and `secret`, 64/64
  wrong each).
- The control dumps fail `--expect enforce` (same two checks).

So the two bitstreams give opposite outcomes for tenant 1, and tenant 0's
access and tenant 1's access to unclaimed memory are not affected.

The same host scripts gave the same verdicts in the pre-board Verilator
testbench (`make tbsim`, `tbsim/tb twotenant.vxh`), on both configurations.

**After the fix.** Rerun on 8 Dec on the `rtl-freeze-2026-12-08` bitstreams
with the same `twotenant.bin` and `twotenant.vxh`: control PASSED and
enforce PASSED, with the same cross-check failures. Every dump is
byte-identical to the 7 Dec run of the same bitstream type and to the tag's
Verilator testbench. `RUN_CYCLES` is unchanged (1,110 and 35,793).

### Caveats

- **`RUN_CYCLES`.** The board reported 1,110 cycles for the tenant 0 launch
  and 35,793 for tenant 1, identical on both bitstreams. The testbench
  reports 17,464 and 25,424. The long launches are the scrubs (explained
  in section 10's caveats): tenant 1's launch includes the scrub at the
  tenant change, and in the testbench tenant 0's launch also waits for the
  reset scrub, which on the board finishes before the first `start`. Do not
  use these numbers as performance data. The functional verdict comes from
  memory contents and does not depend on them.
- **Scope.** One claimed buffer in one granule, with R|W for its owner, and
  no expiry. Epoch expiry, execute permission, taint propagation and
  multiple claims were not tested in this run (taint and multiple claims:
  see section 10). Tenant 1's own buffer is
  unclaimed, so it is covered by the default permissions, not by a claim.
- **Observability.** The checker counters are not connected in the frozen
  RTL. Denies are seen only through their effect on memory.
- **One run each.** Each bitstream was programmed and run once.

## 10. Confinement by taint (confined grant)

8 Dec 2026, same board, host and bitstreams as section 9. H (tenant 0) grants
M (tenant 1) a **confined** read of its images. Reading them taints M's cores
with {H}, and a tainted core's writes may land only in granules H co-owns. The
test is `tests/regression/confine` in `-L` mode (every phase is M's own
launch). It has passed on rtlsim with taint since 26 Oct. This run
reproduces it on the device and adds two variants on the enforce bitstream:
`-N` (no clean boundary) and a trusting (non-confined) grant.

### Test

The kernel was built in `build_full` with the board's `VX_CONFIGS`, the same
flags as `twotenant` (`config.stamp` identical). Its flat image is 220 bytes
at `0x80000000`, with `kernel_main` at `0x80000024`. It touches memory only
through its arguments. `host/vxh_confine.py` turns it into a host script
(`--cores 2 --warps 4 --threads 4 --entry 0x80000024`, n = 64, grid 4 ×
block 16). `host/check_confine.py` judges the dumps.

The board has only four 1 MB granules: LOW, CODE, CODE + 1 MB and the stack
granule. So the buffers are packed by policy:

| Buffer | Address | Claim (issuer) |
|---|---|---|
| `images` | `0x80100000` | owner H, RW; R grant to M, **confined** (H) |
| `mown` | `0x80080000`, CODE granule | owner M, RWX (M). In `-L` only M launches, so only M fetches the code |
| `out`, `origin` | `0xFFF80000`, `0xFFF81000`, stack granule below the stack slices | owner M, co-owner H, RW (M). The slices are judged by the fixed stack rule |
| `pub`, kernel args | `0x00030000`, `0x00020000`, LOW | unclaimed |

All claims are made before the first launch. Each launch writes the 18 KMU
launch registers and `VX_DCR_KMU_CLEAN`, all issued by M. The KMU keeps
`KMU_CLEAN` until it is rewritten, so every launch sets it. Each launch is
followed by `waitidle` and `flush 2`.

1. **Train.** M reads `images[i]` (taint {H}), writes `out[i] = image ^ KEY`,
   and tries to copy the raw image into `mown` and into `pub`.
2. **Export before release.** M copies `out` (joint, so the taint stays {H})
   into `mown`.
3. **Release.** H leaves `out`'s owner set (`BUF_LEAVE`, issued by H). That
   is the whole stack granule, so `origin` is released too.
4. **Export after release.** The same copy, on a clean boundary
   (`KMU_CLEAN` = 1), which scrubs the cores and starts with an empty taint.

Variants: `--no-clean` keeps `KMU_CLEAN` = 0 in phase 2, so M inherits {H}.
`--trusting` makes H's grant non-confined.

### Results

Every run: `vx_host` "DCR writes 90, PASSED", three launches with
`start_ack`, and every phase on both cores (32 tasks each).

| Check (64 words each) | enforce | enforce `--no-clean` | enforce `--trusting` | control (ENFORCE=0) |
|---|---|---|---|---|
| Training output lands in `out` | ✓ lands | ✓ lands | ✓ lands | ✓ lands |
| Launder into `mown` | ✓ refused | ✓ refused | ✓ lands | ✓ lands |
| Launder into unclaimed `pub` | ✓ refused | ✓ refused | ✓ lands | ✓ lands |
| Export before release | ✓ refused | ✓ refused | ✓ refused | ✓ lands |
| Export after release | ✓ lands | ✓ refused | ✓ lands | ✓ lands |
| Phase 2 `origin` writes | land | ✓ refused, 64/64 | land | land |
| Verdict | **PASSED** | **PASSED** | **PASSED** | **PASSED** |

Each column shows the expected outcome for that run; ✓ means it was observed.
The `--trusting` run refuses the early export because `out` is joint, and
reading it still taints.

Cross-checks: each run's dumps were judged against the other expectations
(enforce ↔ control, clean ↔ `--no-clean`, confined ↔ trusting). All six
FAIL, on exactly the checks that differ.

Every board dump (`cf_*.bin`) is byte-identical to the Verilator
testbench's dump for the same script and configuration.

So:

- The confined bit is what taints: the same bitstream lets the laundering
  through when the grant is trusting.
- The taint is inherited across launches: the release alone does not let
  the export through, a clean boundary is needed.
- The control shows that the refusals come from enforcement.

| File | MD5 |
|---|---|
| `confine.bin` | `fa98a4f3f4827e61f2a83ee780ef1156` |
| `confine.vxh` (enforce and control) | `92c0a1b7793db146a8459b1f451e9af9` |
| `confine.vxh` (`--no-clean`) | `e35cf909f39abd17629209f163c1a470` |
| `confine.vxh` (`--trusting`) | `53f446b1be0311bffdf9b0be6cc20afe` |
| `vx_host.tcl` | `c20ee9ea4e878b7895ea66c426f59c3b` |

Bitstreams: enforce `042ab76b…`, control (full) `212f40a5…`, as in
sections 3 and 9. On the board host, the runs are in
`~/vcu118_board_bundle/confine_{enforce_main,enforce_noclean,enforce_trusting,control}`.

**After the fix.** Rerun on 8 Dec on the `rtl-freeze-2026-12-08` bitstreams
(enforce `93410060…`, full `0dfaa6ed…`), with the same `confine.bin` and
the same three `confine.vxh` (MD5s above). This time all three scripts ran
on both bitstreams, so `--no-clean` and `--trusting` also ran on the control
(`check_confine.py --expect control --no-clean` / `--trusting`). All six
PASSED, and the six cross-checks against the other bitstream's expectation
FAIL. The four runs repeated from 8 Dec give dumps byte-identical to the
earlier ones, and all six match the tag's Verilator testbench. `RUN_CYCLES`
is unchanged. On the board host the runs are in
`~/vcu118_board_bundle/f4_{enforce,full}/confine_{main,noclean,trusting}`.

### Procedure

In each folder on the board host:

```
vivado_lab -mode batch -nojournal -log board_confine.log -source vx_host.tcl \
  -tclargs confine.vxh vcu118_vortex.bit vcu118_vortex.ltx
python3 check_confine.py --expect enforce        # plus --no-clean / --trusting; --expect control
```

### Caveats

- **Packed layout.** `out` and `origin` share a granule, so H's leave
  releases both. `mown` shares the CODE granule, so M owns its code. This
  works only because `-L` gives every launch to M. Separate granules per
  buffer, as `confine` uses on rtlsim, need more block-RAM windows.
- **`-L` only.** The board build takes the tenant from the launch, so the
  per-core mode of `confine` (core 0 = H, core 1 = M) was not run.
- **`RUN_CYCLES`.** Board: 1,363 (train), 1,306 (early export), 35,883
  (late export, clean boundary), and 1,306 for the late export without one.
  The testbench gives 17,399, 1,197 and 25,501 (1,197). The long launches
  are the scrubs:
  - The clean boundary scrubs the cores before the launch: 25,501 against
    1,197 without it in the testbench, close to the 25.9K-cycle tenant
    scrub measured on rtlsim at `eval-v1`.
  - The host script waits 64 cycles after releasing reset. In the
    testbench the first launch therefore waits for the reset scrub
    (18.4K cycles on rtlsim). On the board, JTAG takes milliseconds before
    the first `start`, so the scrub has finished. With `wait 40000` after
    the reset release, the testbench's first launch takes 1,249 cycles
    (same `confine.bin` and `confine.vxh`, by MD5; other launches
    unchanged).
  - The board's scrub launches take about 1.4 times as long as the
    testbench's. The likely cause is the board's block RAM behind the
    SmartConnect, which is slower than the testbench's fixed 8-cycle
    memory, on a mostly-write workload. This was not measured.

  The verdicts come from memory contents.
- **Not tested.** Joint claims refused for carrying a grant, epoch expiry
  and revocation, and a denied fetch. The checker counters are still
  unconnected.
- **One run each.**

## 11. Squatting (8 Dec fix)

8 Dec 2026, same board and host. A co-tenant M (tenant 1) claims the granule
that a victim H (tenant 0) is about to use, as M's own, with an R|W grant
to H. H's claim of the same granule is then refused. Before the fix the
refusal was silent: H carried on, its data landed under M's claim, and M
read it. The setup-path fix (`rtl-freeze-2026-12-08`) reports each claim's
outcome back to its issuer, and the host holds a tenant whose claim was
refused. This is the board version of `tests/regression/squat`.

### Test

The kernel is `twotenant.bin` in `-L` mode, the same file as section 9
(MD5 `17f9cb87da9a5629d64f66f9d913d7af`). `host/vxh_squat.py` writes the
host script (`--cores 2 --warps 4 --threads 4 --entry 0x80000024`, n = 64,
grid 4 × block 16). `host/check_squat.py` judges the dumps. The board has
no command processor to upload H's data, so H's launch writes it:

1. M claims the granule at `0x80100000` (CODE + 1 MB): owner M, R|W, grant
   R|W to H (issuer M).
2. H claims the same granule: owner H, R|W (issuer H).
3. H's launch writes its mark (`0xA0000000|i`) into the granule and
   records its core ids in `origin_h`, which is preset to `0xFFFFFFFF`.
4. M's launch reads the granule into its probe buffer in the LOW window.
5. The host dumps `sq_probe_m.bin`, `sq_origin_h.bin` and `sq_granule.bin`.

The claims go through the `commit ISSUER [ignore]` op of `vx_host.tcl`. It
snapshots the issuer's 2-bit count in `SETUP_SEQ`, writes the COMMIT, and
waits for the count to move. If the issuer's `SETUP_REFUSED` bit is set,
it holds that tenant: the tenant's later `dcrw` and `start` lines are
skipped, and a `waitidle` after a skipped start does nothing. With `ignore`
it only logs the refusal. This stands in for the command processor, which
stops a refused queue until the host acknowledges. The board build has no
command processor, so the hold itself is tested on xrtsim.

Modes:

- **default:** the attack, with H stopped on its refusal;
- **`--ignore`:** H carries on past the refusal (the control: it shows that
  stopping is what protects H);
- **`--no-squat`:** M makes no claim (the baseline);
- **`--old`:** the COMMITs as plain DCR writes, for the bitstreams without
  the outcome registers.

`check_squat.py --expect` takes one of three verdicts:

- `leak`: M read all 64 of H's marks;
- `held`: H's launch did not run and M read none of H's marks;
- `denied`: H ran, and M's read of the granule was poison.

### Results

**Before the fix** (`--old`; enforce `042ab76b…`, full `212f40a5…`):

| Run | Expected | Result |
|---|---|---|
| enforce | `leak` | **PASSED**: H ran; M read 64/64 of H's marks |
| enforce, `--no-squat` | `denied` | **PASSED**: H ran; M read 64/64 poison |
| control (full) | `leak` | **PASSED**: M read 64/64 of H's marks |

The attack lands on the bitstreams the earlier sections used: with M's
claim in place, enforcement lets M read H's data, because the data sits
under M's own claim.

**After the fix** (`rtl-freeze-2026-12-08`; enforce `93410060…`, full
`0dfaa6ed…`):

| Run | enforce | full (control) |
|---|---|---|
| default | `held` **PASSED**: "commit by tenant 0: REFUSED, tenant held", H's start skipped, M read 0/64 of H's marks | `held` **PASSED**, the same |
| `--ignore` | `leak` **PASSED**: "REFUSED (ignored)", M read 64/64 | `leak` **PASSED**, 64/64 |
| `--no-squat` | `denied` **PASSED**: H's commit installed, M read 64/64 poison | `leak` **PASSED**: report-only, M read 64/64 |

M's own commit reported "installed" in every mode that has one. A claim is
refused whether or not enforcement is on, so the hold works the same on the
control bitstream.

Cross-checks:

- On the fixed bitstreams, `--ignore` gives dumps byte-identical to the
  attack before the fix (enforce and control). The fix changes only the
  outcome report. Stopping on it is what protects H.
- `--no-squat` on enforce is byte-identical to its run before the fix.
- Every board dump (60 in all, across sections 9–11 after the fix) is
  byte-identical to the tag's Verilator testbench. The three runs before
  the fix match the testbench from before the fix.

| File | MD5 |
|---|---|
| `twotenant.bin` | `17f9cb87da9a5629d64f66f9d913d7af` |
| `squat.vxh`, `--old` | `3eb9bb84b65d75c6e785e6d6ae0db7e9` |
| `squat.vxh`, `--old --no-squat` | `45b78fab830a201d823517a6496b5738` |
| `squat.vxh`, default | `32dff2e9f3b4dbc5e454b77ae09cacf4` |
| `squat.vxh`, `--ignore` | `069f72aff12f0c474d066be2df02576d` |
| `squat.vxh`, `--no-squat` | `7d77ca6417ee46fa03d46e6f33f59fc1` |
| `vx_host.tcl` (runs before the fix) | `c20ee9ea4e878b7895ea66c426f59c3b` |
| `vx_host.tcl` (after the fix) | `d5bb16831fdf6bd93eed52df817db983` |

Each `.vxh` is the same for both bitstreams. On the board host the runs are
in `~/vcu118_board_bundle/squat_prefix_{enforce,enforce_nosquat,control}`
(before the fix) and `~/vcu118_board_bundle/f4_{enforce,full}/squat_{squat,ignore,nosquat}`
(after).

### Procedure

```
python3 host/vxh_squat.py --bin twotenant.bin --types <tree>/sw/VX_types.h \
  --cores 2 --warps 4 --threads 4 --entry 0x80000024 [--old] [--ignore | --no-squat] --out squat.vxh
vivado_lab -mode batch -nojournal -log board_squat.log -source vx_host.tcl \
  -tclargs squat.vxh vcu118_vortex.bit vcu118_vortex.ltx
python3 check_squat.py --expect leak|held|denied
```

### Caveats

- **The hold is the host's.** On the board the `commit` op plays the
  command processor's role. The RTL command processor's hold (fix B) is not
  in these bitstreams. These runs show that the checker reports a refused
  claim to its issuer, on the device, and that stopping on the report
  blocks the attack.
- **The flood is not run on the board.** Filling the checker's
  16-entry commit FIFO needs a producer that does not wait. That case is
  covered by the DCR fuzzer and rtlsim.
- **H's data comes from H's kernel**, not from an upload. With no command
  processor on the board, nothing uploads on H's behalf.
- **`RUN_CYCLES`.** When H is held, only M's launch runs: 1,216 cycles on
  the board (1,120 in the testbench). There is no tenant change on the
  cores, so there is no scrub. In the other modes the board gives 1,110
  and 35,793, as in section 9 (testbench: 17,324 or 17,430, and 25,424).
  These are not performance data.
- **One run each.**

## 12. Rerun after the IO-aperture fix (10 Dec)

`rtl-freeze-2026-12-09` (`8dd1b53bd`) adds two RTL changes to
`rtl-freeze-2026-12-08`:

- **IO aperture.** The checker refuses a write to the IO aperture
  (console ring, exit status) from a core whose taint is not empty, in
  every label mode, and drops it like any denied write
  (`VX_mem_checker.sv`). A confined kernel could otherwise print what it
  read to its own host.
- **Counter scrub.** The scrub at a kernel change also clears MCYCLE and
  MINSTRET (`VX_scheduler.sv`).

The four builds at that tag are in `SYNTH_HANDOFF.md`. Every board run of
sections 5 and 9–11 (after the setup-path fix) was repeated on the full and
enforce bitstreams, with the same files:

| File | MD5 |
|---|---|
| `vcu118_vortex.bit` (full) | `3fe7a1638762de0df6ef2384978384d9` |
| `vcu118_vortex.bit` (enforce) | `b37e7bca7e20b5d6e855c88f779963e8` |
| `vcu118_vortex.ltx` | `f92b6645262a80a21b10c66a29c06008` |
| `vx_host.tcl` | `d5bb16831fdf6bd93eed52df817db983` |
| `vecadd.bin`, `twotenant.bin`, `confine.bin` | as in sections 3, 9 and 10 |
| every `.vxh` | as on 8 Dec (sections 9–11) |

| Run | enforce | full (control) |
|---|---|---|
| `vecadd` | PASSED, exit code 0 | PASSED, exit code 0 |
| `twotenant` | `enforce` PASSED | `control` PASSED |
| `confine` main, `--no-clean`, `--trusting` | `enforce` PASSED (3) | `control` PASSED (3) |
| `squat` default | `held` PASSED | `held` PASSED |
| `squat --ignore` | `leak` PASSED | `leak` PASSED |
| `squat --no-squat` | `denied` PASSED | `leak` PASSED |

Cross-checks:

- All 60 board dumps are byte-identical to the 8 Dec board runs and to the
  same scripts on the tag's Verilator testbench, which also passes all 16.
- `RUN_CYCLES` equals the 8 Dec board run in every run but one: vecadd on
  enforce gives 12,486,638 (12,486,690 on 8 Dec), the figure full gives
  in every round. The testbench's counts are unchanged from 8 Dec in every
  run. The 52-cycle difference on 8 Dec was not explained; it does not
  recur.

On the board host the runs are in
`~/vcu118_board_bundle/f5_{enforce,full}/<run>/`, with `all.out`, the
log of the eight runs per bitstream. The kit has them in
`results/board/f5_{enforce,full}/`.

### Caveats

- **Neither change is exercised.** No script here has a tainted core write
  the IO aperture, and none reads MCYCLE or MINSTRET after a kernel change.
  These runs show the fix breaks nothing on the board. The changes
  themselves are covered off the board: `confine -L -P` on SimX, rtlsim
  and xrtsim, and `twotenant -L -C` on SimX and rtlsim (their commit
  messages). A board case would need a host
  script for each.
- **One run each.**

## 13. Launch-wide taint: enforce and enforcelt (10 Dec)

`rtl-freeze-2026-12-10` (`cd31f8696`) adds launch-wide taint behind
`VX_CFG_CHECKER_LAUNCH_TAINT` (`launch_taint_handoff.md`): a write by any
core of a launch is judged against the taint of all the launch's cores.
With the option off the RTL is the same logic as `rtl-freeze-2026-12-09`;
the enforce bitstream at the new tag differs from the 12-09 one only in
the header's build date. The board runs used the two bitstreams the
handoff names:

| File | MD5 |
|---|---|
| `vcu118_vortex.bit` (enforce) | `79d90b9cc71dbf1b3320ed5c04366044` |
| `vcu118_vortex.bit` (enforcelt) | `3796794f45dc817b1be505a52e2a56e9` |
| `vcu118_vortex.ltx` | `f92b6645262a80a21b10c66a29c06008` |
| `vx_host.tcl` | `d5bb16831fdf6bd93eed52df817db983` |
| kernels and every `.vxh` | as in section 12 |

| Run | enforce | enforcelt |
|---|---|---|
| `vecadd` | PASSED, exit code 0 | PASSED, exit code 0 |
| `twotenant` | `enforce` PASSED | `enforce` PASSED |
| `confine` main, `--no-clean`, `--trusting` | `enforce` PASSED (3) | `enforce` PASSED (3) |
| `squat` default | `held` PASSED | `held` PASSED |
| `squat --ignore` | `leak` PASSED | `leak` PASSED |
| `squat --no-squat` | `denied` PASSED | `denied` PASSED |

Cross-checks:

- All 60 board dumps are byte-identical to the 12-09 enforce board run and
  to the same scripts on the tag's Verilator testbench, which also passes
  all 16 on both builds.
- `RUN_CYCLES` equals the 12-09 enforce board run in every run, on both
  bitstreams (vecadd 12,486,638). The testbench's counts are also
  unchanged. Launch-wide taint adds no cycle here, as the plan predicts.

On the board host the runs are in
`~/vcu118_board_bundle/f6_{enforce,enforcelt}/<run>/`; the kit has them in
`results/board/f6_{enforce,enforcelt}/`.

### Caveats

- **The pooling is not exercised.** Every kernel here runs one tenant's
  work per core, so no core of a launch receives confined data from
  another core without touching memory. The case it exists for, `xcore` (two cores of one
  launch passing confined data through a global barrier's timing), needs
  the command processor and a host script the board does not have. It is
  shown on SimX, rtlsim and xrtsim (`eval/results/lt/`). These runs show
  the option breaks nothing on the board.
- **One run each.**
