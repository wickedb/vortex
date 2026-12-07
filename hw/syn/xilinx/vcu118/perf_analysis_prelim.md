# VCU118: timing analysis of the memory checker (preliminary)

Does the memory checker change the critical path? This is a preliminary
answer from three VCU118 implementation runs. They have the same RTL, tools,
directives and 100 MHz constraint, and differ only in the checker
configuration. Area is not covered here; see `vcu118_bringup_machine.md`.

## 1. Summary

- **The critical path is the same in all three builds.** It is in the board
  harness, not in Vortex: the CODE block-RAM controller's address register
  driving the 2 MB CODE memory. The path has 0 logic levels and about 99%
  wire delay.
- **No checker logic is on any timing-critical path.** In both checker
  builds, none of the 1,000 worst paths inside Vortex passes through checker
  or cache-label logic. The worst path that touches checker or label logic
  has at least 2.25 ns of slack at 100 MHz, about 4× the design's WNS.
- **The 1 MHz difference (107.0 → 106.0 MHz) is placement on that harness
  path.** The path's RTL is the same in every build, and its wire delay
  varies by about 0.15 ns between builds. That accounts for the whole
  difference.
- **The full build's worse Vortex-internal slack is a placement outlier.**
  Its worst Vortex path is an L3 crossbar → fill-buffer path that exists in
  every build. The enforce build contains all of the full build's RTL plus
  the enforcement logic. In it, the same path has +5.0 ns of slack, and its
  worst Vortex path is the same kind of path as in the plain build.

Suggested wording: *"On the VCU118, adding the memory checker does not change
the design's critical path. The worst path is the same harness path, with
the same logic depth, in builds with and without the checker. No checker
logic appears among the 1,000 worst Vortex paths, and the 1 MHz difference
in estimated Fmax comes from wire delay on a path whose RTL is the same in
all builds."*

The caveats in section 6 limit what can be claimed beyond this, in
particular about Fmax.

## 2. Builds compared

All three builds share the following:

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

Each build was implemented once. The enforce build has every RTL change of
the full build plus more, so it is a second implementation sample of the
checker's effect.

## 3. Whole-design timing

From `timing.rpt` of each build, all clocks:

| | plain | full | enforce |
|---|---|---|---|
| WNS / TNS | +0.656 / 0 ns | +0.569 / 0 ns | +0.559 / 0 ns |
| WHS (hold) | +0.009 ns | +0.009 ns | +0.009 ns |
| Fmax ≈ 1000 / (10 − WNS) | 107.0 MHz | 106.0 MHz | 105.9 MHz |
| Critical path | `code_ctrl` → `code_mem` | `code_ctrl` → `code_mem` | `code_ctrl` → `code_mem` |
| Logic levels | 0 | 0 | 0 |
| Data path (wire) | 9.135 ns (9.054) | 9.283 ns (9.204) | 9.207 ns (9.131) |

The critical path in detail:

- Start: `design_1_i/code_ctrl/…/ADDR_SNG_PORT.bram_addr_int_reg[n]` (or a
  replica of it).
- End: the ADDR pin of one of the 2 MB CODE block RAM's 512 primitives,
  `design_1_i/code_mem/…/ramloop[k]…`.

The register index n and primitive k change between builds, but the path is
the same in kind: one AXI BRAM controller register fans out to the address
pins of every CODE RAM primitive. Logic delay is under 0.1 ns. The path is
in the harness, and the Vortex configuration does not change its RTL.

The wire delays differ by up to 0.15 ns, and that covers the whole WNS
spread (0.097 ns). The spread is also not in configuration order:

- full has 0.087 ns less WNS than plain, but enforce, with more logic, is
  only 0.010 ns worse than full;
- full has the longest wire on this path, not enforce.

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
- taint and tenant signals in the cores, KMU and LSU;
- the cache line-label store (`label_store`) and the label registers.

Separately, the worst setup path into and out of every sequential cell
under `*chk_inst*` and every `*label*` cell was reported.

### Results

