# VCU118 proof-of-concept flow

Runs Vortex with the memory checker on a Xilinx VCU118 (XCVU9P), driven
over JTAG. There is no PCIe, no XRT and no host driver. The goal is a
functional demonstration and post-route area/timing on the board's
device, not performance.

**Nothing under `hw/rtl` changes.** `Vortex_axi` is used as is. Everything
in this directory is board harness.

## Pieces

| File | What |
|---|---|
| `vx_vcu118_ctrl.sv` | AXI-Lite registers that drive `Vortex_axi` the way `sim/rtlsim/processor.cpp` does: one-cycle DCR write/read pulses with the issuer (tenant), a one-cycle `start`, `busy`/`start_ack`, a run timer, a DCR-write count, and each tenant's claim outcome (`SETUP_SEQ` at `0x30`, `SETUP_REFUSED` at `0x34`) |
| `vx_vcu118_core.sv`, `Vortex_vcu118.v` | `Vortex_axi` + the bridge; the Verilog top the block design references |
| `project.tcl`, `vcu118.xdc` | Block design and build: `clk_wiz` (250 MHz board clock → 100 MHz), `proc_sys_reset` on CPU_RESET, a JTAG-to-AXI master, SmartConnect, three block-RAM windows, `busy` on GPIO_LED_0 |
| `tb/tb_main.cpp` | Verilator testbench: the same memory windows and the JTAG host, through the bridge only. Executes host scripts |
| `host/vx_host.tcl` | Board host: executes the same host scripts over JTAG-to-AXI in Vivado's hardware manager |
| `host/vxh_kernel.py` | Emits a host script for a bare-metal kernel (the `sim/rtlsim/main.cpp` sequence) |
| `host/vxh_twotenant.py`, `host/check_twotenant.py` | Two-tenant enforcement test and its verdict (`board_run.md` §9) |
| `host/vxh_confine.py`, `host/check_confine.py` | Confinement by taint through a confined grant (§10) |
| `host/vxh_squat.py`, `host/check_squat.py` | The squat: a co-tenant claims the victim's granule first (§11). `--old` for bitstreams without the claim outcome registers, `--ignore` for the control, `--no-squat` for the baseline |

## Memory map

Vortex's default map, so images built for rtlsim run unmodified:

| Window | Base | Default size | Holds |
|---|---|---|---|
| LOW | `0x00000000` | 1 MB (`LOW_KB`) | IO page (COUT ring, exit code at `0x8348`), user buffers from `0x10000` |
| CODE | `0x80000000` | 2 MB (`CODE_KB`) | kernel image at STARTUP_ADDR, its data and bss |
| STACK | `4 GB − STACK_KB` | 512 KB (`STACK_KB`) | per-thread stacks below `0xFFFF0000` (2 cores × 4 warps × 4 threads × 8 KB) |
| control | `0x44A00000` | 64 KB | `vx_vcu118_ctrl` registers: **host only**, excluded from Vortex's address space |

## Host scripts (`.vxh`)

One op per line, `#` comments, numbers in C syntax. The testbench and the
board host implement the same ops; `tb/tb_main.cpp` is the reference.

```
reset 1|0               hold / release Vortex (CTRL.vx_reset)
load ADDR FILE          binary into device memory
zero ADDR LEN | w32 ADDR VAL
coutinit                clear the COUT ring indices
dcrw ADDR VAL [ISSUER]  DCR write through the bridge; skipped if ISSUER is held
commit ISSUER [ignore]  checker BUF_COMMIT from ISSUER, then wait for its outcome
                        (SETUP_SEQ moves); if refused, hold ISSUER: its later
                        dcrw and start are skipped. `ignore` only logs it
dcrr ADDR TAG [EXPECT]  DCR read through the bridge
start [TENANT]          launch; skipped if TENANT is held
waitidle [MAXCYC]       poll busy, drain COUT
flush NCORES            cache-flush DCR reads
expect32 ADDR VAL | exitcode [EXPECT] | dump ADDR LEN FILE | print TEXT | wait N
```

