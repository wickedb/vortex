# VCU118: timing analysis of the memory checker (preliminary)

RTL: `rtl-freeze-2026-12-08`, the setup-path fix. Builds of 8 Dec 2026.
The results from the earlier tag, `rtl-freeze-2026-12-04`, are kept as
"before the fix" rows.

Does the memory checker change the critical path? This is a preliminary
answer from four VCU118 implementation runs. They have the same RTL, tools,
directives and 100 MHz constraint, and differ only in the checker
configuration. Area is not covered here; see `area_analysis.md`.

## 1. Summary

- **The critical path is the same in all four builds.** It is in the board
  harness, not in Vortex: the CODE block-RAM controller's address register
  driving the 2 MB CODE memory. The path has 0 logic levels and about 99%
  wire delay.
- **No checker logic is on any timing-critical path.** The worst path into
  or out of any checker cell has at least +2.32 ns of slack at 100 MHz, and
  of any cache-label cell at least +2.70 ns: about 4× the design's WNS.
  The registers the fix adds (the per-issuer outcome registers and the
  installer's issuer field) have at least +2.89 ns.
- **The 2 MHz spread (106.7 → 104.6 MHz) is placement on that harness
  path.** The path's RTL is the same in every build, and the spread is not
  in configuration order: enforce without taint (106.4 MHz) is closer to
  plain than full (105.8 MHz) is.
- **Vortex's own worst path moves between builds, and is never checker
  logic.** In enforce and enforcent it is a 1- or 5-level stream-buffer
  path in the L3 or L2 bypass, with 0.84–0.86 ns of slack; in full and
  plain it has 1.6–2.1 ns. Before the fix the full build had the outlier
  and enforce did not. The outlier moves with placement, not with the
  checker.

Suggested wording: *"On the VCU118, adding the memory checker does not change
the design's critical path. The worst path is the same harness path, with
the same logic depth, in builds with and without the checker. No checker
logic is near the critical path (at least 2.3 ns of slack at 100 MHz), and
the up to 2 MHz difference in estimated Fmax comes from wire delay on a
path whose RTL is the same in all builds."*

The caveats in section 6 limit what can be claimed beyond this, in
particular about Fmax.

## 2. Builds compared

All four builds share the following:

- RTL `rtl-freeze-2026-12-08` (branch `setup-fix`; the build commits differ
  from the tag only in documentation).
- Vivado 2023.1 and part `xcvu9p-flga2104-2L-e`.
- Default synthesis and implementation directives.
- A 100 MHz kernel clock (10 ns period).
- The same harness (Vortex_axi, control block, SmartConnect, three
  block-RAM windows, JTAG-to-AXI).
- The base configuration: 2 cores, L2 + L3, F extension disabled.

| Build | Extra configuration | Checker |
|---|---|---|
| plain | none | none |
| full | `CHECKER_ENABLE`, `CHECKER_TAINT_ENABLE`, `CHECKER_TENANT_FROM_LAUNCH` | reports denies, still forwards them |
| enforce | full + `CHECKER_ENFORCE=1` | poisons denied reads, drops denied writes |
| enforcent | enforce without `CHECKER_TAINT_ENABLE` | as enforce, without confinement by taint |

Each build was implemented once. The enforce build has every RTL change of
the full build plus more, and enforcent has all of enforce's except taint,
so they are further implementation samples of the checker's effect. The
builds before the fix were plain, full and enforce at
`rtl-freeze-2026-12-04` (plus an enforce-without-taint build, notaint, that
was used only for area).

## 3. Whole-design timing

From `timing.rpt` of each build, all clocks:

| | plain | full | enforce | enforcent |
|---|---|---|---|---|
| WNS / TNS | +0.629 / 0 ns | +0.546 / 0 ns | +0.444 / 0 ns | +0.605 / 0 ns |
| WHS (hold) | +0.009 ns | +0.009 ns | +0.009 ns | +0.009 ns |
| Fmax ≈ 1000 / (10 − WNS) | 106.7 MHz | 105.8 MHz | 104.6 MHz | 106.4 MHz |
| Critical path | `code_ctrl` → `code_mem` | `code_ctrl` → `code_mem` | `code_ctrl` → `code_mem` | `code_ctrl` → `code_mem` |
| Logic levels | 0 | 0 | 0 | 0 |
| Data path (wire) | 8.687 ns (8.606) | 8.754 ns (8.676) | 9.273 ns (9.192) | 8.384 ns (8.308) |

Before the fix: WNS +0.656 (plain), +0.569 (full), +0.559 ns (enforce),
the same critical path, data path 9.135, 9.283 and 9.207 ns.

The critical path in detail:

- Start: `design_1_i/code_ctrl/…/ADDR_SNG_PORT.bram_addr_int_reg[n]` (or a
  replica of it).
- End: the ADDR pin of one of the 2 MB CODE block RAM's 512 primitives,
  `design_1_i/code_mem/…/ramloop[k]…`.

The register index n and primitive k change between builds, but the path is
the same in kind: one AXI BRAM controller register fans out to the address
pins of every CODE RAM primitive. Logic delay is under 0.1 ns. The path is
in the harness, and the Vortex configuration does not change its RTL.

The data-path delays differ by up to 0.89 ns between builds; WNS also
includes the clock skew to the particular RAM primitive, so the two do not
track exactly. The WNS spread (0.185 ns) is not in configuration order:

- enforcent, which has all of enforce's logic but taint, has more slack
  than full;
- the order of full and enforce relative to plain is the same as before
  the fix, but the gaps are different (0.087 and 0.097 ns before, 0.083
  and 0.185 ns now).

## 4. Inside Vortex

### Method

In each routed checkpoint, the 1,000 worst setup paths whose start and end
are both sequential cells under `design_1_i/vortex/` were listed (`-nworst 1
-unique_pins`).

A path counts as **checker logic** when any cell or net on it has a name
matching
`taint|tenant|chk|checker|scrub|epoch|label|lbl|poison|sec_|g_checker`.
This covers:

- the checker instance `chk_inst` (VX_mem_checker, its DCR, store and fault
  units);
- taint and tenant signals in the cores, KMU and LSU, and the scrub logic;
- the cache line-label store (`label_store`) and the label registers.

Separately, the worst setup path into and out of every sequential cell
under `*chk_inst*` and every `*label*` cell was reported, and, in full and
enforce, into and out of the registers the fix adds (`seq_r`,
`refused_r`, `ins_iss`) and the pending FIFO, which the fix widens by the
issuer field.

### Results

| | plain | full | enforce | enforcent |
|---|---|---|---|---|
| Worst Vortex path, slack | +2.091 ns | +1.594 ns | +0.838 ns | +0.864 ns |
| ≈ Fmax of Vortex alone | 126.4 MHz | 119.0 MHz | 109.1 MHz | 109.5 MHz |
| Worst path | L2 bank MSHR `dequeue_id_r` → L2 bank `reg_s0` | L2 bank `core_rsp_queue` `valid_in_r` → its `data_out_r` | L3 bypass `core_bus_nc_switch` response arbiter `valid_in_r` → its `data_out_r` | socket 0 `sc_state` → L2 bypass `mem_bus_out_arb` `data_out_r` |
| Its logic levels, wire | 2, 7.17 ns | 1, 7.43 ns | 1, 8.47 ns | 5, 7.89 ns |
| Median slack of the 1,000 | 2.94 ns | 2.35 ns | 2.60 ns | 1.97 ns |
| Checker/label paths among the 1,000 | 0 | 63 ¹ | **0** | 1 ² |
| Worst slack into or out of `chk_inst` | — | +2.323 ns | +3.113 ns | +2.475 ns |
| Worst slack into or out of label cells | +5.101 ns ³ | +2.700 ns | +2.951 ns | +3.219 ns |
| Worst slack into or out of the fix's registers ⁴ | — | +2.89 ns | +5.74 ns | not run |

¹ All 63 run from the checker's pending-FIFO state (`pending_size`) to
the check stage's `s1_data`: the stall while a claim is pending, which
existed before the fix. Their slack is +2.323 to +2.549 ns. They enter
the list because the full build's 1,000th path now has +2.549 ns of
slack; before the fix the list was tighter and the checker's worst path
(+2.255 ns) fell outside it.

² The L1 memory arbiter's `scrubbed_r` in socket 1, +1.988 ns.

³ The plain build keeps a few label registers (`fbuf_label_r`) that hold
constant values without the checker.

⁴ `seq_r`, `refused_r` and `ins_iss`. The pending FIFO's worst is +2.323
ns in full and +3.925 ns in enforce: the stall path of note 1.

Before the fix:

| | plain | full | enforce |
|---|---|---|---|
| Worst Vortex path, slack | +1.845 ns | +0.736 ns | +1.450 ns |
| Worst path | L3 bank `reg_cmt` → L3 `data_store` BRAM | L3 `mem_rsp_xbar` `valid_in_r` → L3 bank `fbuf_data_r` | L3 bank `reg_cmt` → L3 `data_store` BRAM |
| Median slack of the 1,000 | 2.68 ns | 1.93 ns | 2.29 ns |
| Checker/label paths among the 1,000 | 6 | 0 | 0 |
| Worst slack into or out of `chk_inst` | — | +2.255 ns | +3.198 ns |
| Worst slack into or out of label cells | +5.104 ns | +4.284 ns | +2.961 ns |

Observations:

1. **The checker is not near the critical path in any checker build.**
   The worst path into or out of any checker or label cell has at least
   +2.323 ns of slack (full), about 4× the whole-design WNS and 0.7 ns or
   more beyond the worst Vortex path of every build. On its own, the
   checker logic would meet timing at roughly 130 MHz.
2. **The fix adds nothing near the critical path.** Its registers' worst
   slack is +2.89 ns (full, into `refused_r`) and +5.74 ns (enforce). The
   checker's worst path in full is the pending-FIFO stall, which predates
   the fix and had +2.255 ns before it.
3. **The worst Vortex path is a placement outlier that moves between
   builds.** In enforce (+0.838 ns) it is a stream buffer's `valid_in_r`
   driving its own output register across a wide word, 1 LUT level and 98%
   wire: the same kind of high-fanout path as the full build's outlier
   before the fix (+0.736 ns, the L3 memory-response crossbar). In
   enforcent (+0.864 ns) it is a socket's state machine into the L2
   bypass arbiter, 5 levels. None of these touches checker logic, and the
   build that had the outlier before the fix (full) now has +1.594 ns.
4. Vortex's worst path has more slack than the harness path in every build.
   The Vortex number is the margin left before the core would limit the
   clock; it does not set the achieved clock.

## 5. Where the 2 MHz comes from

106.7 → 104.6 MHz (plain → enforce) is a WNS difference of 0.185 ns on the
harness path in section 3. That path:

- is the same RTL in every build;
- has no logic, so its delay is placement and routing of one register's
  fanout across the CODE block RAMs;
- varies by more than 0.185 ns between builds (8.38–9.27 ns of data path).

So the spread is fully explained by placement variation on a path that
does not involve Vortex.

The checker could still affect this path indirectly. The checker designs
are larger, which changes the placer's starting point, and that moves the
harness's placement. That is the same mechanism as placement noise, and one
run per configuration can't separate it from seed-to-seed noise. It is not a
change to the critical path's logic.

### Power (vectorless estimate)

`report_power` on the routed checkpoints of plain and enforce, with
Vivado's default activity (no simulation or board activity file). This is
the tool's estimate, not a measurement:

| | plain | enforce |
|---|---|---|
| Total on-chip | 5.646 W | 5.406 W |
| Dynamic / device static | 3.117 / 2.529 W | 2.880 / 2.525 W |
| Vortex IP (`vortex`) | 2.071 W | 1.848 W |
| Confidence level | Medium | Medium |

The estimate puts enforce *below* plain, which cannot be the checker's
real cost: vectorless analysis propagates default toggle rates through the
logic, and the extra gating in the enforce design lowers the propagated
activity. Do not quote a power cost for the checker from these numbers;
it needs an activity file from simulation or the board.

## 6. Caveats

- **Not an Fmax measurement.** The runs were constrained at 100 MHz, and
  Vivado stops improving a path once it meets the target. The "≈ Fmax"
  figures above are the slack at 100 MHz converted to a frequency. They are
  not results of runs at higher constraints. For Fmax, use the U250 study
  (`eval/syn`) or rerun these builds at, for example, 125 MHz.
- **One implementation per configuration.** No seeds or placer directives
  were swept. The enforce and enforcent builds act as further checker
  samples, but they are not the same RTL as full. Showing the placement argument statistically
  would take about three to five runs per configuration with different
  directives.
- **Classification by name.** Checker logic is identified by hierarchical
  cell and net names (section 4). Logic that synthesis merged into a
  differently named cell would not be counted. The separate worst-slack
  queries on `chk_inst` and the label cells don't depend on the regex.
- **Top 1,000 paths.** Paths beyond the 1,000 worst in Vortex were not
  classified. The `chk_inst` and label queries cover all of those cells.
- **Board harness.** The critical path belongs to this board harness (one AXI
  BRAM controller driving 2 MB of block RAM) and doesn't carry over to other
  platforms.

## 7. Reproduction

Inputs: the routed checkpoint of each build,
`build_<b>/hw/syn/xilinx/vcu118/project_1/project_1.runs/impl_1/design_1_wrapper_routed.dcp`.

Run with Vivado 2023.1 (`unset LD_PRELOAD` first if the shell preloads a
system Tcl):

```
vivado -mode batch -nojournal -source vx_paths.tcl -tclargs <routed.dcp> <out.csv>
```

`vx_paths.tcl`:

```tcl
lassign $argv dcp out
open_checkpoint $dcp
set seq [get_cells -hier -filter {IS_SEQUENTIAL && NAME =~ design_1_i/vortex/*}]
set paths [get_timing_paths -setup -from $seq -to $seq -max_paths 1000 -nworst 1 -unique_pins]
set re {(?i)taint|tenant|chk|checker|scrub|epoch|label|lbl|poison|sec_|g_checker}
set fh [open $out w]
puts $fh "slack,levels,datapath,route,skew,sec_on_path,start,end,first_sec"
foreach p $paths {
  set objs [concat [get_property NAME [get_cells -quiet -of_objects $p]] [get_property NAME [get_nets -quiet -of_objects $p]]]
  set hit ""
  foreach o $objs { if {[regexp $re $o]} { set hit $o; break } }
  puts $fh [join [list [get_property SLACK $p] [get_property LOGIC_LEVELS $p] [get_property DATAPATH_DELAY $p] \
     [get_property DATAPATH_NET_DELAY $p] [get_property SKEW $p] [expr {$hit ne ""}] \
     [get_property STARTPOINT_PIN $p] [get_property ENDPOINT_PIN $p] $hit] ,]
}
close $fh
foreach {tag pat} {checker *chk_inst* label *label*} {
  set c [get_cells -quiet -hier -filter "IS_SEQUENTIAL && NAME =~ design_1_i/vortex/$pat"]
  if {[llength $c] == 0} { puts "$tag: no cells"; continue }
  set pf [get_timing_paths -setup -from $c -max_paths 1]
  set pt [get_timing_paths -setup -to $c -max_paths 1]
  puts "$tag cells=[llength $c] worst_from=[get_property SLACK $pf] worst_to=[get_property SLACK $pt]"
}
```

The fix's registers were queried the same way, in `fix_cells.tcl`, with
the patterns `*chk_inst*seq_r_reg*`, `*chk_inst*refused_r_reg*`,
`*chk_inst*ins_iss_reg*` and `*chk_inst*pend*`. The power estimate is
`report_power` on the routed checkpoint, with no activity file.

The CSVs and the worst-slack outputs of every build, before and after the
fix, are on branch `vcu118-kit` under `hw/syn/xilinx/vcu118/results/timing/`.
