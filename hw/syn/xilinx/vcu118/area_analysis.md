# VCU118: area of the memory checker, by component

Where does the checker's extra area go? This breaks the area difference
between the plain, full and enforce VCU118 builds down by hardware component
and by mechanism. A fourth build, enforce without taint, measures what
confinement by taint costs on its own. All numbers are from the post-route hierarchical utilization
reports. Timing is covered in `perf_analysis_prelim.md`, and the totals are
also in `vcu118_bringup_machine.md`.

## 1. Summary

- **Full − plain: +6,677 LUTs (+6.4%), +5,767 FFs (+4.3%), +412 LUTRAM,
  +32 RAMB36, +32 RAMB18, 0 DSP** for Vortex: `Vortex_axi`, which is
  Vortex and its AXI adapter, without the board harness. **Enforce − plain:
  +10,249 LUTs (+9.8%).** The board's Vortex IP also contains the harness
  control block. Its DCR issuer register exists only with the checker
  (+176 LUTs), so the IP figures are slightly higher: +6.5% for full and
  +10.0% for enforce (section 3).
- **About 30% of the extra LUTs are the checker units themselves**
  (+2,055 LUTs). The rest is spread across the memory hierarchy: the
  labeled L2 (+1,888 LUTs), the memory side below L3 (+1,775 LUTs), and the
  sockets (+851 LUTs).
- **The block RAM is fully accounted for.** The 32 RAMB36 are the
  checkers' header stores (16) and the L3's line labels (16). The 32 RAMB18
  are the L2's line labels. No other component adds block RAM.
- **Per-core tenant and taint state is small:** 37 LUTs and 94 FFs for both
  sockets. Taint itself is cheap. What it costs is the wider memory
  attributes it rides on, which show up as flip-flops in every queue and
  crossbar of the hierarchy.
- **Taint, measured: +938 LUTs (+0.9%), +1,043 FFs (+0.8%), +144 LUTRAM,
  no block RAM** (enforce − notaint, section 7). That is 9% of the
  enforce build's overhead. It sits where the 8-bit taint field travels:
  the L1s and their memory arbiters (+453 LUTs) and the L2 (+504 LUTs),
  which checks that writes are covered and computes the contributor masks.
  Without taint, the checker with enforcement adds +9,311 LUTs (+8.9%).
- **Enforce − full: +3,572 LUTs (+3.2%), +345 FFs, no memory.** About 94% of
  it (+3,368 LUTs) is in the L2, where a denied read must return a poison
  word on two 512-bit response paths in each of the 4 banks. L3 enforcement
  costs only +82 LUTs, because L3 judges only writes, and a denied write
  is dropped through a 1-bit pipeline register.

Suggested wording: *"On the VCU118, the memory checker with taint and
per-launch tenants adds 6.4% LUTs and 4.3% flip-flops to Vortex, and 32
RAMB36 plus 32 RAMB18 of block RAM for the policy-header stores and the
line labels in L2 and L3. Enforcement (poisoning denied reads, dropping
denied writes) adds another 3.2% LUTs, almost all of it in the L2 read
path. Confinement by taint accounts for 0.9% LUTs and 0.8% flip-flops of
this, and no block RAM."*

All percentages are of plain Vortex. Section 8 lists what limits these numbers. Most important: each build was
implemented once, and logic attributed to a hierarchy can move across a
boundary between builds.

## 2. Builds and source data

The same three builds as `perf_analysis_prelim.md` §2: Vivado 2023.1,
`xcvu9p-flga2104-2L-e`, default directives, 100 MHz, the same harness, and
the base configuration of 2 cores, L2 + L3, F disabled.

| Build | Extra configuration |
|---|---|
| plain | none |
| full | `CHECKER_ENABLE`, `CHECKER_TAINT_ENABLE`, `CHECKER_TENANT_FROM_LAUNCH` |
| enforce | full + `CHECKER_ENFORCE=1` |
| notaint | `CHECKER_ENABLE`, `CHECKER_TENANT_FROM_LAUNCH`, `CHECKER_ENFORCE=1`: enforce without `CHECKER_TAINT_ENABLE` |

The plain → full step turns on the checker, taint and per-launch tenants
together, and section 5 separates them by mechanism. The notaint build
removes taint alone from enforce, so enforce − notaint measures taint
(section 7). It was implemented on 8 Dec 2026 with the same inputs as
enforce, and meets timing (WNS +0.479 ns). It was not run on the board.

Source: `utilization_impl.rpt` in each `build_{plain,full,enforce,notaint}/hw/syn/xilinx/vcu118/`
(`report_utilization -hierarchical`, post-route). Hierarchy rows were
summed per component. The components in section 4 add up to the IP total
within 1 LUT, and exactly for FFs, LUTRAM and block RAM.

## 3. Totals

**Vortex** is `Vortex_axi`: Vortex and its AXI adapter (`VX_mem_to_axi`).
These are the figures to quote as Vortex.

