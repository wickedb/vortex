# VCU118: timing analysis of the memory checker (preliminary)

RTL: `rtl-freeze-2026-12-10`, launch-wide taint (off by default). Builds
of 10 Dec 2026. With the option off, the plain, full, enforce and
enforcent builds have the same configuration data as their
`rtl-freeze-2026-12-09` builds (the bitstreams differ only in the header's
build date), so their timing is unchanged and the tables below hold for
both tags. A fifth build, enforcelt, turns launch-wide taint on (section
4, "Launch-wide taint"). The results of `rtl-freeze-2026-12-08` are kept
as "8 Dec" rows; earlier numbers are in this file's git history.

Does the memory checker change the critical path? This is a preliminary
answer from four VCU118 implementation runs. They have the same RTL, tools,
directives and 100 MHz constraint, and differ only in the checker
configuration. Area is not covered here; see `area_analysis.md`.

## 1. Summary

- **The critical path is the same in all four builds.** It is in the board
  harness, not in Vortex: the CODE block-RAM controller's address register
  driving the 2 MB CODE memory. The path has 0 logic levels and about 99%
  wire delay. This is unchanged from the 8 Dec builds.
- **No checker logic is on any timing-critical path.** The worst path
  through any checker or cache-label logic has at least +2.05 ns of slack at
  100 MHz, four to six times the design's WNS. The registers of the 8 Dec fix
  (per-issuer outcome registers, installer's issuer field) have at least
  +4.36 ns.
- **The 2 MHz spread (103.8 → 106.0 MHz) is placement on that harness
  path.** The path's RTL is the same in every build, and the spread is not
  in configuration order: this time enforce, the largest checker build, has
  the most slack, and plain is second.
- **Launch-wide taint is not near the critical path either.** In
  enforcelt the whole-design worst path is still in the harness (+0.424 ns,
  104.4 MHz); the pool and the socket taint registers have at least
  +3.46 ns, and none of them is among the 1,000 worst Vortex paths.
- **Vortex's own worst path has +1.21 to +1.60 ns in every build, and is
  never checker logic.** The 0.84–0.86 ns outliers of the 8 Dec enforce and
  enforcent builds are gone, which again points to placement, not to the
  checker.

Suggested wording: *"On the VCU118, adding the memory checker does not change
the design's critical path. The worst path is the same harness path, with
the same logic depth, in builds with and without the checker. No checker
logic is near the critical path (at least 2 ns of slack at 100 MHz), and
the up to 2 MHz difference in estimated Fmax comes from wire delay on a
path whose RTL is the same in all builds."*

The caveats in section 6 limit what can be claimed beyond this, in
particular about Fmax.

## 2. Builds compared

All four builds share the following:

- RTL `rtl-freeze-2026-12-10` (`cd31f8696`, branch `setup-fix`); for the
  first four builds, equally `rtl-freeze-2026-12-09` (`8dd1b53bd`).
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
| enforcelt | enforce + `CHECKER_LAUNCH_TAINT` | as enforce, with each write judged against the whole launch's taint |

Each build was implemented once. The enforce build has every RTL change of
the full build plus more, and enforcent has all of enforce's except taint,
so they are further implementation samples of the checker's effect.

Relative to the 8 Dec builds, the RTL adds two changes: a tainted core may
not write the IO aperture (`VX_mem_checker.sv`), and the scrub clears
MCYCLE/MINSTRET (`VX_scheduler.sv`). Both are small (see `area_analysis.md`
§9).

## 3. Whole-design timing

From `timing.rpt` of each build, all clocks:

| | plain | full | enforce | enforcent |
|---|---|---|---|---|
| WNS / TNS | +0.404 / 0 ns | +0.382 / 0 ns | +0.570 / 0 ns | +0.364 / 0 ns |
| WHS (hold) | +0.009 ns | +0.009 ns | +0.010 ns | +0.010 ns |
| Fmax ≈ 1000 / (10 − WNS) | 104.2 MHz | 104.0 MHz | 106.0 MHz | 103.8 MHz |
| Critical path | `code_ctrl` → `code_mem` | `code_ctrl` → `code_mem` | `code_ctrl` → `code_mem` | `code_ctrl` → `code_mem` |
| Logic levels | 0 | 0 | 0 | 0 |
| Data path (wire) | 9.411 ns (9.332) | 9.394 ns (9.314) | 9.233 ns (9.154) | 9.155 ns (9.076) |

enforcelt: WNS +0.424 / 0 ns, WHS +0.009 ns, Fmax ≈ 104.4 MHz. Its
critical path is another harness path: the LOW block-RAM window's output
mux register (`low_mem` `sel_pipe`) into the LOW controller's AXI read
data (`low_ctrl` `axi_rdata_int`), 2 LUT levels, 9.551 ns data path
(9.299 ns wire). It is the same RTL in every build, and none of it is
Vortex.

8 Dec: WNS +0.629 (plain), +0.546 (full), +0.444 (enforce), +0.605 ns
(enforcent), the same critical path, data path 8.687, 8.754, 9.273 and
8.384 ns.

The critical path in detail:

- Start: `design_1_i/code_ctrl/…/ADDR_SNG_PORT.bram_addr_int_reg[n]` (or a
  replica of it).
- End: the ADDR pin of one of the 2 MB CODE block RAM's 512 primitives,
  `design_1_i/code_mem/…/ramloop[k]…`.

The register index n and primitive k change between builds, but the path is
the same in kind: one AXI BRAM controller register fans out to the address
pins of every CODE RAM primitive. Logic delay is under 0.1 ns. The path is
in the harness, and the Vortex configuration does not change its RTL.

WNS also includes the clock skew to the particular RAM primitive, so it
does not track the data-path delay exactly (enforcent has the shortest data
path and the least slack). The WNS spread (0.206 ns) is not in
configuration order, and the order differs from the 8 Dec builds:

- 8 Dec: plain > enforcent > full > enforce;
- now: enforce > plain > full > enforcent.

Every build lost 0.16–0.24 ns on this path relative to 8 Dec except
enforce, which gained 0.13 ns, with the same harness RTL and a small change to the
checker.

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
- the cache line-label store (`label_store`), the label registers, and the
  cache banks' stack check (`chk_stack_allow`).

Separately, the worst setup path into and out of every sequential cell
under `*chk_inst*` and every `*label*` cell was reported, and, in full and
enforce, into and out of the registers of the 8 Dec fix (`seq_r`,
`refused_r`, `ins_iss`) and the pending FIFO.

### Results

| | plain | full | enforce | enforcent |
|---|---|---|---|---|
| Worst Vortex path, slack | +1.358 ns | +1.599 ns | +1.207 ns | +1.393 ns |
| ≈ Fmax of Vortex alone | 115.7 MHz | 119.0 MHz | 113.7 MHz | 116.2 MHz |
| Worst path | L2 bank 2 `mem_req_queue` `raddr_r` → its `data_out_r` | L3 bank 0 `reg_dat` → L3 `data_store` BRAM address | L2 bypass `core_bus_nc_switch` response arbiter `valid_in_r` → L2 bank 2 `core_rsp_queue` `data_out_r` (CE) | L2 bank 0 `core_rsp_queue` `valid_in_r` → its `data_out_r` |
| Its logic levels, wire | 2, 8.23 ns | 1, 7.94 ns | 5, 7.76 ns | 1, 8.25 ns |
| Median slack of the 1,000 | 2.51 ns | 2.72 ns | 2.05 ns | 2.27 ns |
| Checker/label paths among the 1,000 | 2 ¹ | 248 ² | 5 ³ | 180 ⁴ |
| Their slack | +2.627 to +2.668 ns | +2.243 to +2.902 ns | +2.186 to +2.281 ns | +2.053 to +2.475 ns |
| Worst slack into or out of `chk_inst` | — | +2.243 ns | +2.662 ns | +3.037 ns |
| Worst slack into or out of label cells | +3.286 ns ⁵ | +3.332 ns | +2.654 ns | +2.053 ns |
| Worst slack into or out of the 8 Dec fix's registers ⁶ | — | +4.36 ns | +4.67 ns | not run |

¹ From the L2 bank 3 `fbuf_label_r`, which the plain build keeps as
constants (note 5), to stream-buffer `valid_in_r` replicas.

² 229 run from the checker's pending-FIFO state (`pending_size`) to the
check stage's `s1_data`: the stall while a claim is pending (+2.243 ns at
worst; +2.323 ns on 8 Dec, when 63 of them made the list). 11 run from
the DCR request issuer into the checker's `epoch_r`; 8 are in the L2 cache.

