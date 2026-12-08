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

Each run folder holds the files that ran: the kernel image (`*.bin`), the
host script (`*.vxh`), `vx_host.tcl` and the checker script. It also holds
what the run produced: the Vivado Lab log (`board_*.log`), the console
output (`run.out`, or `run_vecadd.out`), the exit status (`rc.txt`), the
memory dumps (`tt_*.bin`, `cf_*.bin`) and the verdict (`check.out`). The
files that ran match the MD5 sums in `board_run.md`. `vecadd/MD5SUMS` is
the board bundle's own list.

Re-check a verdict from the dumps:

```
cd twotenant_enforce && python3 check_twotenant.py --expect enforce
cd confine_enforce_noclean && python3 check_confine.py --expect enforce --no-clean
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