| | LUTs | LUTRAM | FFs | RAMB36 | RAMB18 | DSP |
|---|---|---|---|---|---|---|
| Vortex, plain | 104,565 | 13,544 | 135,031 | 824 | 106 | 32 |
| Vortex, full | 111,242 | 13,956 | 140,798 | 856 | 138 | 32 |
| Vortex, enforce | 114,814 | 13,956 | 141,143 | 856 | 138 | 32 |
| Vortex, notaint | 113,876 | 13,812 | 140,100 | 856 | 138 | 32 |
| Δ full − plain | +6,677 (+6.4%) | +412 (+3.0%) | +5,767 (+4.3%) | +32 (+3.9%) | +32 (+30%) | 0 |
| Δ enforce − plain | +10,249 (+9.8%) | +412 (+3.0%) | +6,112 (+4.5%) | +32 (+3.9%) | +32 (+30%) | 0 |
| Δ enforce − full | +3,572 (+3.2%) | 0 | +345 (+0.2%) | 0 | 0 | 0 |
| Δ notaint − plain | +9,311 (+8.9%) | +268 (+2.0%) | +5,069 (+3.8%) | +32 (+3.9%) | +32 (+30%) | 0 |
| Δ enforce − notaint (taint) | +938 (+0.9%) | +144 (+1.1%) | +1,043 (+0.8%) | 0 | 0 | 0 |

Percentages are of plain Vortex, including the last row. As a share of the
notaint build, taint is 0.8% of the LUTs.

The board's **Vortex IP** (`vx_vcu118_core`) adds the harness control block
(`vx_vcu118_ctrl`): 190 LUTs and 399 FFs in plain, 366 LUTs and 415 FFs
with the checker. The control block drives a DCR issuer register that
Vortex uses only when the checker is built in, so in plain that logic is
optimized away. That +176 LUTs is harness, not Vortex.

| | LUTs | FFs |
|---|---|---|
| Vortex IP, plain / full / enforce / notaint | 104,754 / 111,608 / 115,179 / 114,241 | 135,432 / 141,215 / 141,562 / 140,519 |
| Δ full − plain | +6,854 (+6.5%) | +5,783 (+4.3%) |
| Δ enforce − plain | +10,425 (+10.0%) | +6,130 (+4.5%) |

Section 4 breaks down the Vortex IP delta, with the control block as its
own row.

The RAMB18 increase is 30% only because the base design uses few RAMB18s.
Measured as the whole XCVU9P, the checker costs 0.6% of the LUTs and
1.5% of the RAMB36s.

## 4. Full − plain, by component

| Component | LUTs | LUTRAM | FFs | RAMB36 | RAMB18 | Share of Δ LUTs |
|---|---|---|---|---|---|---|
| **Checker units** (2, one per memory port) | +2,055 | +40 | +2,604 | +16 | 0 | 30% |
|   checker[0]: DCR control, epoch table, installer, store, port check | +1,238 | +20 | +1,765 | +8 | 0 | |
|   checker[1]: store and port check (no DCR control) | +817 | +20 | +839 | +8 | 0 | |
| Vortex top-level glue | +96 | +96 | 0 | 0 | 0 | 1% |
| **L2** (labeled, edge level) | +1,888 | +100 | +1,851 | 0 | +32 | 28% |
|   4 banks: tag + label RAM | +1,124 | 0 | +136 | 0 | +32 | |
|   4 banks: rest (label check, pipeline, MSHR) | +387 | +64 | +711 | 0 | 0 | |
|   crossbars, response queues, bypass | +377 | +36 | +1,004 | 0 | 0 | |
| **Memory side below L3** (L3 + AXI adapter) | +1,775 | +52 | +781 | +16 | 0 | 26% |
|   L3, 2 banks: tag + label RAM | +2,520 | +2,048 | +68 | +16 | 0 | |
|   L3, 2 banks: rest | −1,943 | −2,036 | +273 | 0 | 0 | |
|   L3: crossbars, queues, bypass | −925 | +40 | +405 | 0 | 0 | |
|   AXI adapter (`VX_mem_to_axi`) | +2,123 | 0 | +35 | 0 | 0 | |
| **Sockets** (2) | +851 | +124 | +507 | 0 | 0 | 12% |
|   socket glue: tenant, taint, kernel stamp | +37 | 0 | +94 | 0 | 0 | |
|   cores | +31 | −4 | −32 | 0 | 0 | |
|   L1 D-caches | +310 | +96 | +334 | 0 | 0 | |
|   L1 I-caches | +34 | +32 | +51 | 0 | 0 | |
|   L1 memory arbiters | +444 | 0 | +60 | 0 | 0 | |
| KMU + KMU arbiter | +14 | 0 | +24 | 0 | 0 | 0% |
| Harness control block (`vx_vcu118_ctrl`) | +176 | 0 | +16 | 0 | 0 | 3% |
| Residual | −1 | 0 | 0 | 0 | 0 | |
| **Total** | **+6,854** | **+412** | **+5,783** | **+32** | **+32** | |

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
  real L3 bank cost: +577 LUTs, +12 LUTRAM, +341 FFs, +16 RAMB36.
