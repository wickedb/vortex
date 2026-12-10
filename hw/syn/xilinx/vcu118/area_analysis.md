# VCU118: area of the memory checker, by component

RTL: `rtl-freeze-2026-12-10`, launch-wide taint (off by default). Builds
of 10 Dec 2026. With the option off, the four builds plain, full, enforce
and enforcent have the same configuration data as their
`rtl-freeze-2026-12-09` builds: the bitstreams differ only in the
header's build date. Their numbers below are therefore unchanged. A fifth
build, enforcelt, turns the option on; section 10 gives its cost.
The totals (sections 1 and 3) are from these builds. The breakdowns by
component and mechanism (sections 4–8) are from the builds of
`rtl-freeze-2026-12-08` (8 Dec), which differ from them by at most 202
LUTs per build; section 9 gives the difference. The numbers from
`rtl-freeze-2026-12-04` (builds of 4–8 Dec) are kept as "before the
setup-path fix" rows, and section 8 gives that difference.

Where does the checker's extra area go? This breaks the area difference
between the plain, full and enforce VCU118 builds down by hardware component
and by mechanism. A fourth build, enforcent (enforce without taint),
measures what confinement by taint costs on its own. All numbers are from the post-route hierarchical utilization
reports. Timing is covered in `perf_analysis_prelim.md`, and the totals are
also in `vcu118_bringup_machine.md`.

## 1. Summary

- **Full − plain: +6,904 LUTs (+6.6%), +5,993 FFs (+4.4%), +414 LUTRAM,
  +32 RAMB36, +32 RAMB18, 0 DSP** for Vortex: `Vortex_axi`, which is
  Vortex and its AXI adapter, without the board harness. **Enforce − plain:
  +10,356 LUTs (+9.9%), +6,493 FFs (+4.8%), +446 LUTRAM.** The board's
  Vortex IP also contains the harness control block. Its DCR issuer
  register and the two setup-outcome registers exist only with the checker
  (+204 LUTs), so the IP figures are slightly higher: +6.8% for full and
  +10.1% for enforce (section 3).
- The shares and splits in the rest of this summary are from the 8 Dec
  builds (sections 4–8); the 10 Dec builds move no component by more than
  about 200 LUTs (section 9).
- **About 30% of the extra LUTs are the checker units themselves**
  (+2,100 LUTs). The rest is spread across the memory hierarchy: the
  labeled L2 (+1,886 LUTs), the memory side below L3 (+1,835 LUTs), and the
  sockets (+859 LUTs).
- **The block RAM is fully accounted for.** The 32 RAMB36 are the
  checkers' header stores (16) and the L3's line labels (16). The 32 RAMB18
  are the L2's line labels. No other component adds block RAM.
- **Per-core tenant and taint state is small:** 37 LUTs and 94 FFs for both
  sockets. Taint itself is cheap. What it costs is the wider memory
  attributes it rides on, which show up as flip-flops in every queue and
  crossbar of the hierarchy.
- **Taint, measured: +974 LUTs (+0.9%), +1,233 FFs (+0.9%), +176 LUTRAM,
  no block RAM** (enforce − enforcent, section 7; +871 LUTs and +1,047 FFs
  on 8 Dec, before the IO-aperture refusal, which needs taint). That is
  9% of the enforce build's overhead. It sits where the 8-bit taint field travels:
  the L1s and their memory arbiters (+415 LUTs) and the L2 (+449 LUTs),
  which checks that writes are covered and computes the contributor masks.
  Without taint, the checker with enforcement adds +9,382 LUTs (+9.0%).
- **Enforce − full: +3,452 LUTs (+3.3%), +500 FFs, +32 LUTRAM, no block
  RAM.** About 96% of
  it (+3,308 LUTs) is in the L2, where a denied read must return a poison
  word on two 512-bit response paths in each of the 4 banks. L3 enforcement
  costs only +20 LUTs, because L3 judges only writes, and a denied write
  is dropped through a 1-bit pipeline register.
- **The setup-path fix costs little** (section 8): +27 FFs in checker[0]
  for the per-issuer outcome registers and the installer's issuer field,
  and about +30 LUTs in the harness control block for the two new read-only
  registers. The measured totals move by more (full +254 LUTs, +281 FFs),
  but most of that is Vivado's attribution and placement noise, which the
  plain build, untouched by the fix, also shows (+142 LUTs), plus a copy of
  checker[1]'s staging registers that synthesis no longer merges away.
  No block RAM changes.
- **The IO-aperture fix costs little** (section 9): in enforce, about
  +20 LUTs, +8 LUTRAM and +13 FFs per checker for the refusal, plus about
  +170 FFs in the L3 and L2, likely the request taint bits that the
  checker now reads and synthesis can no longer remove. In full and
  plain, nothing measurable. The counter scrub removes 12 LUTs per core.
