# VCU118 board runs: raw evidence

The logs, memory dumps and verdicts behind `board_run.md` (branch
`sec-mem-checker`), copied from the run folders on the board host. The
board host used Vivado Lab 2024.2. The bitstreams are not included; their
checksums are in `board_run.md` and `../synth/README.md`.

| Folder | `board_run.md` | Bitstream | What ran |
|---|---|---|---|
| `vecadd/` | §3–§5 | full | `vecadd.vxh`: the first board run |
| `twotenant_enforce/` | §9 | enforce | `twotenant.vxh`, tenant 1 against tenant 0's claimed buffer |
| `twotenant_control/` | §9 | full | the same script |
| `confine_enforce_main/` | §10 | enforce | `confine.vxh`: confined grant, clean boundary before the late export |
| `confine_enforce_noclean/` | §10 | enforce | `--no-clean` |
| `confine_enforce_trusting/` | §10 | enforce | `--trusting`: the grant does not taint |
| `confine_control/` | §10 | full | the main `confine.vxh` |
| `jtag_chain/` | §2 | | the JTAG chain check made before the first run |
| `squat_prefix_enforce/` | §11 | enforce | `squat.vxh --old`: M squats H's granule; the refusal of H's claim is silent |
| `squat_prefix_enforce_nosquat/` | §11 | enforce | `--old --no-squat`: the baseline |
| `squat_prefix_control/` | §11 | full | `squat.vxh --old` |

Each run folder holds the files that ran: the kernel image (`*.bin`), the
host script (`*.vxh`), `vx_host.tcl` and the checker script. It also holds
what the run produced: the Vivado Lab log (`board_*.log`), the console
output (`run.out`, or `run_vecadd.out`), the exit status (`rc.txt`), the
memory dumps (`tt_*.bin`, `cf_*.bin`) and the verdict (`check.out`). The
files that ran match the MD5 sums in `board_run.md`. `vecadd/MD5SUMS` is
the board bundle's own list.

The runs above used the bitstreams of `rtl-freeze-2026-12-04` (full, 4
Dec; enforce, 7 Dec). The `squat_prefix_*` folders record the squat on
those bitstreams, before the setup-path fix. Each one holds a `testbench/`
folder with the run of the same script on the pre-fix Verilator
testbench (`tb.out` and its dumps). The board dumps are byte-identical to
them:

| Folder | `check_squat.py --expect` | Result |
|---|---|---|
| `squat_prefix_enforce/` | `leak` | PASSED: H ran; M read 64/64 of H's marks |
| `squat_prefix_enforce_nosquat/` | `denied` | PASSED: H ran; M read 64/64 poison |
| `squat_prefix_control/` | `leak` | PASSED: M read 64/64 of H's marks |

Re-check a verdict from the dumps:

```
cd twotenant_enforce && python3 check_twotenant.py --expect enforce
cd confine_enforce_noclean && python3 check_confine.py --expect enforce --no-clean
cd squat_prefix_enforce && python3 check_squat.py --expect leak
```

Provenance notes:

- **twotenant `check.out`** was not saved at run time. It was regenerated
  on 8 Dec 2026 from the dumps in the folder, with the same
  `check_twotenant.py`. Both still pass.
- **confine `check.out`** was written on the board host right after each
  run.
- **`twotenant_control/attempt1/`** is the first control run. It failed
  with "busy never rose": both launches finished before the first JTAG
  poll. This led to the `waitidle` change described in `board_run.md` §9.
  The top-level files in `twotenant_control/` are the rerun with the fixed
  `vx_host.tcl`.

## After the setup-path fix (`rtl-freeze-2026-12-08`)

`f4_enforce/` and `f4_full/` hold every board run repeated on the
bitstreams built at the tag (checksums in `../synth/README.md`), plus the
new squat runs. The bitstream was programmed from the top of each folder
(not included); `vx_host.tcl` there is the tag's version, which adds the
`commit` op. Each run folder holds a `testbench/` folder with the same
script run on the tag's Verilator testbench. All 60 board dumps are
byte-identical to the testbench's.

| Run | Script | enforce | full (control) |
|---|---|---|---|
| `vecadd` | `vecadd.vxh` | PASSED | PASSED |
| `twotenant` | `twotenant.vxh` | `--expect enforce` PASSED | `--expect control` PASSED |
| `confine_main` | `confine.vxh` | `enforce` PASSED | `control` PASSED |
| `confine_noclean` | `--no-clean` | PASSED | PASSED |
| `confine_trusting` | `--trusting` | PASSED | PASSED |
| `squat_squat` | `vxh_squat.py` | `held`: H's commit REFUSED, H held, its start skipped | `held`, the same |
| `squat_ignore` | `--ignore` | `leak`: 64/64 | `leak`: 64/64 |
| `squat_nosquat` | `--no-squat` | `denied`: 64/64 poison | `leak` (report-only) |

The `twotenant` and `confine` scripts and kernels are the same files as
before the fix (same MD5). Their dumps are byte-identical to the pre-fix
runs wherever a pre-fix dump exists. The pre-fix testbench never ran
`confine --no-clean` or `--trusting` on full.

The squat `.vxh` MD5s: `squat_squat` `32dff2e9f3b4dbc5e454b77ae09cacf4`,
`squat_ignore` `069f72aff12f0c474d066be2df02576d`, `squat_nosquat`
`7d77ca6417ee46fa03d46e6f33f59fc1` (the same for both builds).

## After the IO-aperture fix (`rtl-freeze-2026-12-09`)

`f5_enforce/` and `f5_full/` hold the same eight runs on the bitstreams
built at `rtl-freeze-2026-12-09` (checksums in `../synth/README.md`). That
tag adds two RTL changes to `rtl-freeze-2026-12-08`: a tainted core may not
write the IO aperture (console, exit status), and the scrub at a kernel
change clears MCYCLE and MINSTRET. Every script, kernel and `vx_host.tcl`
is the same file as in `f4_*`. Each run folder holds a `testbench/` folder
with the same script run on the tag's Verilator testbench. `all.out` is
the board host's log of the eight runs.

All 16 runs pass with the same verdicts as `f4_*` (table above). All 60
board dumps are byte-identical to the testbench's and to the `f4_*`
board dumps. `RUN_CYCLES` is the same as on `f4_*` in every run except
vecadd on enforce: 12,486,638 here, 12,486,690 in `f4_enforce`. 12,486,638
is also what full gives, in both rounds.

These scripts do not exercise either change: no tainted core writes the
IO aperture, and none reads MCYCLE or MINSTRET after a kernel change.

## Launch-wide taint (`rtl-freeze-2026-12-10`)

`f6_enforce/` and `f6_enforcelt/` hold the same eight runs on the enforce
and enforcelt bitstreams built at `rtl-freeze-2026-12-10` (checksums in
`../synth/README.md`). That tag adds launch-wide taint as an option; the
enforce bitstream has it off (the same configuration data as
`f5_enforce`'s), enforcelt has it on. Every script, kernel and
`vx_host.tcl` is the same file as in `f5_*`. Each run folder holds a
`testbench/` folder with the same script run on the tag's Verilator
testbench of that build.

All 16 runs pass with the enforce verdicts. All 60 board dumps are
byte-identical to the testbench's and to the `f5_enforce` board dumps,
and `RUN_CYCLES` is the same as in `f5_enforce` in every run.

These kernels run one tenant's work per core, so the pooling itself is
not exercised; the `xcore` exhibit is not on the board.