| | plain | full | enforce |
|---|---|---|---|
| Worst Vortex path, slack | +1.845 ns | +0.736 ns | +1.450 ns |
| ≈ Fmax of Vortex alone | 122.6 MHz | 107.9 MHz | 117.0 MHz |
| Worst path | L3 bank `reg_cmt` → L3 `data_store` BRAM | L3 `mem_rsp_xbar` `valid_in_r` → L3 bank `fbuf_data_r` | L3 bank `reg_cmt` → L3 `data_store` BRAM |
| Its logic levels, wire | 5, 7.21 ns | 1, 8.73 ns | 5, 7.11 ns |
| Median slack of the 1,000 | 2.68 ns | 1.93 ns | 2.29 ns |
| Checker/label paths among the 1,000 | 6 ¹ | **0** | **0** |
| Worst slack into or out of `chk_inst` | — | +2.255 ns | +3.198 ns |
| Worst slack into or out of label cells | +5.104 ns ¹ | +4.284 ns | +2.961 ns |

¹ The plain build keeps a few label registers (`fbuf_label_r`) that hold
constant values without the checker. The worst of these six paths has
+2.85 ns of slack.

Observations:

1. **The checker is not near the critical path in either checker build.**
   The worst path into or out of any checker or label cell has +2.255 ns
   of slack in full and +2.961 ns in enforce. That is about 4× the
   whole-design WNS, and over 1.5 ns more than the worst Vortex path. On
   its own, the checker logic would meet timing at roughly 129 MHz (full)
   or 142 MHz (enforce).
2. **The full build's worst Vortex path is not checker logic, and is not
   systematic.** It is the L3 memory-response crossbar's `valid_in_r`
   (fanout about 560) into the L3 bank fill buffer. It has 1 LUT level, and
   wire is 98% of its delay. This path has the same slack range as the rest
   only in the full build:

   | Same path: `valid_in_r` → L3 fill buffer | plain | full | enforce |
   |---|---|---|---|
   | Driver location | SLICE_X56Y440 | SLICE_X118Y343 | SLICE_X115Y176 |
   | Fanout | 531 | 564 | 564 |
   | Worst slack into `fbuf_data_r` | +5.927 ns | +0.736 ns | +4.996 ns |

   The enforce build has the full build's RTL on this path, the same fanout
   (564) and the same L3 block-RAM count (546). Yet the path has 4.3 ns more
   slack there. The difference is where the placer put the driver, not
   logic the checker added.
3. **Without the outlier, plain and enforce have the same worst path.** In
   both, it runs from the L3 bank commit-stage pipeline register to an L3
   data-store BRAM write port, with 5 logic levels and about 7.1–7.2 ns of
   wire. The slack differs by 0.4 ns: +1.845 in plain, +1.450 in enforce.
   One sample per build can't tell whether that 0.4 ns is placement noise
   or a small real effect of the larger design (more L3 block RAMs and
   routing demand). Either way the path contains no checker logic and has
   more than twice the whole-design WNS.
4. Vortex's worst path has more slack than the harness path in every build.
   The Vortex number is the margin left before the core would limit the
   clock; it does not set the achieved clock.

## 5. Where the 1 MHz comes from

107.0 → 106.0 MHz (plain → full) is a WNS difference of 0.087 ns on the
harness path in section 3. That path:

- is the same RTL in every build;
- has no logic, so its delay is placement and routing of one register's
  fanout across the CODE block RAMs;
- varies by more than 0.087 ns between builds (9.05–9.20 ns of wire).

So the 1 MHz is fully explained by placement variation on a path that does
not involve Vortex.

The checker could still affect this path indirectly. The full design is
larger, which changes the placer's starting point, and that moves the
harness's placement. That is the same mechanism as placement noise, and one
run per configuration can't separate it from seed-to-seed noise. It is not a
change to the critical path's logic.

## 6. Caveats

- **Not an Fmax measurement.** The runs were constrained at 100 MHz, and
  Vivado stops improving a path once it meets the target. The "≈ Fmax"
  figures above are the slack at 100 MHz converted to a frequency. They are
  not results of runs at higher constraints. For Fmax, use the U250 study
  (`eval/syn`) or rerun these builds at, for example, 125 MHz.
- **One implementation per configuration.** No seeds or placer directives
  were swept. The enforce build acts as a second checker sample, but it is
  not the same RTL as full. Showing the placement argument statistically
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

The same-path figures in section 4 come from
`get_timing_paths -setup -from <valid_in_r cell> -max_paths 1` and
`-to [get_pins …/l3cache/*/g_banks?0?.bank/fbuf_data_r_reg*/D]`. The cell
name is given in observation 2. Use `-filter {NAME == …}`, because the `[0]`
in the name is a glob in `get_cells <name>`.