- **Launch-wide taint costs +43 LUTs and +17 FFs** (section 10; enforcelt
  − enforce after synthesis): the 17-bit pool in `Vortex` and the stamp
  and launch compare in each socket. That matches the plan's estimate. After
  place and route the difference is +156 LUTs (+0.15%) and −48 FFs, spread
  over the caches by implementation noise. No block RAM.
- **Before the setup-path fix** (`rtl-freeze-2026-12-04`): full − plain was +6,677
  LUTs (+6.4%) and +5,767 FFs (+4.3%); enforce − plain +10,249 LUTs
  (+9.8%); taint (enforce − notaint) +938 LUTs (+0.9%) and +1,043 FFs.
  Every percentage quoted in this summary is the same to within 0.2 points.

Suggested wording: *"On the VCU118, the memory checker with taint and
per-launch tenants adds 6.6% LUTs and 4.4% flip-flops to Vortex, and 32
RAMB36 plus 32 RAMB18 of block RAM for the policy-header stores and the
line labels in L2 and L3. Enforcement (poisoning denied reads, dropping
denied writes) adds another 3.3% LUTs, almost all of it in the L2 read
path. Confinement by taint accounts for 0.9% LUTs and 0.9% flip-flops of
this, and no block RAM."*

All percentages are of plain Vortex. Section 11 lists what limits these numbers. Most important: each build was
implemented once, and logic attributed to a hierarchy can move across a
boundary between builds.

## 2. Builds and source data

The same builds as `perf_analysis_prelim.md` §2: Vivado 2023.1,
`xcvu9p-flga2104-2L-e`, default directives, 100 MHz, the same harness, and
the base configuration of 2 cores, L2 + L3, F disabled.

| Build | Extra configuration |
|---|---|
| plain | none |
| full | `CHECKER_ENABLE`, `CHECKER_TAINT_ENABLE`, `CHECKER_TENANT_FROM_LAUNCH` |
| enforce | full + `CHECKER_ENFORCE=1` |
| enforcent | `CHECKER_ENABLE`, `CHECKER_TENANT_FROM_LAUNCH`, `CHECKER_ENFORCE=1`: enforce without `CHECKER_TAINT_ENABLE` |
| enforcelt | enforce + `CHECKER_LAUNCH_TAINT`: taint pooled across the cores of a launch |

The plain → full step turns on the checker, taint and per-launch tenants
together, and section 5 separates them by mechanism. The enforcent build
removes taint alone from enforce, so enforce − enforcent measures taint
(section 7). It was not run on the board.

All five were built on 10 Dec 2026 at `rtl-freeze-2026-12-10`
(`cd31f8696`, branch `setup-fix`). All meet timing at 100 MHz: WNS +0.404
(plain), +0.382 (full), +0.570 (enforce), +0.364 (enforcent), +0.424 ns
(enforcelt). The first four are also the numbers of their
`rtl-freeze-2026-12-09` builds (`8dd1b53bd`), which have the same
configuration data. The 8 Dec
builds are the same configurations at `rtl-freeze-2026-12-08` (WNS
+0.629, +0.546, +0.444, +0.605 ns); the builds before the setup-path fix
are the same configurations at `rtl-freeze-2026-12-04`, where the
enforce-without-taint build was called notaint.

Source: `utilization_impl.rpt` of each build (`report_utilization
-hierarchical`, post-route), checked in on branch `vcu118-kit` under
`hw/syn/xilinx/vcu118/results/synth/<build>_f6/` (`<build>_f5/` for the
12-09 builds, `<build>_f4/` for the 8 Dec builds, and `<build>/` for the builds before the setup-path fix). Hierarchy rows were
summed per component. The components in section 4 add up to the IP total
within 4 LUTs and 2 FFs, and exactly for LUTRAM and block RAM.

## 3. Totals

**Vortex** is `Vortex_axi`: Vortex and its AXI adapter (`VX_mem_to_axi`).
These are the figures to quote as Vortex.