³ All 5 go through the stack check (`chk_stack_allow`) of the L2 bank 2
MSHR store into a stream buffer.

⁴ All 180 start at one register, L2 bank 1's `fbuf_label_r[0]`, and fan
out into the same bank's `core_rsp_queue` output word.

⁵ The plain build keeps a few label registers (`fbuf_label_r`) that hold
constant values without the checker.

⁶ `seq_r`, `refused_r` and `ins_iss`: worst into `refused_r` in full
(+4.361 ns) and into `seq_r` in enforce (+4.669 ns). The pending FIFO's
worst is +2.243 ns in full and +3.103 ns in enforce: the stall path of
note 2.

### Launch-wide taint (enforcelt)

The same queries on the enforcelt build, plus the worst setup slack from
and to the new registers (`lt_cells.tcl`): the pool in `Vortex` (`lt_r`,
`lt_ctx_r`, `lt_ctx_valid_r`) and each socket's `taint_r`, which now
absorbs the pool.

| | enforce | enforcelt |
|---|---|---|
| Worst Vortex path, slack | +1.207 ns | +1.347 ns |
| Worst path | L2 bypass response arbiter → L2 bank 2 `core_rsp_queue` (5 levels) | L3 bank 0 `reg_dat` → L3 `data_store` BRAM address (1 level, 8.26 ns wire) |
| Median slack of the 1,000 | 2.05 ns | 2.28 ns |
| Checker/label/taint paths among the 1,000 | 5 | **0** |
| Worst slack into or out of `chk_inst` | +2.662 ns | +2.643 ns |
| Worst slack into or out of label cells | +2.654 ns | +2.576 ns |
| `lt_r` (8 FFs), from / to | — | +5.511 / +4.895 ns |
| `lt_ctx_r` (8 FFs), from / to | — | +3.462 / +7.576 ns |
| `lt_ctx_valid_r`, from / to | — | +3.735 / +7.577 ns |
| socket 0 `taint_r`, from / to | +7.529 / +4.046 ns | +5.806 / +4.935 ns |
| socket 1 `taint_r`, from / to | +7.495 / +4.091 ns | +5.802 / +4.887 ns |
| The 8 Dec fix's registers, worst | +4.669 ns | +5.710 ns |