- **The harness control block** grows because the DCR issuer register it
  drives is used only with the checker. In plain, Vortex ignores the
  issuer and that logic is optimized away. This is harness, not Vortex.

## 5. Full − plain, by mechanism

The same delta, grouped by what the hardware does.

### 5.1 Policy store and control (checker units): +2,055 LUTs, +2,604 FFs, +16 RAMB36

- **Header store, 16 RAMB36.** The checker covers the 32-bit address space
  in 1 MB granules, so there are 4,096 granules. A header is 36 bits:
  `valid`, a 1-bit degenerate tag, and the 34-bit policy label (owners 8,
  perms 3, grantee 3, grant perms 3, confined 1, grant epoch 16). 4,096 × 36
  bits is 4 RAMB36 per copy. Each checker keeps two copies (a lookup port
  and a probe port for the installer), so 2 checkers × 2 × 4 = 16 RAMB36.
  Their LUT cost is only 129.
- **Per-port check: about 820 LUTs and 840 FFs per checker**, which is
  checker[1] as a whole. checker[1] has only the port logic, its store and
  a small control stub (114 LUTs). The port logic is the pipeline that holds
  a request while its header is read, the authorization predicate, the
  stack-slice rule, and the fill-label table that attaches the label to
  the response (20 LUTRAM each).
- **DCR control: about +420 LUTs and +930 FFs**, as checker[0] minus
  checker[1]. Only checker[0] has it: per-issuer staging registers (8
  tenants, each with its own base, size, owner, perms, shared, grantee,
  epoch, joint and confined), the per-owner epoch table, the 16-entry
  pending-operation FIFO and the two-pass claim installer. The FF figure is
  reliable: checker[0]'s control hierarchy has 925 more FFs than
  checker[1]'s. The LUT split inside checker[0] is not. Its control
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
That is +1,124 LUTs (4 L2 banks' `cache_tags`) plus +387 in the rest of the
L2 banks, and about +577 LUTs net in the 2 L3 banks. The L2 is the **edge**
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
| L2 crossbars, response queues, bypass | +1,004 |
| L3 crossbars, queues, bypass | +405 |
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
+31 LUTs.

### 5.5 Glue and harness: +272 LUTs

Vortex top-level checker wiring (+96 LUTs, +96 LUTRAM: the DCR path that
carries the issuer and the checker's DCR fan-out) and the harness control
block (+176 LUTs; see section 4).

## 6. Enforce − full, by component

| Component | LUTs | FFs | Note |
|---|---|---|---|
| L2 banks (4) | +3,359 | +85 | poison word on the hit and forwarded-fill response paths; denied-write gating |
| L2 other | +9 | +6 | |
| L3 | +82 | +215 | write-drop: the S1 verdict piped to the data array (`g_label_block.reg_deny`) |
| checker[0] | +126 | +1 | poison and drop at the port, in the DCR control hierarchy's LUTs |
| checker[1] | −3 | +2 | |
| everything else | −2 | +38 | |
| **Total** | **+3,571** | **+347** | |

Each L2 bank costs about +840 LUTs. A denied read must deliver
`poison_word` instead of the line's data on two 512-bit paths: the core
response queue (`crsp_queue_data`) and the forwarded-fill response
(`fwd_word_rsp`) in `VX_cache_bank.sv`. Inside the bank the LUTs move between
sub-blocks: the commit register gains +6,144 across the 4 banks, while the
data array and the core response queue lose 2,015 and 1,022. Only the
bank total is meaningful. The L3 does not judge reads, so it carries no
poison mux, and dropping a denied write costs a 1-bit pipeline register
per bank.

FFs are almost unchanged and there is no new memory: enforcement is
datapath muxing on top of the full build's verdicts.

## 7. Enforce − notaint: the cost of taint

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
| **L2** (edge) | +504 | +32 | +647 |
|   4 banks | +364 | +32 | +294 |
|   crossbars, response queues, bypass | +140 | 0 | +353 |
| **Sockets** (2) | +453 | +112 | +445 |
|   socket glue: taint register, kernel stamp | +4 | 0 | +34 |
|   cores | +32 | 0 | +11 |
|   L1 D-caches | +267 | +80 | +294 |
|   L1 I-caches | +33 | +32 | +47 |
|   L1 memory arbiters | +117 | 0 | +59 |
| L3 | −19 | 0 | −54 |
| Checker units | −3 | 0 | +2 |
| KMU, AXI adapter, top-level glue | +6 | 0 | +4 |
| Residual | −3 | 0 | −1 |
| **Total** | **+938** | **+144** | **+1,043** |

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
noise.

## 8. Caveats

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
  enforce − notaint. Per-launch tenants are still not measured apart from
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
  control block's +176 LUTs come from the checker, and they are counted
  separately.