| | LUTs | LUTRAM | FFs | RAMB36 | RAMB18 | DSP |
|---|---|---|---|---|---|---|
| Vortex, plain | 104,505 | 13,544 | 135,074 | 824 | 106 | 32 |
| Vortex, full | 111,409 | 13,958 | 141,067 | 856 | 138 | 32 |
| Vortex, enforce | 114,861 | 13,990 | 141,567 | 856 | 138 | 32 |
| Vortex, enforcent | 113,887 | 13,814 | 140,334 | 856 | 138 | 32 |
| Vortex, enforcelt | 115,017 | 13,990 | 141,519 | 856 | 138 | 32 |
| Δ full − plain | +6,904 (+6.6%) | +414 (+3.1%) | +5,993 (+4.4%) | +32 (+3.9%) | +32 (+30%) | 0 |
| Δ enforce − plain | +10,356 (+9.9%) | +446 (+3.3%) | +6,493 (+4.8%) | +32 (+3.9%) | +32 (+30%) | 0 |
| Δ enforce − full | +3,452 (+3.3%) | +32 (+0.2%) | +500 (+0.4%) | 0 | 0 | 0 |
| Δ enforcent − plain | +9,382 (+9.0%) | +270 (+2.0%) | +5,260 (+3.9%) | +32 (+3.9%) | +32 (+30%) | 0 |
| Δ enforce − enforcent (taint) | +974 (+0.9%) | +176 (+1.3%) | +1,233 (+0.9%) | 0 | 0 | 0 |
| Δ enforcelt − enforce (launch-wide taint) | +156 (+0.15%) | 0 | −48 (−0.04%) | 0 | 0 | 0 |

Percentages are of plain Vortex, including the last rows. As a share of the
enforcent build, taint is 0.9% of the LUTs.

The 8 Dec builds (`rtl-freeze-2026-12-08`), whose breakdowns sections 4–8
use:

| | LUTs | LUTRAM | FFs | RAMB36 | RAMB18 | DSP |
|---|---|---|---|---|---|---|
| Vortex, plain | 104,707 | 13,544 | 135,037 | 824 | 106 | 32 |
| Vortex, full | 111,496 | 13,958 | 141,079 | 856 | 138 | 32 |
| Vortex, enforce | 114,941 | 13,958 | 141,384 | 856 | 138 | 32 |
| Vortex, enforcent | 114,070 | 13,814 | 140,337 | 856 | 138 | 32 |
| Δ full − plain | +6,789 (+6.5%) | +414 (+3.1%) | +6,042 (+4.5%) | +32 (+3.9%) | +32 (+30%) | 0 |
| Δ enforce − plain | +10,234 (+9.8%) | +414 (+3.1%) | +6,347 (+4.7%) | +32 (+3.9%) | +32 (+30%) | 0 |
| Δ enforce − full | +3,445 (+3.3%) | 0 | +305 (+0.2%) | 0 | 0 | 0 |
| Δ enforcent − plain | +9,363 (+8.9%) | +270 (+2.0%) | +5,300 (+3.9%) | +32 (+3.9%) | +32 (+30%) | 0 |
| Δ enforce − enforcent (taint) | +871 (+0.8%) | +144 (+1.1%) | +1,047 (+0.8%) | 0 | 0 | 0 |

Before the setup-path fix (`rtl-freeze-2026-12-04`), for comparison:

| | LUTs | LUTRAM | FFs |
|---|---|---|---|
| Vortex, plain / full / enforce / notaint | 104,565 / 111,242 / 114,814 / 113,876 | 13,544 / 13,956 / 13,956 / 13,812 | 135,031 / 140,798 / 141,143 / 140,100 |
| Δ full − plain | +6,677 (+6.4%) | +412 (+3.0%) | +5,767 (+4.3%) |
| Δ enforce − plain | +10,249 (+9.8%) | +412 (+3.0%) | +6,112 (+4.5%) |
| Δ enforce − full | +3,572 (+3.2%) | 0 | +345 (+0.2%) |
| Δ enforce − notaint (taint) | +938 (+0.9%) | +144 (+1.1%) | +1,043 (+0.8%) |

Block RAM and DSP are the same in all three rounds.

The board's **Vortex IP** (`vx_vcu118_core`) adds the harness control block
(`vx_vcu118_ctrl`): 190 LUTs and 399 FFs in plain, 394–395 LUTs and 416
FFs with the checker. The control block drives a DCR issuer register that
Vortex uses only when the checker is built in, and reads back the
checker's setup outcomes (`SETUP_SEQ` 0x30, `SETUP_REFUSED` 0x34), which
are zero without it. In plain that logic is optimized away. That +204
LUTs is harness, not Vortex (+176 before the fix, without the two
registers).

| | LUTs | FFs |
|---|---|---|
| Vortex IP, plain / full / enforce / enforcent | 104,694 / 111,802 / 115,256 / 114,280 | 135,476 / 141,485 / 141,987 / 140,754 |
| Δ full − plain | +7,108 (+6.8%) | +6,009 (+4.4%) |
| Δ enforce − plain | +10,562 (+10.1%) | +6,511 (+4.8%) |
| Vortex IP, enforcelt; Δ enforcelt − enforce | 115,409; +153 | 141,937; −50 |
| 8 Dec builds: Δ full − plain, Δ enforce − plain | +6,992 (+6.7%), +10,437 (+9.9%) | +6,057 (+4.5%), +6,362 (+4.7%) |
| before the setup-path fix: Δ full − plain, Δ enforce − plain | +6,854 (+6.5%), +10,425 (+10.0%) | +5,783 (+4.3%), +6,130 (+4.5%) |