The worst launch-taint path starts at `lt_ctx_r` (+3.46 ns): the launch
compare that decides which sockets belong to the current launch. The pool
itself and the stamp into each socket have at least +4.89 ns. The plan's
expectation, no new logic level on a critical path and Fmax unchanged,
holds: the WNS difference to enforce (−0.146 ns) is on a harness path with
no Vortex logic, the same placement variation as section 5.

8 Dec:

| | plain | full | enforce | enforcent |
|---|---|---|---|---|
| Worst Vortex path, slack | +2.091 ns | +1.594 ns | +0.838 ns | +0.864 ns |
| Worst path | L2 bank MSHR `dequeue_id_r` → L2 bank `reg_s0` | L2 bank `core_rsp_queue` `valid_in_r` → its `data_out_r` | L3 bypass `core_bus_nc_switch` response arbiter `valid_in_r` → its `data_out_r` | socket 0 `sc_state` → L2 bypass `mem_bus_out_arb` `data_out_r` |
| Median slack of the 1,000 | 2.94 ns | 2.35 ns | 2.60 ns | 1.97 ns |
| Checker/label paths among the 1,000 | 0 | 63 | 0 | 1 |
| Worst slack into or out of `chk_inst` | — | +2.323 ns | +3.113 ns | +2.475 ns |
| Worst slack into or out of label cells | +5.101 ns | +2.700 ns | +2.951 ns | +3.219 ns |
| Worst slack into or out of the fix's registers | — | +2.89 ns | +5.74 ns | not run |

