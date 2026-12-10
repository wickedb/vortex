# Launch-wide taint

Status: built behind `VX_CFG_CHECKER_LAUNCH_TAINT` (off by default) at
`rtl-freeze-2026-12-10`. VCU118 `enforcelt` build: +43 LUTs and +17 FFs
after synthesis, WNS +0.424 ns, no launch-taint path among Vortex's 1,000
worst (least slack +3.46 ns), board runs unchanged
(`hw/syn/xilinx/vcu118/area_analysis.md` §10, `board_run.md` §13). Planned 10 Dec 2026 against
`rtl-freeze-2026-12-09` (`8dd1b53bd`).

## As built (differs from the design below)

The pool sits at the top level, not in the edge cache wrapper, and keys
membership on the launch rather than on busy sockets:

- Each socket exports `taint_r` and the ctx_id of its kernel (`VX_socket`,
  `core_taint`, `core_ctx`). `VX_cluster` passes them up as vectors.
- `Vortex.sv` tracks the KMU's newest ctx_id (one launch at a time), ORs
  the taints of the sockets whose ctx_id matches into `lt_r`, clears it at
  the next launch, and returns it only to those sockets.
- Each socket stamps `taint_r | launch_taint` and absorbs `launch_taint`
  into `taint_r`. A contribution is in the pool two cycles after it enters an
  L1. Several clusters need no extra stage; a 2-cluster build elaborates and
  runs `confine -L`.
- SimX: taint is per core by default, as in the RTL; `VX_CHECKER_LAUNCH_TAINT=1`
  pools it per tenant.
- Cost estimate for the built form: about 17 FF (`lt_r`, `lt_ctx_r`) and
  30–50 LUTs; the stamp is at most three LUT levels from flops on a data
  field. Zero cycles: the five headline apps' full-arm cycles are identical
  with the option on.

Validation (`eval/results/lt/`, `eval/revalidate_lt.sh`): `xcore` leaks the
32-bit word under per-core taint and is refused with the option on, on
rtlsim (L2, L3, L2+L3), xrtsim and SimX; `confine -L` in L2, L3 and L2+L3,
`revoke -L`, the sharing patterns and `medval -H` pass with it on (rtlsim's
download checks fail as without it, the C++ CP judges no download); the
SimX gate's 126 verdicts are identical per core and pooled. The formal model
has a signal step between cores of a launch; mutant `per_core_taint` gives
the `xcore` counterexample. No `model_parity` case: `xcore`'s spin loop
makes retired instructions timing-dependent.

## Why

Taint is per core today. A core's taint is raised by the contributor mask of
every response entering its L1s (`VX_socket.sv`, `taint_r`), stamped on every
request it sends below the L1s, and checked on writes at every labeled level
(`VX_cache_bank.sv`, `chk_covers`) and at the memory port
(`VX_mem_checker.sv`, the IO refusal).

The gap: the cores of one confined kernel can talk to each other without
touching memory. They can use global-barrier arrival times (`VX_gbar_*` in
`VX_cluster.sv`) or contention in a shared cache bank. A core that read
confined data (tainted) can therefore pass it to a core of the same launch
that read none (untainted). The untainted core then writes it into memory the
grantee owns alone, and the grantee downloads it. The paper names this channel
(row j, Discussion "Timing") and calls launch-wide taint the fix. This plan
builds it.

What it restores: R3 as "whatever code computes it" without the per-core
exception, and the 16.5-bit-per-round bound in `medval -H` without a
cross-core channel next to it. Completion time stays a channel: pacing is a
separate item.

## Rule

A write by any core of a launch is judged against the union of the taints of
all the launch's cores, not only its own.