The control block is the same size in the 10 Dec builds. Section 4 breaks
down the 8 Dec Vortex IP delta, with the control block as its own row.

The RAMB18 increase is 30% only because the base design uses few RAMB18s.
Measured as the whole XCVU9P, the checker costs 0.6% of the LUTs and
1.5% of the RAMB36s.

## 4. Full − plain, by component (8 Dec builds)

| Component | LUTs | LUTRAM | FFs | RAMB36 | RAMB18 | Share of Δ LUTs |
|---|---|---|---|---|---|---|
| **Checker units** (2, one per memory port) | +2,100 | +40 | +2,884 | +16 | 0 | 30% |
|   checker[0]: DCR control, epoch table, installer, outcomes, store, port check | +1,176 | +20 | +1,785 | +8 | 0 | |
|   checker[1]: store and port check (DCR control mostly removed by synthesis) | +924 | +20 | +1,099 | +8 | 0 | |
| Vortex top-level glue | +98 | +98 | 0 | 0 | 0 | 1% |
| **L2** (labeled, edge level) | +1,886 | +100 | +1,849 | 0 | +32 | 27% |
|   4 banks: tag + label RAM | +1,124 | 0 | +136 | 0 | +32 | |
|   4 banks: rest (label check, pipeline, MSHR) | +385 | +64 | +711 | 0 | 0 | |
|   crossbars, response queues, bypass | +377 | +36 | +1,002 | 0 | 0 | |
| **Memory side below L3** (L3 + AXI adapter) | +1,835 | +52 | +780 | +16 | 0 | 26% |
|   L3, 2 banks: tag + label RAM | +2,520 | +2,048 | +68 | +16 | 0 | |
|   L3, 2 banks: rest | −1,886 | −2,036 | +271 | 0 | 0 | |
|   L3: crossbars, queues, bypass | −924 | +40 | +403 | 0 | 0 | |
|   AXI adapter (`VX_mem_to_axi`) | +2,125 | 0 | +38 | 0 | 0 | |
| **Sockets** (2) | +859 | +124 | +505 | 0 | 0 | 12% |
|   socket glue: tenant, taint, kernel stamp | +37 | 0 | +94 | 0 | 0 | |
|   cores | +33 | −4 | −34 | 0 | 0 | |
|   L1 D-caches | +311 | +96 | +334 | 0 | 0 | |
|   L1 I-caches | +38 | +32 | +51 | 0 | 0 | |
|   L1 memory arbiters | +443 | 0 | +60 | 0 | 0 | |
| KMU + KMU arbiter | +14 | 0 | +24 | 0 | 0 | 0% |
| Harness control block (`vx_vcu118_ctrl`) | +204 | 0 | +17 | 0 | 0 | 3% |
| Residual | −4 | 0 | −2 | 0 | 0 | |
| **Total** | **+6,992** | **+414** | **+6,057** | **+32** | **+32** | |

Before the fix the same table totalled +6,854 LUTs and +5,783 FFs. The
rows that changed by more than a few LUTs or FFs are checker[0] (+1,238
LUTs, +1,765 FFs before), checker[1] (+817, +839), the L3 banks' rest
(−1,943 LUTs) and the control block (+176 LUTs); section 8 explains
them.

Notes on the table:

- **L3 and the AXI adapter are reported together.** In plain, the L3's
  memory-side blocks (bypass, output arbiter, response queues) hold about
  2,000 LUTs more than in full. The AXI adapter's two response stream
  buffers hold about 2,100 LUTs more in full than in plain, with almost no
  change in FFs (+35). The checker passes `rsp_ready` straight through
  (`VX_checker_fault.sv`), so this is not new back-pressure. The likely
  cause is that in plain, Vivado merged the adapter's response muxing into
  the L3 logic it feeds, and the checker, now sitting between them,
  prevents that merge. The two figures offset almost exactly. This was
  inferred from the numbers, not checked in the netlist.
- **The L3 tag RAM moved.** In plain, each L3 bank's 1,024-LUTRAM tag
  array is counted at the bank level. In full, it is counted under
  `cache_tags`, next to the new label RAM. That makes the L3 "tag + label"
  and "rest" rows swing in opposite directions. Together they show the
  real L3 bank cost: +634 LUTs, +12 LUTRAM, +339 FFs, +16 RAMB36 (+577
  LUTs before the fix; the difference is noise, section 8).