## Use

From the configured build tree (`<build>/hw/syn/xilinx/vcu118`), with
`VORTEX_HOME` and `XILINX_VIVADO` set:

```
make lint                               # Verilator lint, harness + Vortex
make tbsim                              # build the testbench
make tbrun KERNEL=vecadd                # vecadd.bin -> vecadd.vxh -> testbench
make bd KERNEL=vecadd                   # block design, validated (no licence needed)
make build KERNEL=vecadd                # bitstream: needs the xcvu9p licence
make board-run KERNEL=vecadd            # program the board and run vecadd.vxh
```

`make build BOARD=0 DEVICE=<part>` builds the same block design on another
part, without board pins, through routing. Use it only to check the flow on
a part you hold a licence for.

## Configuration

`VX_CONFIGS` defaults to `eval/syn`'s `vx2r_full`: 2 cores, L2+L3, checker,
taint, tenant from launch. F is disabled, as in the upstream sandbox: there
is no FPU IP in this flow.

## Status

- **RTL `rtl-freeze-2026-12-10`** (launch-wide taint, off by default, on
  top of the IO-aperture refusal, the MCYCLE/MINSTRET scrub and the
  setup-path fix). The board bitstreams are the enforce and enforcelt
  (launch-wide taint on) builds at that tag: `vcu118_vortex.bit` MD5
  `79d90b9cc71dbf1b3320ed5c04366044` (enforce) and
  `3796794f45dc817b1be505a52e2a56e9` (enforcelt), `vcu118_vortex.ltx` MD5
  `f92b6645262a80a21b10c66a29c06008`. Plain, full and enforcent were built
  for area and timing only. All five meet timing at 100 MHz
  (`vcu118_bringup_machine.md`). Every board run passes on both
  (`board_run.md` §13). The bitstreams of `rtl-freeze-2026-12-09` (full
  `3fe7a163…`, enforce `b37e7bca…`) have the same configuration data as
  the 12-10 full and enforce and were used for the runs of §12. The bitstreams of `rtl-freeze-2026-12-08` (full
  `0dfaa6ed…`, enforce `93410060…`) were used for the 8 Dec runs. Those of
  `rtl-freeze-2026-12-04` (full `212f40a5…`, enforce `042ab76b…`) lack the
  setup-outcome registers; they were used for the runs before the
  setup-path fix.
- Lint clean; `hello` and hostless `vecadd` pass in the testbench through
  the bridge (exit 0, no DECERR).
- Block design validates on `xilinx.com:vcu118:part0:2.3`.
- **Runs on the board** (7 Dec 2026, full configuration, Vivado Lab 2024.2):
  `vecadd` passes with exit code 0. See `board_run.md`. On that board
  JTAG-to-AXI puts the first burst word rightmost; `vx_selftest`, which
  `board-run` calls first, detects this, so keep it as the first step.
- **Checker on the board** (`board_run.md` §9, §10): two-tenant
  enforcement (`host/vxh_twotenant.py`) and confinement by taint through a
  confined grant (`host/vxh_confine.py`, `-L` mode, with `--no-clean` and
  `--trusting` variants) pass on the enforce bitstream, and the control
  bitstream leaks as expected.
- **Squatting on the board** (`board_run.md` §11): before the fix a
  co-tenant's claim captures the victim's data on the enforce bitstream;
  at the fix tag the victim's claim is reported refused and the host holds
  it (`commit` op, `host/vxh_squat.py`, `host/check_squat.py`). Every
  board run of §§5, 9–11 was repeated on the new bitstreams and matches the
  testbench byte for byte.
- The COE preload of the CODE window is set in the block design but not
  confirmed on hardware: the board run reloads the kernel over JTAG
  (`load`), the primary path.
- Checker counters (`cnt_denies` and the rest) are unconnected in the
  frozen RTL. Read enforcement outcomes from memory (`expect32`, `dump`),
  or add an ILA on kept nets.