Only cores of the same tenant are pooled. Under `VX_CFG_CHECKER_TENANT_FROM_LAUNCH`
that is every core running the launch, because launches are serialised device
wide (the command processor's launch FSM, `VX_cp_launch`). In the test mode
where tenant = core (`twotenant`, `sharedhit` without `-L`), the pool is the
core alone, so per-core behaviour and those tests are unchanged.

## Design: the edge cache does for the launch what the socket does for the core

The socket already shows the pattern. It snoops contributor masks on the
response side and stamps taint on the request side. Launch-wide taint applies
the same two steps one level down, at the wrapper of the *edge* cache:
the shared level that serves private L1s, the one that produces contributor
masks (`LABEL_EDGE`). That is the L2 of each cluster, or the L3 when L2 is
off.

1. **Launch taint register `lt_r`** (CHK_TENANTS bits, 8 today) in the edge
   cache wrapper (`VX_cache_wrap` with `LABEL_EDGE`). It is set from:
   - **Contributions delivered by the edge.** The OR of the contributor masks
     on its core-side responses, all ports, in the cycle they leave. Like
     `taint_raise` in the socket.
   - **Inherited taint of the launch's cores.** The OR of `taint_r` of every
     busy socket below it: one 8-bit side-band per socket, already a
     register. This covers a core that starts the launch with taint from its
     previous kernel and signals before it sends any request.
   - It clears when no socket below it is busy (between launches). The
     per-core `taint_r` is the durable record, as today.

2. **Stamp.** Every core-side request entering the edge wrapper, to the banks
   or the bypass (IO, uncached), gets `attr.taint |= lt_r`. The banks judge
   writes with it at S1 unchanged. Since the attribute travels down, the L3,
   the memory-port checker and the IO refusal see it too. Nothing below the
   edge changes.

3. **Absorb.** Each socket ORs `lt_r` (broadcast down, one register) into its
   `taint_r`: `taint_r <= taint_r | taint_raise | lt_in`. Then the taint a core
   carries into its next kernel without a scrub contains everything its launch
   read. A core that wrote data derived from another core's read into its L1
   (the write refused below, the L1 copy kept) cannot export it next kernel
   under a narrower taint.

4. **Several clusters.** Each cluster's `lt_r` goes up one register stage to a
   device OR in `Vortex.sv` and comes back down one stage. A cluster stamps
   `lt_r | lt_global`. All evaluated builds have one cluster, where this is
   absent.

### Why the timing is exact, not "fast enough"

- **Within a cluster.** A contribution leaves the edge at cycle t, and
  `lt_r` holds it from t+1. A write from another core that depends on that
  data must first have the data reach the reading core's register file. That
  core must then act on a shared resource (barrier, bank), the second core
  must observe it, and its store must travel back to the edge input. Every
  leg of that loop is registered, and the loop is longer than one cycle by
  construction: the L1 hit latency alone is `DCACHE_LATENCY` = 2, plus the
  pipeline. The stamp therefore always sees the raise. No delay line and no
  stall are needed.
- **Inherited taint.** A socket's `taint_r` is in `lt_r` two cycles after
  the socket goes busy. Its kernel cannot execute a single instruction in
  that time.
- **Across clusters.** The bound is 3 cycles (up, OR, down) against the same
  loop, which is at least the L2-to-core-to-L2 round trip. This is the one
  place that rests on a latency inequality. It gets an elaboration-time
  `STATIC_ASSERT` on the stage counts and an SVA monitor in rtlsim: no
  stamped write may arrive at an edge input within 3 cycles of a raise in
  another cluster. If a future configuration breaks it, the fallback is to
  hold writes at the edge input for the broadcast latency, which costs
  latency but no throughput.

## Cost

### Area (2-core, 1-cluster FPGA build, the paper's configuration)

| Piece | FF | LUT (estimate) |
|---|---|---|
| `lt_r` in the L2 wrapper | 8 | 8 (OR of contributions, OR of socket taints, clear) |
| Stamp on core-side requests: 2 ports × 8 bits | 0 | 16 |
| Broadcast down to 2 sockets, absorbed in `taint_r` | 8 | 0 to 16 (one more input on an existing LUT) |
| Side-band `taint_r` up from 2 sockets | 0 | 0 (wires) |
| **Total** | **≈16** | **≈25–40** |

That is about 0.03% of the full design's 114,941 LUTs and about 0.01% of its
141,384 flip-flops. It is small next to taint's current +0.8%: the
per-core registers and checks already exist, and this pools them. RAM: none.
At N cores and C clusters it grows as 8 bits per socket of side-band plus
8 FF per cluster: linear and tiny.

### Critical path: no new logic level on a critical path

- **The stamp** is a 2-input OR per taint bit, from two registers
  (`taint_r` in the socket, `lt_r`) into the attribute field of the edge's
  input buffer. Attribute bits are data, not arbitration control, so this
  path is flop → 1 LUT → buffer. It is not near the critical path. Today the
  attribute arrives straight from `taint_r`.
- **The S1 write check** (`chk_covers`) is unchanged: it still reads one
  taint vector from the request. The OR happened at the input, cycles
  earlier.
- **`lt_r`'s input** is the OR of contributor masks already computed at S1
  for the response attribute, and of the socket side-bands. With
  `L2_NUM_BANKS` banks the contribution OR is one LUT level for up to 6
  banks, then a flop.
- **The socket's `taint_r` update** goes from 2 OR inputs per bit to 3,
  which is the same LUT on FPGA.
- The paper's timing result is that no checker or label path is among the
  1,000 worst and the worst checker slack is +3.1 ns at 100 MHz. None of the
  above lengthens an existing path by more than one LUT. **Expected: Fmax and
  the critical path unchanged.** Confirm with `fpga_gate` and `asic_gate`
  (yosys); both must stay green without touching a baseline.

### Cycles

- **None by construction.** There is no stall, no delay line and no extra
  pipeline stage on the request path. Running the headline and the appendix
  should reproduce the same cycle counts on rtlsim (`model_parity`
  unchanged).
- **The real cost is precision.** A kernel whose cores split the work, some
  reading confined data and others writing grantee-private results, now has
  those writes refused. That is the intended semantics, but the sharing
  patterns and `medval` must be rerun to show that none of them relied on it.

## Work items

1. **RTL** (`VX_cache_wrap` edge path, `VX_cluster` side-bands, `VX_socket`
   absorb, `Vortex.sv` for C > 1 only). Gated by
   `VX_CFG_CHECKER_TAINT_ENABLE`. Pooling is on only with
   `VX_CFG_CHECKER_TENANT_FROM_LAUNCH`.
2. **SimX** (`sim/simx/sec/mem_checker`): a per-launch taint set. It is the
   OR of contributions and of the joining cores' taints, used in every write
   judgment, absorbed into each core's taint at kernel end, and cleared when
   no core is busy. This is functional only, with no timing change, so the
   parity tolerance stays as is.
3. **Exhibit `xcore`**, 2 cores, labeled L2, M holds a confined grant from H:
   - Core 0 reads H's word and leaks one bit per round by delaying its
     global-barrier arrival.
   - Core 1 times the barrier, decodes the bits and writes them into M's own
     buffer. M downloads it.
   - Today it succeeds; that is the control and the per-core build.
   - After the change, core 1's write is refused and the download is poison.
   - Run on SimX, rtlsim and xrtsim.
4. **Formal model**:
   - Taint is a function of the launch, not the core.
   - Add the mutant "per-core taint, with an intra-launch channel between
     cores". Its counterexample is `xcore`.
   - Adjust the unwinding proof's core-local step (A-formal-proofs, "private
     state per core").
5. **Regression and gates**:
   - SimX gate.
   - `confine` in all four cache configurations.
   - The sharing patterns and `medval -H` on rtlsim and xrtsim.
   - The headline and appendix cycle runs (expect identical).
   - DCR fuzz (unaffected, but rerun).
   - A new parity case for `xcore`.
6. **FPGA**: new freeze tag, then a bitstream on the VCU118 machine. Area and
   timing rows refresh: one tag for all numbers, which also closes review
   item 11.
7. **Paper**:
   - Design "Taint is deliberately coarse": per launch, not per core.
   - Limitations "Taint is per core …" and "Timing": only completion time
     remains.
   - Row j: only completion time stays open.
   - Implementation: "two registers per core" becomes "two registers per
     core and one per cluster".
   - Area and timing tables.
   - Literature table row.

Estimate: RTL and SimX about a day; the exhibit and formal model about a
day; the revalidation runs overnight plus one FPGA build.

## Open questions

- **The barrier channel itself.** Global barriers stay usable; the taint
  covers whatever they carry. Pacing barriers is not proposed.
- **Concurrent launches.** If the device later runs launches of different
  tenants side by side, pooling must be keyed by launch (ctx id) instead of
  "busy sockets". The side-band then carries a launch id, and `lt_r` becomes
  one vector per in-flight launch. That is out of scope while launches are
  serialised.