- **The harness control block** grows because the DCR issuer register it
  drives, and the two setup-outcome registers it reads, are used only with
  the checker. In plain, Vortex ignores the issuer, the outcomes are
  constant zero, and that logic is optimized away. This is harness, not
  Vortex.

## 5. Full − plain, by mechanism (8 Dec builds)

The same delta, grouped by what the hardware does.

### 5.1 Policy store and control (checker units): +2,100 LUTs, +2,884 FFs, +16 RAMB36

- **Header store, 16 RAMB36.** The checker covers the 32-bit address space
  in 1 MB granules, so there are 4,096 granules. A header is 36 bits:
  `valid`, a 1-bit degenerate tag, and the 34-bit policy label (owners 8,
  perms 3, grantee 3, grant perms 3, confined 1, grant epoch 16). 4,096 × 36
  bits is 4 RAMB36 per copy. Each checker keeps two copies (a lookup port
  and a probe port for the installer), so 2 checkers × 2 × 4 = 16 RAMB36.
  Their LUT cost is only 125.
- **Per-port check: about 820 LUTs and 840 FFs per checker**, which was
  checker[1] as a whole before the fix. checker[1] has only the port
  logic, its store and a small control stub (114 LUTs before the fix).
  At the tag the stub also keeps a 256-FF copy of the staging size
  registers (section 8), so checker[1] is reported at 924 LUTs and 1,099
  FFs. The port logic is the pipeline that holds
  a request while its header is read, the authorization predicate, the
  stack-slice rule, and the fill-label table that attaches the label to
  the response (20 LUTRAM each).
- **DCR control: about +420 LUTs and +930 FFs**, as checker[0] minus
  checker[1] before the fix (+252 LUTs and +686 FFs at the tag, where
  checker[1] keeps the staging size copy). Only checker[0] has it:
  per-issuer staging registers (8 tenants, each with its own base, size,
  owner, perms, shared, grantee, epoch, joint and confined), the per-owner
  epoch table, the 16-entry pending-operation FIFO, the two-pass claim
  installer and, at the tag, the per-issuer outcome registers. The FF
  figure is reliable: before the fix checker[0]'s control hierarchy had
  925 more FFs than checker[1]'s. The LUT split inside checker[0] is not. Its control
  hierarchy is reported at 1,156 LUTs while its port logic is reported at
  only 22, so Vivado has counted part of the port logic under the
  control.

### 5.2 Labeled lines (L2 and L3): +32 RAMB18, +16 RAMB36, about +1,500 LUTs in the banks

Every line in a shared cache stores the 34-bit label it was filled with,
so a hit is judged like a miss.

| Level | Lines | Geometry as implemented | Label RAM | Matches Δ |
|---|---|---|---|---|
| L2 | 1 MB / 128 B = 8,192 | 4 banks × 8 ways × 256 sets | one 256 × 36 RAMB18 per way per bank = 32 RAMB18 | +32 RAMB18 ✓ |
| L3 | 2 MB / 128 B = 16,384 | 2 banks × 8 ways × 1,024 sets | one 1,024 × 36 RAMB36 per way per bank = 16 RAMB36 | +16 RAMB36 ✓ |