Observations:

1. **The checker is not near the critical path in any checker build.**
   The worst path through any checker or label logic has at least +2.053
   ns of slack (enforcent, the L2 fill-buffer label), four to six times the
   whole-design WNS and at least 0.6 ns more than the worst Vortex path
   of the same build. On its own, the checker logic would meet timing at roughly
   125 MHz.
2. **The new fixes add nothing near the critical path.** The IO-aperture
   refusal lives in the checker (`chk_inst`, at least +2.66 ns in
   enforce) and the scrub in the scheduler (no scrub-named path among any
   build's 1,000). The 8 Dec fix's registers have +4.36 ns or more, up
   from +2.89 ns.
3. **The number of checker paths in the list tracks the list, not the
   checker.** Full and enforcent have 248 and 180 such paths because their
   1,000th path has +2.90 and +2.48 ns of slack; each group comes from a
   single source register (notes 2 and 4) and is no worse than on 8 Dec
   (full: +2.243 now, +2.323 then).
4. **The worst Vortex path moves between builds and runs.** It is a
   stream-buffer or queue path in the L2 or L3 in every build, 1–5 levels
   and over 90% wire. The 8 Dec outliers in enforce and enforcent (+0.84
   and +0.86 ns) are gone in the same configurations (+1.21 and +1.39 ns).
5. Vortex's worst path has more slack than the harness path in every build.
   The Vortex number is the margin left before the core would limit the
   clock; it does not set the achieved clock.

## 5. Where the 2 MHz comes from

103.8 → 106.0 MHz (enforcent → enforce) is a WNS difference of 0.206 ns on
the harness path in section 3. That path:

- is the same RTL in every build;
- has no logic, so its delay is placement and routing of one register's
  fanout across the CODE block RAMs;
- varies by more than 0.206 ns between builds (9.16–9.41 ns of data path
  now, 8.38–9.27 ns on 8 Dec).

So the spread is fully explained by placement variation on a path that
does not involve Vortex. Across the two rounds, enforce went from the
least slack (8 Dec) to the most (now) after an RTL change of about 20 LUTs
per checker.

The checker could still affect this path indirectly. The checker designs
are larger, which changes the placer's starting point, and that moves the
harness's placement. That is the same mechanism as placement noise, and one
run per configuration can't separate it from seed-to-seed noise. It is not a
change to the critical path's logic.

### Power (vectorless estimate)

`report_power` on the routed checkpoints of plain, enforce and enforcelt, with
Vivado's default activity (no simulation or board activity file). This is
the tool's estimate, not a measurement:

| | plain | enforce | enforcelt |
|---|---|---|---|
| Total on-chip | 5.610 W | 5.385 W | 5.344 W |
| Dynamic / device static | 3.082 / 2.528 W | 2.860 / 2.525 W | 2.820 / 2.525 W |
| Vortex IP (`vortex`) | 2.071 W | 1.861 W | 1.814 W |
| Confidence level | Medium | Medium | Medium |

8 Dec: 5.646 W (plain) and 5.406 W (enforce) total; Vortex 2.071 and
1.848 W.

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
`*chk_inst*ins_iss_reg*` and `*chk_inst*pend*`, and launch-wide taint's
in `lt_cells.tcl`, with `*/lt_r_reg*`, `*/lt_ctx_r_reg*`,
`*/lt_ctx_valid_r_reg*` and `*socket/taint_r_reg*` grouped by socket. The power estimate is
`report_power` on the routed checkpoint, with no activity file.

The CSVs and the worst-slack outputs of every build, of this round
(`*_f5`) and the earlier ones, are on branch `vcu118-kit` under `hw/syn/xilinx/vcu118/results/timing/`.