The logic around the label RAM is the label read-out and hit-way select,
the predicate at S1, and the contributor mask (taint) at the edge level.
That is +1,124 LUTs (4 L2 banks' `cache_tags`) plus +385 in the rest of the
L2 banks, and about +634 LUTs net in the 2 L3 banks. The L2 is the **edge**
level (`LABEL_EDGE=1`, `VX_cluster.sv`): it judges reads as well as writes,
and computes the taint contribution of every response to the L1s. The L3
judges only writes (`LABEL_EDGE=0` when L2 is present, `Vortex.sv`), so its
logic per bank is smaller.

Label storage scales with the number of lines in L2 and L3 × 34 bits. For
these caches it is 0.8 Mbit (24,576 lines), 3.5% of their 24 Mbit of data.
It occupies more block RAM than that because each way gets its own
36-bit-wide RAM.

### 5.3 Wider memory attributes: most of the remaining FFs

With the checker on, every memory request carries the requesting tenant
(3 bits, where plain has a 1-bit core id), the core (1 bit), an `is_fetch`
bit and, with taint, the requester's taint mask (8 bits) (`mem_bus_attr_t`, `VX_gpu_pkg.sv`).
Below the edge, every response carries a 34-bit label
(`MEM_RSP_ATTR_WIDTH`). Above it, responses carry the 8-bit contributor
mask. Each queue, crossbar and pipeline register on these paths gets
wider:

| Where | Δ FFs |
|---|---|
| L2 crossbars, response queues, bypass | +1,002 |
| L3 crossbars, queues, bypass | +403 |
| L1 D-caches, I-caches, memory arbiters | +445 |
| L2 and L3 bank pipelines (request and response staging) | about +980 |

This is the largest single source of FFs outside the checker units. The
taint field is the part that taint adds, and section 7 measures it. The
per-core taint *register* is small (5.4).

### 5.4 Per-core tenant and taint: +37 LUTs, +94 FFs

`VX_socket.sv`, per core: the tenant register loaded from each launch beat,
the kernel stamp (`ctx_id`) that detects a kernel change, the scrub-boundary
decision (tenant change or a requested clean boundary), and the 8-bit taint
register raised by every L1 response's contributor mask. The KMU's launch
tenant and clean-boundary registers add +14 LUTs and +24 FFs. The scrub
itself reuses the existing L1 flush path, so the cores change by only
+33 LUTs.

### 5.5 Glue and harness: +302 LUTs

Vortex top-level checker wiring (+98 LUTs, +98 LUTRAM: the DCR path that
carries the issuer and the checker's DCR fan-out) and the harness control
block (+204 LUTs; see section 4).

## 6. Enforce − full, by component (8 Dec builds)

| Component | LUTs | FFs | Note |
|---|---|---|---|
| L2 banks (4) | +3,301 | +85 | poison word on the hit and forwarded-fill response paths; denied-write gating |
| L2 other | +7 | +5 | |
| L3 | +20 | +216 | write-drop: the S1 verdict piped to the data array (`g_label_block.reg_deny`) |
| checker[0] | +130 | +3 | poison and drop at the port, in the DCR control hierarchy's LUTs |
| checker[1] | −1 | 0 | |
| everything else | −12 | −4 | |
| **Total** | **+3,445** | **+305** | |

Before the fix: +3,571 LUTs and +347 FFs in all, of which L2 banks +3,359
and L3 +82.

Each L2 bank costs about +825 LUTs. A denied read must deliver
`poison_word` instead of the line's data on two 512-bit paths: the core
response queue (`crsp_queue_data`) and the forwarded-fill response
(`fwd_word_rsp`) in `VX_cache_bank.sv`. Inside the bank the LUTs move between
sub-blocks: the commit register gains +6,123 across the 4 banks, while the
data array and the core response queue lose 2,048 and 1,020 (+6,144,
−2,015 and −1,022 before the fix). Only the
bank total is meaningful. The L3 does not judge reads, so it carries no
poison mux, and dropping a denied write costs a 1-bit pipeline register
per bank.

FFs are almost unchanged and there is no new memory: enforcement is
datapath muxing on top of the full build's verdicts.

## 7. Enforce − enforcent: the cost of taint (8 Dec builds)

Taint (`CHECKER_TAINT_ENABLE`) adds three things to the checker with
enforcement:

- the **8-bit taint field** in every request's attributes
  (`mem_bus_attr_t`, `VX_gpu_pkg.sv`), stamped at the socket and parked
  with each request in every queue and MSHR of the hierarchy;
- in each labeled cache bank, the **coverage check** on writes
  (`chk_covers`) and, at the edge, the **contributor mask**
  (`chk_contrib`) in place of the label on hit and forwarded-fill
  responses (`VX_cache_bank.sv`);
- per core, the **taint register** and the kernel stamp that decides when
  it is inherited (`VX_socket.sv`).

The response attribute keeps its width (34 bits) either way: without
taint it carries the label, with taint the mask in its low 8 bits.

| Component | LUTs | LUTRAM | FFs |
|---|---|---|---|
| **L2** (edge) | +449 | +32 | +646 |
|   4 banks | +311 | +32 | +294 |
|   crossbars, response queues, bypass | +138 | 0 | +352 |
| **Sockets** (2) | +449 | +112 | +418 |
|   socket glue: taint register, kernel stamp | +4 | 0 | +34 |
|   cores | +32 | 0 | 0 |
|   L1 D-caches | +268 | +80 | +290 |
|   L1 I-caches | +32 | +32 | +38 |
|   L1 memory arbiters | +115 | 0 | +56 |
| L3 | −25 | 0 | −17 |
| Checker units | −3 | 0 | −1 |
| KMU, AXI adapter, top-level glue, control block | +6 | 0 | +1 |
| Residual | −5 | 0 | 0 |
| **Total** | **+871** | **+144** | **+1,047** |

Before the fix (enforce − notaint): +938 LUTs, +144 LUTRAM, +1,043 FFs,
with the same split (L2 +504 LUTs, sockets +453). In the 10 Dec builds
taint measures +974 LUTs, +176 LUTRAM and +1,233 FFs: the IO-aperture
refusal (section 9) exists only with taint, so it now counts as taint's
cost.

Taint costs about 1% of Vortex in LUTs and FFs, and no block RAM. Almost
all of it is in the request path above the checkers: the L1s, which queue
the wider requests, and the L2, which queues them, checks coverage and
computes the masks. The taint register itself is 4 LUTs and 34 FFs. The
L3 also checks coverage on writes, but its change is within noise, as
are the checkers' and the KMU's. The total is the measured figure. As
with the other deltas, the split between the L2 and the L1s is
approximate.

This was measured with enforcement on. There is no full build without
taint (enforcement off). Taint's logic does not depend on
`CHECKER_ENFORCE`, so the figure should carry over, within run-to-run
noise. Full − enforcent (−2,574 LUTs, +742 FFs) is not taint's cost: it
also removes enforcement, which outweighs taint. Taint is enforce −
enforcent.

## 8. The setup-path fix

`rtl-freeze-2026-12-08` makes each COMMIT and LEAVE report its outcome to
its issuer (`VX_checker_dcr.sv`): per issuer a 2-bit count of resolved
operations and a refused bit, the issuer carried through the pending FIFO
so the installer knows whose claim it resolved, and two read-only
registers in the harness control block. Same configuration, after − before
(`Vortex_axi`):

| Build | LUTs | LUTRAM | FFs | Block RAM |
|---|---|---|---|---|
| plain (no checker: the fix is not in it) | +142 | 0 | +6 | 0 |
| full | +254 | +2 | +281 | 0 |
| enforce | +127 | +2 | +241 | 0 |
| enforce without taint (enforcent − notaint) | +194 | +2 | +237 | 0 |

By component, full and enforce:

| Component | full LUTs | full FFs | enforce LUTs | enforce FFs |
|---|---|---|---|---|
| checker[0] | −62 | +20 | −58 | +22 |
| checker[1] | +107 | +260 | +109 | +258 |
| L3 banks | +195 | −2 | +136 | −1 |
| L2 | 0 | 0 | −60 | −1 |
| everything else | +14 | +3 | 0 | −37 |
| harness control block (IP only) | +28 | +1 | +30 | +1 |

What the fix itself adds:

- **checker[0]: +27 FFs.** In the enforce netlist: `seq_r` (16 FFs, 8
  issuers × 2 bits), `refused_r` (8) and `ins_iss` (3), less 4 FFs of
  state encoding. Its LUTs fall by about 60, within noise. The issuer
  field adds 3 bits to each pending-FIFO entry; they fit in the FIFO's
  existing distributed RAM.
- **Control block: about +30 LUTs, +1 FF.** The read-back of `SETUP_SEQ`
  and `SETUP_REFUSED` in the register read mux.

What it does not add, but moved:

- **checker[1]: +258 FFs, about +108 LUTs.** All of the FFs are one copy of
  the staging size registers (`stg_size`, 8 × 32 bits) in checker[1]'s
  control stub, which the netlist before the fix did not have. Every
  checker sees the same DCR writes, so its staging registers are copies of
  checker[0]'s; Vivado synthesis removes equivalent registers by default,
  and before the fix it had removed this copy. That is the likely
  explanation; it was not traced in synthesis. checker[1]'s own outcome
  registers are unused and are removed, as before.
- **L3 banks: +136 to +195 LUTs.** The plain build, which has no checker
  and no fix, shows the same +138 LUTs in its L3 banks, so this is
  implementation noise, not the fix.

The fix adds no block RAM and no DSP, and leaves every percentage in
section 1 within 0.2 points of its value before the fix.

## 9. The IO-aperture fix and the counter scrub

`rtl-freeze-2026-12-09` adds two changes. The checker refuses a write to
the IO aperture (console, exit status) from a core whose taint is not
empty, and drops it like any denied write (`VX_mem_checker.sv`, new input
`req_taint`). The scrub at a kernel change also clears MCYCLE and
MINSTRET (`VX_scheduler.sv`). Same configuration, 10 Dec − 8 Dec
(`Vortex_axi`):

| Build | LUTs | LUTRAM | FFs | Block RAM |
|---|---|---|---|---|
| plain (neither change applies except the scrub) | −202 | 0 | +37 | 0 |
| full | −87 | 0 | −12 | 0 |
| enforce | −80 | +32 | +183 | 0 |
| enforcent (no taint: the refusal is tied off) | −183 | 0 | −3 | 0 |

By component, enforce:

| Component | LUTs | LUTRAM | FFs |
|---|---|---|---|
| checker[0] | +23 | +8 | +18 |
| checker[1] | +17 | +8 | +9 |
| L3 | +55 | +16 | +115 |
| cluster (sockets and L2) | −146 | 0 | +45 |
| AXI adapter | −31 | 0 | −4 |
| everything else | +2 | 0 | 0 |

What the fix adds:

- **The refusal: about +20 LUTs, +8 LUTRAM and +13 FFs per checker**, in
  enforce only. The 10 Dec netlist reports it as each checker's
  `fault_unit`, which the 8 Dec netlist had merged into its parent.
  In full the checker only reports, a refused IO write is still
  forwarded, and the checkers change by less than 10 LUTs.
- **Taint carried to the checker: about +170 FFs**, in enforce only: +115
  FFs and +16 LUTRAM in the L3 (bypass, output arbiter and bank queues),
  +55 FFs in the L2's commit registers. Before the fix nothing below the
  L1s read the request's taint bits, so synthesis could remove them on the
  way down. Now the checker reads them. This is inferred from where the
  FFs appear; it was not traced in the netlist.
- **The counter scrub: −12 LUTs per core** in every build, in the
  scheduler.

The rest is implementation noise: the plain build, which neither change
touches beyond the scrub, moves by −202 LUTs, mostly in the cluster. No
block RAM or DSP changes. Every percentage in section 1 moves by at most
0.2 points from the 8 Dec builds.

## 10. Launch-wide taint (enforcelt − enforce)

`rtl-freeze-2026-12-10` adds launch-wide taint behind
`VX_CFG_CHECKER_LAUNCH_TAINT` (`docs/proposals/launch_wide_taint_plan.md`).
`Vortex` pools the taint of the sockets running the current launch into one
register and returns it; each socket stamps it on its requests and absorbs
it into its own taint. The enforcelt build is enforce with the option on.

| | LUTs | LUTRAM | FFs | Block RAM |
|---|---|---|---|---|
| After synthesis (`utilization_synth.rpt`) | +43 | 0 | +17 | 0 |
| After place and route (`utilization_impl.rpt`) | +156 | 0 | −48 | 0 |

After synthesis the difference is exactly the new logic:

| Component | LUTs | FFs |
|---|---|---|
| `Vortex` itself: `lt_r` (8), `lt_ctx_r` (8), `lt_ctx_valid_r` (1) | 0 | +17 |
| socket 0: stamp OR and launch compare | +16 | 0 |
| socket 1 | +20 | 0 |
| KMU | +5 | 0 |

That matches the plan's estimate of about 16–17 FFs and 25–50 LUTs. After
place and route the 17 FFs and the socket LUTs are still there, but the
totals move by +156 LUTs and −48 FFs, spread over the L2 (+60 LUTs, −51
FFs), the L3 (+21, −9) and socket 1's D-cache (+45 LUTs). That is the
same kind of implementation noise section 9 shows for plain: the RTL of
those caches does not change with the option. Launch-wide taint is 0.15%
of Vortex's LUTs and adds no block RAM, LUTRAM or DSP.

## 11. Caveats

- **One implementation per build.** Vivado's placement and optimization
  vary between runs. Differences of a few hundred LUTs in any one
  component are within that noise. The cores' +31 LUTs and the KMU's +14
  are effectively zero.
- **Hierarchical attribution is not exact.** Vivado optimizes across
  hierarchy boundaries and combines LUTs across them (the report itself
  warns about this), so a component's row can gain or lose logic that
  belongs to a neighbor. This is visible in L3 versus the AXI adapter
  (section 4) and inside the L2 banks under enforce (section 6). Totals and
  block RAM are reliable. Small component rows are approximate.
- **Taint is measured with enforcement only.** Section 7 measures it as
  enforce − enforcent. Per-launch tenants are still not measured apart from
  the checker. Section 5 attributes them by mechanism from the RTL.
- **FPGA area, not silicon.** LUTs, FFs and block RAM on an UltraScale+
  part. They do not translate directly to ASIC gate counts. The Yosys
  flow (`ci/asic_gate.py`) is the place for that.
- **Configuration dependence.** Label RAM scales with L2 + L3 lines. The
  header store scales with address space / granule size
  (`CHECKER_BUF_LOG2=20`, or a fixed size with `CHECKER_HEADER_ENTRIES`).
  DCR staging scales with the number of tenants (8 here). The checker
  units scale with L3 memory ports (2 here). Other configurations will
  give different shares.
- **Harness.** The board harness (SmartConnect, block-RAM windows,
  JTAG-to-AXI) is the same in all builds and is not included. Only the
  control block's +204 LUTs come from the checker, and they are counted
  separately.
