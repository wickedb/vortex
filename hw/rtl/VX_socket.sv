// Copyright © 2019-2023
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

`include "VX_define.vh"

module VX_socket import VX_gpu_pkg::*, VX_tlb_pkg::*;
`ifdef VX_CFG_EXT_DXA_ENABLE
    import VX_dxa_pkg::*;
`endif
#(
    parameter SOCKET_ID = 0,
    parameter `STRING INSTANCE_ID = ""
) (
    `SCOPE_IO_DECL

    // Clock
    input wire              clk,
    input wire              reset,

`ifdef PERF_ENABLE
    input sysmem_perf_t     sysmem_perf,
`endif

    // DCRs
    VX_dcr_bus_if.slave     dcr_bus_if,

    // Memory
    VX_mem_bus_if.master    mem_bus_if [L1_MEM_PORTS],

`ifdef VX_CFG_VM_ENABLE
    // TLB miss/fill fabric up to the cluster walker (socket-arbitrated).
    VX_tlb_bus_if.master    cluster_tlb_bus_if,
`endif

`ifdef VX_CFG_EXT_OM_ENABLE
`endif

`ifdef VX_CFG_EXT_RASTER_ENABLE
`endif

`ifdef EXT_GFX_ANY_ENABLE
    VX_dcr_flush_if.master  cluster_flush_if,
`endif

    // KMU bus
    VX_kmu_bus_if.slave     kmu_bus_if[1],

    // Global barrier
    VX_gbar_bus_if.master   gbar_bus_if,

`ifdef VX_CFG_CHECKER_LAUNCH_TAINT
    // Launch-wide taint: this core's taint and the kernel it runs, pooled at
    // the top with every core of the same launch; the pool comes back.
    output wire [`VX_CFG_CHECKER_TENANTS-1:0] core_taint,
    output wire [7:0]       core_ctx,
    output wire             core_ctx_valid,
    input  wire [`VX_CFG_CHECKER_TENANTS-1:0] launch_taint,
`endif

    // Status
    output wire             busy
);

`ifdef SCOPE
    localparam scope_core = 0;
    `SCOPE_IO_SWITCH (`VX_CFG_SOCKET_SIZE);
`endif

    VX_kmu_bus_if per_core_kmu_bus_if[`VX_CFG_SOCKET_SIZE]();
`ifdef VX_CFG_CHECKER_ENABLE
    VX_kmu_bus_if kmu_gate_if[1]();
`endif
    wire core_scrub_req, core_scrub_done;

    VX_kmu_bus_arb #(
        .NUM_INPUTS (1),
        .NUM_OUTPUTS (`VX_CFG_SOCKET_SIZE),
        .DEST_LSB   (KMU_DEST_LSB_SOCKET),
        .OUT_BUF    ((`VX_CFG_SOCKET_SIZE > 1) ? 3 : 0)
    ) kmu_arb (
        .clk        (clk),
        .reset      (reset),
    `ifdef VX_CFG_CHECKER_ENABLE
        .bus_in_if  (kmu_gate_if),   // held at a scrub boundary (below)
    `else
        .bus_in_if  (kmu_bus_if),
    `endif
        .bus_out_if (per_core_kmu_bus_if)
    );

    VX_gbar_bus_if per_core_gbar_bus_if[`VX_CFG_SOCKET_SIZE]();

    VX_gbar_arb #(
        .NUM_REQS (`VX_CFG_SOCKET_SIZE),
        .REQ_OUT_BUF ((`VX_CFG_SOCKET_SIZE > 1) ? 3 : 0),
        .RSP_OUT_BUF ((`VX_CFG_SOCKET_SIZE > 1) ? 3 : 0)
    ) gbar_arb (
        .clk        (clk),
        .reset      (reset),
        .bus_in_if  (per_core_gbar_bus_if),
        .bus_out_if (gbar_bus_if)
    );

    ///////////////////////////////////////////////////////////////////////////

`ifdef PERF_ENABLE
    cache_perf_t icache_perf, dcache_perf;
`ifdef VX_CFG_EXT_DXA_ENABLE
    dxa_perf_t dxa_core_perf;
`endif
`ifdef VX_CFG_EXT_TEX_ENABLE
    tex_perf_t   socket_tex_perf;
    cache_perf_t socket_tcache_perf;
`endif
    sysmem_perf_t sysmem_perf_tmp;
    always @(*) begin
        sysmem_perf_tmp = sysmem_perf;
        sysmem_perf_tmp.icache = icache_perf;
        sysmem_perf_tmp.dcache = dcache_perf;
    `ifdef VX_CFG_EXT_DXA_ENABLE
        sysmem_perf_tmp.dxa = dxa_core_perf;
    `endif
    `ifdef VX_CFG_EXT_TEX_ENABLE
        sysmem_perf_tmp.tex    = socket_tex_perf;
        sysmem_perf_tmp.tcache = socket_tcache_perf;
    `endif
    end
`endif

    ///////////////////////////////////////////////////////////////////////////

    // Core-side (virtual under VM) and cache-side (physical) icache buses. The
    // socket iMMU translates between them; without VM they pass straight through.
    VX_mem_bus_if #(
        .DATA_SIZE (ICACHE_WORD_SIZE),
        .TAG_WIDTH (ICACHE_TAG_WIDTH)
    ) per_core_icache_bus_if[`VX_CFG_SOCKET_SIZE]();

    VX_mem_bus_if #(
        .DATA_SIZE (ICACHE_WORD_SIZE),
        .TAG_WIDTH (ICACHE_TAG_WIDTH)
    ) icache_phys_bus_if[`VX_CFG_SOCKET_SIZE]();

    VX_mem_bus_if #(
        .DATA_SIZE (ICACHE_LINE_SIZE),
        .TAG_WIDTH (ICACHE_MEM_TAG_WIDTH)
    ) icache_mem_bus_if[1]();

    VX_cache_cluster #(
        .INSTANCE_ID    (`SFORMATF(("%s-icache", INSTANCE_ID))),
        .NUM_UNITS      (`VX_CFG_NUM_ICACHES),
        .NUM_INPUTS     (`VX_CFG_SOCKET_SIZE),
        .TAG_SEL_IDX    (0),
        .CACHE_SIZE     (`VX_CFG_ICACHE_SIZE),
        .LINE_SIZE      (ICACHE_LINE_SIZE),
        .NUM_BANKS      (1),
        .NUM_WAYS       (`VX_CFG_ICACHE_NUM_WAYS),
        .WORD_SIZE      (ICACHE_WORD_SIZE),
        .NUM_REQS       (1),
        .MEM_PORTS      (1),
        .CRSQ_SIZE      (`VX_CFG_ICACHE_CRSQ_SIZE),
        .MSHR_SIZE      (`VX_CFG_ICACHE_MSHR_SIZE),
        .MRSQ_SIZE      (`VX_CFG_ICACHE_MRSQ_SIZE),
        .MREQ_SIZE      (`VX_CFG_ICACHE_MREQ_SIZE),
        .LATENCY        (`VX_CFG_ICACHE_LATENCY),
        .TAG_WIDTH      (ICACHE_TAG_WIDTH),
        .WRITE_ENABLE   (0),
        .REPL_POLICY    (`VX_CFG_ICACHE_REPL_POLICY),
        .NC_ENABLE      (0),
        .CORE_OUT_BUF   (3),
        .MEM_OUT_BUF    (3)
    ) icache (
    `ifdef PERF_ENABLE
        .cache_perf     (icache_perf),
    `endif
        .clk            (clk),
        .reset          (reset),
        .core_bus_if    (icache_phys_bus_if),
        .mem_bus_if     (icache_mem_bus_if)
    );

    ///////////////////////////////////////////////////////////////////////////

    // Core-side (virtual under VM) and cache-side (physical) dcache buses. The
    // socket dMMU translates between them; without VM they pass straight through.
    VX_mem_bus_if #(
        .DATA_SIZE (DCACHE_WORD_SIZE),
        .TAG_WIDTH (DCACHE_TAG_WIDTH)
    ) per_core_dcache_bus_if[`VX_CFG_SOCKET_SIZE * DCACHE_NUM_REQS]();

    VX_mem_bus_if #(
        .DATA_SIZE (DCACHE_WORD_SIZE),
        .TAG_WIDTH (DCACHE_TAG_WIDTH)
    ) dcache_phys_bus_if[`VX_CFG_SOCKET_SIZE * DCACHE_NUM_REQS]();

    VX_mem_bus_if #(
        .DATA_SIZE (DCACHE_SECTOR_SIZE),
        .TAG_WIDTH (DCACHE_MEM_TAG_WIDTH)
    ) dcache_mem_bus_if[L1_MEM_PORTS]();

    VX_cache_cluster #(
        .INSTANCE_ID    (`SFORMATF(("%s-dcache", INSTANCE_ID))),
        .NUM_UNITS      (`VX_CFG_NUM_DCACHES),
        .NUM_INPUTS     (`VX_CFG_SOCKET_SIZE),
        .TAG_SEL_IDX    (0),
        .CACHE_SIZE     (`VX_CFG_DCACHE_SIZE),
        .LINE_SIZE      (DCACHE_LINE_SIZE),
        .SECTOR_SIZE    (DCACHE_SECTOR_SIZE),
        .NUM_BANKS      (DCACHE_NUM_BANKS),
        .NUM_WAYS       (`VX_CFG_DCACHE_NUM_WAYS),
        .WORD_SIZE      (DCACHE_WORD_SIZE),
        .NUM_REQS       (DCACHE_NUM_REQS),
        .MEM_PORTS      (L1_MEM_PORTS),
        .CRSQ_SIZE      (`VX_CFG_DCACHE_CRSQ_SIZE),
        .MSHR_SIZE      (`VX_CFG_DCACHE_MSHR_SIZE),
        .MRSQ_SIZE      (`VX_CFG_DCACHE_MRSQ_SIZE),
        .MREQ_SIZE      (`VX_CFG_DCACHE_MREQ_SIZE),
        .LATENCY        (`VX_CFG_DCACHE_LATENCY),
        .TAG_WIDTH      (DCACHE_TAG_WIDTH),
        .WRITE_ENABLE   (1),
        .WRITEBACK      (`VX_CFG_DCACHE_WRITEBACK),
        .DIRTY_BYTES    (`VX_CFG_DCACHE_DIRTYBYTES),
        .REPL_POLICY    (`VX_CFG_DCACHE_REPL_POLICY),
        .NC_ENABLE      (1),
        .CORE_OUT_BUF   (3),
        .MEM_OUT_BUF    (3),
        .IS_LLC         (DCACHE_IS_LLC),
        .AMO_ENABLE     (`VX_CFG_EXT_A_ENABLED)
    ) dcache (
    `ifdef PERF_ENABLE
        .cache_perf     (dcache_perf),
    `endif
        .clk            (clk),
        .reset          (reset),
        .core_bus_if    (dcache_phys_bus_if),
        .mem_bus_if     (dcache_mem_bus_if)
    );

    ///////////////////////////////////////////////////////////////////////////
    // Socket MMUs — one per L1 cache. Each translates the (virtual) addresses
    // its cores emit and feeds physical addresses to the cache. Misses ride the
    // socket->cluster tlb_bus to the shared walker. Without VM the core-side and
    // cache-side buses pass straight through.
    ///////////////////////////////////////////////////////////////////////////
`ifdef VX_CFG_VM_ENABLE
    // Socket MMU control tapped from the DCR chain: the module sits inline,
    // forwarding DCR to the cores via socket_dcr_bus_if, and derives the
    // translation-enable bit + self-times the L1 flush — so no satp/flush ports
    // cross the boundary.
    wire vm_active;
    VX_dcr_bus_if   socket_dcr_bus_if();
    VX_tlb_flush_if dmmu_flush_if();
    VX_tlb_flush_if immu_flush_if();
    VX_mmu_fault_if dmmu_fault_if();
    VX_mmu_fault_if immu_fault_if();

    VX_mmu_snoop mmu_snoop (
        .clk            (clk),
        .reset          (reset),
        .dcr_bus_in_if  (dcr_bus_if),
        .dcr_bus_out_if (socket_dcr_bus_if),
        .vm_active      (vm_active),
        .dmmu_flush_if  (dmmu_flush_if),
        .immu_flush_if  (immu_flush_if)
    );

    // dtlb + itlb each drive one tlb_bus into the socket arbiter below.
    VX_tlb_bus_if #(.ID_WIDTH (L1_TLB_ID_WIDTH))
        socket_tlb_bus_if [2] ();

    wire dmmu_empty, immu_empty;

`ifdef PERF_ENABLE
    mmu_perf_t dmmu_perf, immu_perf;
`endif

    VX_mmu #(
        .INSTANCE_ID ("dmmu"),
        .NUM_REQS    (`VX_CFG_SOCKET_SIZE * DCACHE_NUM_REQS),
        .TLB_SIZE    (`VX_CFG_DTLB_SIZE),
        .EXEC_SIDE   (0),
        .DATA_SIZE   (DCACHE_WORD_SIZE),
        .TAG_WIDTH   (DCACHE_TAG_WIDTH_BASE)
    ) dmmu (
        .clk         (clk),
        .reset       (reset),
        .vm_active   (vm_active),
    `ifdef PERF_ENABLE
        .mmu_perf    (dmmu_perf),
    `endif
        .core_bus_if (per_core_dcache_bus_if),
        .mem_bus_if  (dcache_phys_bus_if),
        .tlb_bus_if  (socket_tlb_bus_if[0]),
        .flush_if    (dmmu_flush_if),
        .fault_if    (dmmu_fault_if),
        .empty       (dmmu_empty)
    );

    VX_mmu #(
        .INSTANCE_ID ("immu"),
        .NUM_REQS    (`VX_CFG_SOCKET_SIZE),
        .TLB_SIZE    (`VX_CFG_ITLB_SIZE),
        .EXEC_SIDE   (1),
        .DATA_SIZE   (ICACHE_WORD_SIZE),
        .TAG_WIDTH   (ICACHE_TAG_WIDTH)
    ) immu (
        .clk         (clk),
        .reset       (reset),
        .vm_active   (vm_active),
    `ifdef PERF_ENABLE
        .mmu_perf    (immu_perf),
    `endif
        .core_bus_if (per_core_icache_bus_if),
        .mem_bus_if  (icache_phys_bus_if),
        .tlb_bus_if  (socket_tlb_bus_if[1]),
        .flush_if    (immu_flush_if),
        .fault_if    (immu_fault_if),
        .empty       (immu_empty)
    );

    // L1 MMU faults are not surfaced at the socket; the authoritative page-fault
    // report comes from the walker at the cluster level.
    `UNUSED_VAR (dmmu_fault_if.valid)
    `UNUSED_VAR (dmmu_fault_if.va)
    `UNUSED_VAR (dmmu_fault_if.access)
    `UNUSED_VAR (dmmu_fault_if.amo)
    `UNUSED_VAR (immu_fault_if.valid)
    `UNUSED_VAR (immu_fault_if.va)
    `UNUSED_VAR (immu_fault_if.access)
    `UNUSED_VAR (immu_fault_if.amo)

    // Socket MMU drain status, broadcast to every core so its busy/barrier logic
    // waits for in-flight translations. Shared MMU: a core waits for the whole
    // socket to drain (conservative, always correct).
    wire socket_mmu_drained = dmmu_empty && immu_empty;

`ifdef PERF_ENABLE
    // Surfacing these through sysmem_perf needs a dedicated mmu slot; until that
    // exists the socket MMU counters are computed but not consumed.
    `UNUSED_VAR (dmmu_perf)
    `UNUSED_VAR (immu_perf)
`endif

    // Merge the two MMU tlb buses onto the one cluster-facing bus.
    VX_tlb_bus_arb #(
        .NUM_INPUTS  (2),
        .ID_WIDTH_IN (L1_TLB_ID_WIDTH),
        .OUT_BUF     (3)
    ) tlb_socket_arb (
        .clk        (clk),
        .reset      (reset),
        .bus_in_if  (socket_tlb_bus_if),
        .bus_out_if (cluster_tlb_bus_if)
    );

`else
    // No-VM passthrough: cache-side buses mirror the core-side buses.
    for (genvar i = 0; i < `VX_CFG_SOCKET_SIZE * DCACHE_NUM_REQS; ++i) begin : g_dcache_phys_passthru
        `ASSIGN_VX_MEM_BUS_IF (dcache_phys_bus_if[i], per_core_dcache_bus_if[i]);
    end
    for (genvar i = 0; i < `VX_CFG_SOCKET_SIZE; ++i) begin : g_icache_phys_passthru
        `ASSIGN_VX_MEM_BUS_IF (icache_phys_bus_if[i], per_core_icache_bus_if[i]);
    end
`endif

    ///////////////////////////////////////////////////////////////////////////

    // DCR fan-out — cores first, then socket-resident unit consumers
    // (TEX units, DXA). Declared before its consumers below.
    localparam SOCKET_NUM_DCR_TEX  = `VX_CFG_EXT_TEX_ENABLED * `VX_CFG_NUM_TEX_CORES;
    localparam SOCKET_NUM_DCR_REQS = `VX_CFG_SOCKET_SIZE + SOCKET_NUM_DCR_TEX + `VX_CFG_EXT_DXA_ENABLED;
`ifdef VX_CFG_EXT_TEX_ENABLE
    localparam SOCKET_DCR_TEX_BASE = `VX_CFG_SOCKET_SIZE;
`endif
`ifdef VX_CFG_EXT_DXA_ENABLE
    localparam SOCKET_DCR_DXA_IDX  = `VX_CFG_SOCKET_SIZE + SOCKET_NUM_DCR_TEX;
`endif

    VX_dcr_bus_if per_core_dcr_bus_if[SOCKET_NUM_DCR_REQS]();
    VX_dcr_arb #(
        .NUM_REQS    (SOCKET_NUM_DCR_REQS),
        .REQ_OUT_BUF ((SOCKET_NUM_DCR_REQS > 1) ? 1 : 0),
        .RSP_OUT_BUF ((SOCKET_NUM_DCR_REQS > 1) ? 1 : 0)
    ) dcr_core_arb (
        .clk        (clk),
        .reset      (reset),
    `ifdef VX_CFG_VM_ENABLE
        .bus_in_if  (socket_dcr_bus_if),
    `else
        .bus_in_if  (dcr_bus_if),
    `endif
        .bus_out_if (per_core_dcr_bus_if)
    );

    ///////////////////////////////////////////////////////////////////////////
    // TEX — socket-resident texture units + private tcache
    ///////////////////////////////////////////////////////////////////////////

`ifdef VX_CFG_EXT_TEX_ENABLE
    VX_tex_bus_if #(
        .NUM_LANES (`VX_CFG_NUM_SFU_LANES),
        .TAG_WIDTH (TEX_REQ_TAG_WIDTH)
    ) per_core_tex_bus_if[`VX_CFG_SOCKET_SIZE]();

    VX_tex_bus_if #(
        .NUM_LANES (`VX_CFG_NUM_SFU_LANES),
        .TAG_WIDTH (TEX_REQ_ARB1_TAG_WIDTH)
    ) tex_bus_if [`VX_CFG_NUM_TEX_CORES] ();

    VX_tex_bus_arb #(
        .NUM_INPUTS  (`VX_CFG_SOCKET_SIZE),
        .NUM_LANES   (`VX_CFG_NUM_SFU_LANES),
        .NUM_OUTPUTS (`VX_CFG_NUM_TEX_CORES),
        .TAG_WIDTH   (TEX_REQ_TAG_WIDTH),
        .ARBITER     ("R"),
        .OUT_BUF_REQ ((`VX_CFG_SOCKET_SIZE != `VX_CFG_NUM_TEX_CORES) ? 3 : 0), // register request fan-in
        .OUT_BUF_RSP ((`VX_CFG_SOCKET_SIZE != `VX_CFG_NUM_TEX_CORES) ? 3 : 0)  // register response distribution (skid registers the core-facing rsp and its backward ready)
    ) tex_socket_arb (
        .clk        (clk),
        .reset      (reset),
        .bus_in_if  (per_core_tex_bus_if),
        .bus_out_if (tex_bus_if)
    );

    VX_mem_bus_if #(
        .DATA_SIZE (TCACHE_WORD_SIZE),
        .TAG_WIDTH (TCACHE_TAG_WIDTH)
    ) tcache_bus_if [`VX_CFG_NUM_TEX_CORES * TCACHE_NUM_REQS] ();

`ifdef PERF_ENABLE
    VX_tex_perf_if per_core_tex_perf_if [`VX_CFG_NUM_TEX_CORES] ();
`endif

    for (genvar i = 0; i < `VX_CFG_NUM_TEX_CORES; ++i) begin : g_tex_core
        VX_tex_core #(
            .INSTANCE_ID (`SFORMATF(("%s-tex%0d", INSTANCE_ID, i))),
            .NUM_LANES   (`VX_CFG_NUM_SFU_LANES),
            .TAG_WIDTH   (TEX_REQ_ARB1_TAG_WIDTH)
        ) tex_core (
            .clk          (clk),
            .reset        (reset),
        `ifdef PERF_ENABLE
            .perf_tex_if  (per_core_tex_perf_if[i]),
        `endif
            .dcr_bus_if   (per_core_dcr_bus_if[SOCKET_DCR_TEX_BASE + i]),
            .tex_bus_if   (tex_bus_if[i]),
            .cache_bus_if (tcache_bus_if[i * TCACHE_NUM_REQS +: TCACHE_NUM_REQS])
        );
    end

`ifdef PERF_ENABLE
    // Sum per-unit TEX counters across the socket. Verilator forbids
    // dynamic indexing into an interface array, so first copy each interface
    // member into a packed wire array via a genvar, then sum.
    wire [`VX_CFG_NUM_TEX_CORES-1:0][PERF_CTR_BITS-1:0] tex_mr_w, tex_ml_w, tex_sc_w;
    for (genvar i = 0; i < `VX_CFG_NUM_TEX_CORES; ++i) begin : g_tex_perf_pack
        assign tex_mr_w[i] = per_core_tex_perf_if[i].mem_reads;
        assign tex_ml_w[i] = per_core_tex_perf_if[i].mem_latency;
        assign tex_sc_w[i] = per_core_tex_perf_if[i].stall_cycles;
    end
    tex_perf_t tex_perf_sum;
    always @(*) begin
        tex_perf_sum = '0;
        for (int i = 0; i < `VX_CFG_NUM_TEX_CORES; ++i) begin
            tex_perf_sum.mem_reads    = tex_perf_sum.mem_reads    + tex_mr_w[i];
            tex_perf_sum.mem_latency  = tex_perf_sum.mem_latency  + tex_ml_w[i];
            tex_perf_sum.stall_cycles = tex_perf_sum.stall_cycles + tex_sc_w[i];
        end
    end
    assign socket_tex_perf = tex_perf_sum;
`endif

    VX_mem_bus_if #(
        .DATA_SIZE (TCACHE_LINE_SIZE),
        .TAG_WIDTH (TCACHE_MEM_TAG_WIDTH)
    ) tcache_mem_bus_tmp_if [TCACHE_MEM_PORTS] ();

    // Cache-side bus with the +1 flush-tag bit (port 0 carries it through
    // VX_dcr_flush; ports 1..N-1 zero-extend their tags into the same width).
    VX_mem_bus_if #(
        .DATA_SIZE (TCACHE_WORD_SIZE),
        .TAG_WIDTH (TCACHE_BUS_TAG_WIDTH)
    ) tcache_flushable_bus_if [`VX_CFG_NUM_TEX_CORES * TCACHE_NUM_REQS] ();

    VX_dcr_flush_if tcache_flush_if();

    VX_dcr_flush #(
        .WORD_SIZE   (TCACHE_WORD_SIZE),
        .TAG_WIDTH   (TCACHE_TAG_WIDTH),
        .REQ_OUT_BUF (3) // register cache-request master boundary; rsp registered by cache CORE_OUT_BUF
    ) tcache_dcr_flush (
        .clk          (clk),
        .reset        (reset),
        .dcr_flush_if (tcache_flush_if),
        .core_bus_if  (tcache_bus_if[0]),
        .cache_bus_if (tcache_flushable_bus_if[0])
    );

    for (genvar i = 1; i < `VX_CFG_NUM_TEX_CORES * TCACHE_NUM_REQS; ++i) begin : g_tcache_passthru
        `ASSIGN_VX_MEM_BUS_IF_EX (tcache_flushable_bus_if[i], tcache_bus_if[i],
                                  TCACHE_BUS_TAG_WIDTH, TCACHE_TAG_WIDTH, 0);
    end

    VX_cache_cluster #(
        .INSTANCE_ID    (`SFORMATF(("%s-tcache", INSTANCE_ID))),
        .NUM_UNITS      (`VX_CFG_NUM_TCACHES),
        .NUM_INPUTS     (`VX_CFG_NUM_TEX_CORES),
        .TAG_SEL_IDX    (0),
        .CACHE_SIZE     (`VX_CFG_TCACHE_SIZE),
        .LINE_SIZE      (TCACHE_LINE_SIZE),
        .NUM_BANKS      (`VX_CFG_TCACHE_NUM_BANKS),
        .NUM_WAYS       (`VX_CFG_TCACHE_NUM_WAYS),
        .WORD_SIZE      (TCACHE_WORD_SIZE),
        .NUM_REQS       (TCACHE_NUM_REQS),
        .MEM_PORTS      (TCACHE_MEM_PORTS),
        .CRSQ_SIZE      (`VX_CFG_TCACHE_CRSQ_SIZE),
        .MSHR_SIZE      (`VX_CFG_TCACHE_MSHR_SIZE),
        .MRSQ_SIZE      (`VX_CFG_TCACHE_MRSQ_SIZE),
        .MREQ_SIZE      (`VX_CFG_TCACHE_MREQ_SIZE),
        .TAG_WIDTH      (TCACHE_BUS_TAG_WIDTH),
        .WRITE_ENABLE   (0),
        .WRITEBACK      (0),
        .DIRTY_BYTES    (0),
        .NC_ENABLE      (0),
        .CORE_OUT_BUF   (3),
        .MEM_OUT_BUF    (3)
    ) tcache (
        .clk            (clk),
        .reset          (reset),
    `ifdef PERF_ENABLE
        .cache_perf     (socket_tcache_perf),
    `endif
        .core_bus_if    (tcache_flushable_bus_if),
        .mem_bus_if     (tcache_mem_bus_tmp_if)
    );
`endif // VX_CFG_EXT_TEX_ENABLE

    ///////////////////////////////////////////////////////////////////////////
    // RTU — socket-resident ray-traversal units + private rtcache
    ///////////////////////////////////////////////////////////////////////////

`ifdef VX_CFG_EXT_RTU_ENABLE
    // How many cores share one RTU. Its beats name their source core with this many
    // bits, which is what keeps two cores' identically numbered warps apart in the
    // RTU's ray staging (see VX_rtu_bus_if.req_data_t.src).
    localparam RTU_CORES_PER_RTU = `VX_CFG_SOCKET_SIZE / `VX_CFG_NUM_RTU_CORES;
    localparam RTU_SRC_WIDTH     = `UP(`ARB_SEL_BITS(RTU_CORES_PER_RTU, 1));

    VX_rtu_bus_if #(
        .NUM_LANES (`VX_CFG_NUM_SFU_LANES),
        .TAG_WIDTH (RTU_REQ_TAG_WIDTH),
        .SRC_WIDTH (1)   // a core does not know its own index; the arbiter fills it in
    ) per_core_rtu_bus_if[`VX_CFG_SOCKET_SIZE]();

    VX_rtu_bus_if #(
        .NUM_LANES (`VX_CFG_NUM_SFU_LANES),
        .TAG_WIDTH (RTU_REQ_ARB1_TAG_WIDTH),
        .SRC_WIDTH (RTU_SRC_WIDTH)
    ) rtu_bus_if [`VX_CFG_NUM_RTU_CORES] ();

    VX_rtu_bus_arb #(
        .NUM_INPUTS  (`VX_CFG_SOCKET_SIZE),
        .NUM_LANES   (`VX_CFG_NUM_SFU_LANES),
        .NUM_OUTPUTS (`VX_CFG_NUM_RTU_CORES),
        .TAG_WIDTH   (RTU_REQ_TAG_WIDTH),
        .ARBITER     ("R"),
        // The arm may be buffered: it does not mean "the RTU has taken your ray"
        // (the RTU stages a ray per {src, wid}), so registering it cannot let a
        // TRACE retire into somebody else's traversal. See VX_rtu_bus_slice.
        .OUT_BUF_ARM ((`VX_CFG_SOCKET_SIZE != `VX_CFG_NUM_RTU_CORES) ? 3 : 0),
        .OUT_BUF_REQ ((`VX_CFG_SOCKET_SIZE != `VX_CFG_NUM_RTU_CORES) ? 3 : 0),
        .OUT_BUF_WIN ((`VX_CFG_SOCKET_SIZE != `VX_CFG_NUM_RTU_CORES) ? 3 : 0)
    ) rtu_socket_arb (
        .clk        (clk),
        .reset      (reset),
        .bus_in_if  (per_core_rtu_bus_if),
        .bus_out_if (rtu_bus_if)
    );

    VX_mem_bus_if #(
        .DATA_SIZE (RTCACHE_WORD_SIZE),
        .TAG_WIDTH (RTCACHE_TAG_WIDTH)
    ) rtcache_bus_if [`VX_CFG_NUM_RTU_CORES * RTCACHE_NUM_REQS] ();

    for (genvar i = 0; i < `VX_CFG_NUM_RTU_CORES; ++i) begin : g_rtu_core
        VX_rtu_core #(
            .INSTANCE_ID     (`SFORMATF(("%s-rtu%0d", INSTANCE_ID, i))),
            .NUM_LANES       (`VX_CFG_NUM_SFU_LANES),
            .NUM_SRCS        (RTU_CORES_PER_RTU),
            .TAG_WIDTH       (RTU_REQ_ARB1_TAG_WIDTH),
            .CACHE_DATA_SIZE (RTCACHE_WORD_SIZE),
            .CACHE_TAG_WIDTH (RTCACHE_TAG_WIDTH)
        ) rtu_core (
            .clk          (clk),
            .reset        (reset),
            .rtu_bus_if   (rtu_bus_if[i]),
            .cache_bus_if (rtcache_bus_if[i * RTCACHE_NUM_REQS])
        );
    end

    VX_mem_bus_if #(
        .DATA_SIZE (RTCACHE_LINE_SIZE),
        .TAG_WIDTH (RTCACHE_MEM_TAG_WIDTH)
    ) rtcache_mem_bus_tmp_if [RTCACHE_MEM_PORTS] ();

    VX_mem_bus_if #(
        .DATA_SIZE (RTCACHE_WORD_SIZE),
        .TAG_WIDTH (RTCACHE_BUS_TAG_WIDTH)
    ) rtcache_flushable_bus_if [`VX_CFG_NUM_RTU_CORES * RTCACHE_NUM_REQS] ();

    VX_dcr_flush_if rtcache_flush_if();

    VX_dcr_flush #(
        .WORD_SIZE   (RTCACHE_WORD_SIZE),
        .TAG_WIDTH   (RTCACHE_TAG_WIDTH),
        .REQ_OUT_BUF (3) // register cache-request master boundary; rsp registered by cache CORE_OUT_BUF
    ) rtcache_dcr_flush (
        .clk          (clk),
        .reset        (reset),
        .dcr_flush_if (rtcache_flush_if),
        .core_bus_if  (rtcache_bus_if[0]),
        .cache_bus_if (rtcache_flushable_bus_if[0])
    );

    for (genvar i = 1; i < `VX_CFG_NUM_RTU_CORES * RTCACHE_NUM_REQS; ++i) begin : g_rtcache_passthru
        `ASSIGN_VX_MEM_BUS_IF_EX (rtcache_flushable_bus_if[i], rtcache_bus_if[i],
                                  RTCACHE_BUS_TAG_WIDTH, RTCACHE_TAG_WIDTH, 0);
    end

    VX_cache_cluster #(
        .INSTANCE_ID    (`SFORMATF(("%s-rtcache", INSTANCE_ID))),
        .NUM_UNITS      (`VX_CFG_NUM_RTCACHES),
        .NUM_INPUTS     (`VX_CFG_NUM_RTU_CORES),
        .TAG_SEL_IDX    (0),
        .CACHE_SIZE     (`VX_CFG_RTCACHE_SIZE),
        .LINE_SIZE      (RTCACHE_LINE_SIZE),
        .NUM_BANKS      (`VX_CFG_RTCACHE_NUM_BANKS),
        .NUM_WAYS       (`VX_CFG_RTCACHE_NUM_WAYS),
        .WORD_SIZE      (RTCACHE_WORD_SIZE),
        .NUM_REQS       (RTCACHE_NUM_REQS),
        .MEM_PORTS      (RTCACHE_MEM_PORTS),
        .CRSQ_SIZE      (`VX_CFG_RTCACHE_CRSQ_SIZE),
        .MSHR_SIZE      (`VX_CFG_RTCACHE_MSHR_SIZE),
        .MRSQ_SIZE      (`VX_CFG_RTCACHE_MRSQ_SIZE),
        .MREQ_SIZE      (`VX_CFG_RTCACHE_MREQ_SIZE),
        .TAG_WIDTH      (RTCACHE_BUS_TAG_WIDTH),
        .WRITE_ENABLE   (0),
        .WRITEBACK      (0),
        .DIRTY_BYTES    (0),
        .NC_ENABLE      (0),
        .CORE_OUT_BUF   (3),
        .MEM_OUT_BUF    (3)
    ) rtcache (
        .clk            (clk),
        .reset          (reset),
    `ifdef PERF_ENABLE
        `UNUSED_PIN     (cache_perf),
    `endif
        .core_bus_if    (rtcache_flushable_bus_if),
        .mem_bus_if     (rtcache_mem_bus_tmp_if)
    );
`endif // VX_CFG_EXT_RTU_ENABLE

    ///////////////////////////////////////////////////////////////////////////
    // DXA — socket-resident transfer engine
    ///////////////////////////////////////////////////////////////////////////

`ifdef VX_CFG_EXT_DXA_ENABLE
    VX_dxa_req_bus_if per_core_dxa_req_bus_if[`VX_CFG_SOCKET_SIZE]();

    VX_mem_bus_if #(
        .DATA_SIZE (`VX_CFG_L1_LINE_SIZE),
        .TAG_WIDTH (SOCKET_MEM_TAG_WIDTH)
    ) dxa_gmem_bus_if[1]();

    VX_mem_bus_if #(
        .DATA_SIZE   (DXA_LMEM_WORD_SIZE),
        .TAG_WIDTH   (DXA_LMEM_OUT_TAG_W),
        .ATTR_WIDTH  (DXA_LMEM_ATTR_W),
        .ADDR_WIDTH  (DXA_LMEM_ADDR_W)
    ) dxa_lmem_bus_if[1]();

    // Alias the DXA's DCR array element onto a scalar interface via signal
    // assigns. A constant array index in a modport binding is rejected by
    // sv2v; aliasing moves the index out of that context. Pure net joins.
    VX_dcr_bus_if dxa_dcr_bus_if();
    assign dxa_dcr_bus_if.req_valid                          = per_core_dcr_bus_if[SOCKET_DCR_DXA_IDX].req_valid;
    assign dxa_dcr_bus_if.req_data                           = per_core_dcr_bus_if[SOCKET_DCR_DXA_IDX].req_data;
    assign per_core_dcr_bus_if[SOCKET_DCR_DXA_IDX].rsp_valid = dxa_dcr_bus_if.rsp_valid;
    assign per_core_dcr_bus_if[SOCKET_DCR_DXA_IDX].rsp_data  = dxa_dcr_bus_if.rsp_data;

    VX_dxa_core #(
        .INSTANCE_ID    (`SFORMATF(("%s-dxa", INSTANCE_ID))),
        .NUM_REQS       (`VX_CFG_SOCKET_SIZE),
        .GMEM_OUT_PORTS (1)
    ) dxa_core (
        .clk              (clk),
        .reset            (reset),
    `ifdef PERF_ENABLE
        .dxa_perf         (dxa_core_perf),
    `endif
        .dcr_bus_if       (dxa_dcr_bus_if),
        .req_bus_if       (per_core_dxa_req_bus_if),
        .smem_bus_if      (dxa_lmem_bus_if),
        .gmem_bus_if      (dxa_gmem_bus_if),
        `UNUSED_PIN (busy)
    );

    // Route DXA lmem requests to per-core buses using core_local_id from tag.
    // Tag value layout: {core_id[NC_BITS-1:0], engine_value[0]}
    // core_local_id = core_id[CORE_LOCAL_BITS-1:0]
    localparam DXA_LMEM_CORE_LOCAL_BITS = `CLOG2(`VX_CFG_SOCKET_SIZE);
    VX_mem_bus_if #(
        .DATA_SIZE   (DXA_LMEM_WORD_SIZE),
        .TAG_WIDTH   (DXA_LMEM_OUT_TAG_W),
        .ATTR_WIDTH  (DXA_LMEM_ATTR_W),
        .ADDR_WIDTH  (DXA_LMEM_ADDR_W)
    ) per_core_dxa_lmem_bus_if[`VX_CFG_SOCKET_SIZE]();

    wire [`UP(DXA_LMEM_CORE_LOCAL_BITS)-1:0] dxa_lmem_core_sel;
    if (`VX_CFG_SOCKET_SIZE > 1) begin : g_dxa_lmem_sel
        assign dxa_lmem_core_sel = dxa_lmem_bus_if[0].req_data.tag.value[1 +: DXA_LMEM_CORE_LOCAL_BITS];
    end else begin : g_dxa_lmem_sel
        assign dxa_lmem_core_sel = '0;
    end

    VX_mem_bus_switch #(
        .NUM_INPUTS  (1),
        .NUM_OUTPUTS (`VX_CFG_SOCKET_SIZE),
        .DATA_SIZE   (DXA_LMEM_WORD_SIZE),
        .TAG_WIDTH   (DXA_LMEM_OUT_TAG_W),
        .ATTR_WIDTH  (DXA_LMEM_ATTR_W),
        .ADDR_WIDTH  (DXA_LMEM_ADDR_W),
        .REQ_OUT_BUF ((`VX_CFG_SOCKET_SIZE > 1) ? 3 : 0), // register the per-core DXA lmem request fan-out
        .RSP_OUT_BUF ((`VX_CFG_SOCKET_SIZE > 1) ? 3 : 0)  // register its response (skid registers rsp and its backward ready)
    ) dxa_lmem_core_switch (
        .clk        (clk),
        .reset      (reset),
        .bus_sel    (dxa_lmem_core_sel),
        .bus_in_if  (dxa_lmem_bus_if),
        .bus_out_if (per_core_dxa_lmem_bus_if)
    );
`endif // VX_CFG_EXT_DXA_ENABLE

    ///////////////////////////////////////////////////////////////////////////

    // L2-facing memory ports. Port 0 arbitrates icache and dcache with the
    // socket-resident units' memory ports (tcache, rtcache, DXA gmem) as
    // peers; priority order keeps icache first and DXA bulk traffic last so
    // it cannot starve core fetch/load traffic. Ports 1.. carry the extra
    // dcache banks straight through.
    // The L1s' traffic toward the shared hierarchy, before the socket
    // boundary below (where, with taint, every request is stamped and every
    // response snooped).
    VX_mem_bus_if #(
        .DATA_SIZE (`VX_CFG_L1_LINE_SIZE),
        .TAG_WIDTH (SOCKET_MEM_ARB_TAG_WIDTH)
    ) l1_out_bus_if[L1_MEM_PORTS]();

    ///////////////////////////////////////////////////////////////////////////
    // The kernel-change scrub (P1_and_taint_specv2.md T8, option 3).
    //
    // At a scrub boundary -- a kernel of a different tenant arriving (with the
    // tenant from the launching queue), or a launch whose tenant asked for a
    // clean boundary -- the dispatch beat is held while the core is scrubbed:
    //   1. the core flushes its private caches and zeroes its register banks
    //      and local memory (VX_core scrub_req / scrub_done);
    //   2. this socket zeroes the core's stack slice (spec T12) with full-line
    //      writes on L1 port 0. They follow the flush, so no writeback of the
    //      old stack can land after them, and they pass the slice rule because
    //      the slice is this core's. Writes draw no response.
    // Then the beat goes through; the socket's taint clears and the tenant
    // loads on it (below).
    //
    // The scrub starts only once the core is idle (its busy low). The
    // launcher runs one kernel at a time, so the previous kernel has
    // normally drained by now; the socket does not rely on it. A scrub under
    // live warps would zero their registers and stack mid-flight, and the old
    // tenant could run on beside the new one, so the core's own busy is the
    // condition, not the launch order upstream.
    //
    // A tenant change is any beat whose tenant differs from the core's, not
    // only a beat of a new ctx_id: ctx_id is 8 bits and counts every launch,
    // so after 256 launches that skip this socket a different tenant's kernel
    // can arrive with the ctx_id it last saw. Only the clean request is keyed
    // on a new ctx_id; a wrap that hides one keeps the same tenant's taint,
    // which can only over-restrict that tenant.
    //
    // Reset scrubs too, by itself, before any beat is accepted: GPRs and
    // local memory are not cleared by reset in synthesis, and the host may
    // reset the device between two tenants' kernels.
    ///////////////////////////////////////////////////////////////////////////
    // Declared ahead of the scrub, which waits on them; driven below.
    wire [`VX_CFG_SOCKET_SIZE-1:0] per_core_busy;
    wire [`VX_CFG_SOCKET_SIZE-1:0] per_core_kmu_valid;

`ifdef VX_CFG_CHECKER_ENABLE
    // A refusal at elaboration (STATIC_ASSERT fires only in simulation).
    // SOCKET_ID is global across clusters, so with one core per socket it is
    // the core's index, which is what the stack layout counts by.
    if (`VX_CFG_SOCKET_SIZE != 1) begin : g_scrub_one_core
        $fatal(1, "the scrub is per core: the checker needs one core per socket");
    end
    localparam SCRUB_CORE_ID   = SOCKET_ID;
    localparam STACK_HPC       = `VX_CFG_NUM_WARPS * `VX_CFG_NUM_THREADS;   // harts per core
    localparam STACK_SLICE_B   = STACK_HPC * (1 << `VX_MEM_STACK_LOG2_SIZE);
    localparam LINE_BITS       = `CLOG2(`VX_CFG_L1_LINE_SIZE);
    localparam STACK_LINES     = STACK_SLICE_B >> LINE_BITS;
    localparam STACK_CNT_W     = `CLOG2(STACK_LINES + 1);
    localparam logic [63:0] STACK_LO = 64'(`VX_MEM_STACK_BASE_ADDR)
                                     - 64'(SCRUB_CORE_ID + 1) * 64'(STACK_SLICE_B);

    kmu_req_t scrub_kmu_req;
    assign scrub_kmu_req = kmu_req_t'(kmu_bus_if[0].data);
    `UNUSED_VAR (scrub_kmu_req)   // only ctx_id, tenant and clean are read
    reg [7:0]                 scrub_ctx_r;
    reg                       scrub_ctx_valid_r;
    reg [MEM_OWNER_WIDTH-1:0] scrub_tenant_r;
    // The core was scrubbed for the beat now waiting (or by reset): let it
    // through. Cleared when a beat is accepted.
    reg                       scrubbed_r;
    reg                       init_pending_r;   // the reset scrub
    wire new_kernel = kmu_bus_if[0].valid
                   && (!scrub_ctx_valid_r || (scrub_kmu_req.ctx_id != scrub_ctx_r));
`ifdef VX_CFG_CHECKER_TENANT_FROM_LAUNCH
    wire new_tenant = kmu_bus_if[0].valid && scrub_ctx_valid_r
                   && (scrub_kmu_req.tenant != scrub_tenant_r);
`else
    wire new_tenant = 1'b0;   // test mode: the tenant is the core
    `UNUSED_VAR (scrub_tenant_r)
`endif
    wire needs_scrub = !scrubbed_r && (new_tenant || (new_kernel && scrub_kmu_req.clean));
    wire start_scrub = init_pending_r || needs_scrub;
    // A needed scrub (and so the beat behind it) waits for the core to drain.
    // Sampled into a register: the core's busy is a deep cone (it reaches
    // through the memory arbiter that the scrub itself steers), and it must
    // not sit in front of the scrub FSM's enable. The sample is one cycle
    // old, so it also counts a beat accepted or still in a per-core skid in
    // that cycle as not idle. While start_scrub is up the beat is held
    // (scrub_hold), so nothing can make the core busy after the sample.
    reg core_idle;
    always @(posedge clk) begin
        if (reset) begin
            core_idle <= 1'b0;
        end else begin
            core_idle <= ~(|per_core_busy) && ~(|per_core_kmu_valid)
                      && ~(kmu_bus_if[0].valid && kmu_bus_if[0].ready);
        end
    end

    typedef enum logic [1:0] { SC_IDLE, SC_CORE, SC_STACK } sc_state_e;
    sc_state_e sc_state;
    reg [STACK_CNT_W-1:0] stack_cnt;
    wire stack_wr_valid = (sc_state == SC_STACK);
    wire stack_wr_ready;
    wire stack_last = (stack_cnt == STACK_CNT_W'(STACK_LINES - 1));

    always @(posedge clk) begin
        if (reset) begin
            sc_state          <= SC_IDLE;
            stack_cnt         <= '0;
            scrub_ctx_r       <= '0;
            scrub_ctx_valid_r <= 1'b0;
            scrub_tenant_r    <= '0;
            scrubbed_r        <= 1'b0;
            init_pending_r    <= 1'b1;
        end else begin
            case (sc_state)
                SC_IDLE:  if (start_scrub && core_idle) begin
                              sc_state       <= SC_CORE;
                              init_pending_r <= 1'b0;
                          end
                SC_CORE:  if (core_scrub_done) begin
                              sc_state  <= SC_STACK;
                              stack_cnt <= '0;
                          end
                SC_STACK: if (stack_wr_ready) begin
                              if (stack_last) begin
                                  sc_state   <= SC_IDLE;
                                  scrubbed_r <= 1'b1;
                              end else begin
                                  stack_cnt <= stack_cnt + 1;
                              end
                          end
                default:  sc_state <= SC_IDLE;
            endcase
            if (kmu_bus_if[0].valid && kmu_bus_if[0].ready) begin
                scrub_ctx_r       <= scrub_kmu_req.ctx_id;
                scrub_ctx_valid_r <= 1'b1;
                scrub_tenant_r    <= scrub_kmu_req.tenant;
                scrubbed_r        <= 1'b0;
            end
        end
    end
    assign core_scrub_req = (sc_state == SC_CORE);

`ifdef SIMULATION
    // One line per scrub, so a run shows that it happened and what it cost.
    reg [63:0] sc_cycles, sc_start;
    always @(posedge clk) begin
        if (reset) begin
            sc_cycles <= '0;
        end else begin
            sc_cycles <= sc_cycles + 1;
            if (sc_state == SC_IDLE && start_scrub && core_idle) begin
                sc_start <= sc_cycles;
                $display("SCRUB[%s]: start reset=%0d ctx=%0d clean=%0d new_tenant=%0d",
                         INSTANCE_ID, init_pending_r, scrub_kmu_req.ctx_id, scrub_kmu_req.clean, new_tenant);
            end
            if (sc_state == SC_STACK && stack_wr_ready && stack_last)
                $display("SCRUB[%s]: done ctx=%0d in %0d cycles (%0d stack lines)",
                         INSTANCE_ID, scrub_kmu_req.ctx_id, sc_cycles - sc_start + 1, STACK_LINES);
        end
    end
`endif

    // The stack-zeroing write: one 64 B line of zeros, attributed to this core.
    mem_bus_attr_t stack_wr_attr;
    always @(*) begin
        stack_wr_attr       = '0;
        stack_wr_attr.owner = MEM_OWNER_WIDTH'(SCRUB_CORE_ID);
        stack_wr_attr.core  = MEM_CORE_WIDTH'(SCRUB_CORE_ID);
    end
    wire [63:0] stack_wr_byte = STACK_LO + (64'(stack_cnt) << LINE_BITS);
    typedef struct packed {
        logic                                         rw;
        logic [`VX_CFG_MEM_ADDR_WIDTH-LINE_BITS-1:0]  addr;
        logic [`VX_CFG_L1_LINE_SIZE*8-1:0]            data;
        logic [`VX_CFG_L1_LINE_SIZE-1:0]              byteen;
        logic [MEM_ATTR_WIDTH-1:0]                    attr;
        logic [SOCKET_MEM_ARB_TAG_WIDTH-1:0]          tag;
    } stack_req_t;
    stack_req_t stack_wr_data;
    always @(*) begin
        stack_wr_data        = '0;
        stack_wr_data.rw     = 1'b1;
        stack_wr_data.addr   = stack_wr_byte[`VX_CFG_MEM_ADDR_WIDTH-1:LINE_BITS];
        stack_wr_data.byteen = '1;
        stack_wr_data.attr   = stack_wr_attr;
    end
    `UNUSED_VAR (stack_wr_byte)

    // The dispatch beat waits while a scrub is needed or running.
    wire scrub_hold = start_scrub || (sc_state != SC_IDLE);
    assign kmu_gate_if[0].valid = kmu_bus_if[0].valid && ~scrub_hold;
    assign kmu_gate_if[0].kind  = kmu_bus_if[0].kind;
    assign kmu_gate_if[0].eop   = kmu_bus_if[0].eop;
    assign kmu_gate_if[0].dest  = kmu_bus_if[0].dest;
    assign kmu_gate_if[0].data  = kmu_bus_if[0].data;
    assign kmu_bus_if[0].ready  = kmu_gate_if[0].ready && ~scrub_hold;
`else
    assign core_scrub_req = 1'b0;
    `UNUSED_VAR (core_scrub_done)
`endif

    for (genvar i = 0; i < L1_MEM_PORTS; ++i) begin : g_mem_bus_if
        if (i == 0) begin : g_i0
            VX_mem_bus_if #(
                .DATA_SIZE (`VX_CFG_L1_LINE_SIZE),
                .TAG_WIDTH (SOCKET_MEM_TAG_WIDTH)
            ) socket_arb_in_if[SOCKET_MEM_ARB_REQS]();

            VX_mem_bus_if #(
                .DATA_SIZE (`VX_CFG_L1_LINE_SIZE),
                .TAG_WIDTH (SOCKET_MEM_ARB_TAG_WIDTH)
            ) socket_arb_out_if[1]();

            `ASSIGN_VX_MEM_BUS_IF_EX (socket_arb_in_if[ICACHE_MEM_ARB_IDX], icache_mem_bus_if[0], SOCKET_MEM_TAG_WIDTH, ICACHE_MEM_TAG_WIDTH, UUID_WIDTH);
            `ASSIGN_VX_MEM_BUS_IF_EX (socket_arb_in_if[DCACHE_MEM_ARB_IDX], dcache_mem_bus_if[0], SOCKET_MEM_TAG_WIDTH, DCACHE_MEM_TAG_WIDTH, UUID_WIDTH);
        `ifdef VX_CFG_EXT_TEX_ENABLE
            `ASSIGN_VX_MEM_BUS_IF_EX (socket_arb_in_if[TCACHE_MEM_ARB_IDX], tcache_mem_bus_tmp_if[0], SOCKET_MEM_TAG_WIDTH, TCACHE_MEM_TAG_WIDTH, UUID_WIDTH);
        `endif
        `ifdef VX_CFG_EXT_RTU_ENABLE
            `ASSIGN_VX_MEM_BUS_IF_EX (socket_arb_in_if[RTCACHE_MEM_ARB_IDX], rtcache_mem_bus_tmp_if[0], SOCKET_MEM_TAG_WIDTH, RTCACHE_MEM_TAG_WIDTH, UUID_WIDTH);
        `endif
        `ifdef VX_CFG_EXT_DXA_ENABLE
            `ASSIGN_VX_MEM_BUS_IF (socket_arb_in_if[DXA_MEM_ARB_IDX], dxa_gmem_bus_if[0]);
        `endif

            VX_mem_bus_arb #(
                .NUM_INPUTS (SOCKET_MEM_ARB_REQS),
                .NUM_OUTPUTS(1),
                .DATA_SIZE  (`VX_CFG_L1_LINE_SIZE),
                .TAG_WIDTH  (SOCKET_MEM_TAG_WIDTH),
                .TAG_SEL_IDX(0),
                .ARBITER    ("P"), // icache first, DXA last
                .REQ_OUT_BUF(3),
                .RSP_OUT_BUF(3)
            ) mem_arb (
                .clk        (clk),
                .reset      (reset),
                .bus_in_if  (socket_arb_in_if),
                .bus_out_if (socket_arb_out_if)
            );

        `ifdef VX_CFG_CHECKER_ENABLE
            // The scrub's stack-zeroing writes (below) take port 0 while the
            // core is idle; responses always pass, and writes draw none.
            assign l1_out_bus_if[0].req_valid = stack_wr_valid || socket_arb_out_if[0].req_valid;
            assign l1_out_bus_if[0].req_data  = stack_wr_valid ? stack_wr_data : socket_arb_out_if[0].req_data;
            assign socket_arb_out_if[0].req_ready = l1_out_bus_if[0].req_ready && ~stack_wr_valid;
            assign stack_wr_ready = l1_out_bus_if[0].req_ready;
            assign socket_arb_out_if[0].rsp_valid = l1_out_bus_if[0].rsp_valid;
            assign socket_arb_out_if[0].rsp_data  = l1_out_bus_if[0].rsp_data;
            assign l1_out_bus_if[0].rsp_ready     = socket_arb_out_if[0].rsp_ready;
        `else
            `ASSIGN_VX_MEM_BUS_IF (l1_out_bus_if[0], socket_arb_out_if[0]);
        `endif
        end else begin : g_i
            VX_mem_bus_if #(
                .DATA_SIZE (`VX_CFG_L1_LINE_SIZE),
                .TAG_WIDTH (SOCKET_MEM_ARB_TAG_WIDTH)
            ) l1_mem_arb_bus_if();

            `ASSIGN_VX_MEM_BUS_IF_EX (l1_mem_arb_bus_if, dcache_mem_bus_if[i], SOCKET_MEM_ARB_TAG_WIDTH, DCACHE_MEM_TAG_WIDTH, UUID_WIDTH);
            `ASSIGN_VX_MEM_BUS_IF (l1_out_bus_if[i], l1_mem_arb_bus_if);
        end
    end

    ///////////////////////////////////////////////////////////////////////////
    // The socket boundary (P1_and_taint_specv2.md T3): the core's requester
    // registers, stamped onto every request leaving the L1s.
    //
    // * The tenant (VX_CFG_CHECKER_TENANT_FROM_LAUNCH): the CP queue that
    //   launched the kernel now on this core, carried on the dispatch beat.
    //   It replaces the core id the LSU and fetch put in attr.owner; the core
    //   id itself rides in attr.core for the stack-slice rule.
    // * The taint (VX_CFG_CHECKER_TAINT_ENABLE): the owners whose confined
    //   data the kernel on this core has read. Stamped no earlier than its
    //   issue taint, and raised by the contributor mask of every response
    //   entering the L1s, which reaches here before the data reaches the
    //   register file. So the L1s need no labels: every line in them was
    //   counted when it was filled.
    //
    // Both are loaded when the core starts a different kernel (a new ctx_id
    // on the dispatch link). The tenant comes from the beat. The taint is
    // INHERITED by the next kernel unless it is a scrub boundary: a tenant
    // change, or a clean boundary its tenant requested (T8, option 3). Only
    // there does the core start with an empty taint, after the scrub has
    // cleared what the previous kernels left on it.
    ///////////////////////////////////////////////////////////////////////////
`ifdef VX_CFG_CHECKER_TAINT_ENABLE
    `define VX_SOCKET_STAMP
`endif
`ifdef VX_CFG_CHECKER_TENANT_FROM_LAUNCH
`ifndef VX_CFG_CHECKER_ENABLE
    if (1) begin : g_tenant_needs_checker
        $fatal(1, "VX_CFG_CHECKER_TENANT_FROM_LAUNCH needs VX_CFG_CHECKER_ENABLE");
    end
`endif
    `define VX_SOCKET_STAMP
`endif
`ifdef VX_SOCKET_STAMP
    `undef VX_SOCKET_STAMP
    `STATIC_ASSERT(`VX_CFG_SOCKET_SIZE == 1, ("the requester registers are per core: one core per socket"))

    kmu_req_t stamp_kmu_req;
    assign stamp_kmu_req = kmu_req_t'(kmu_bus_if[0].data);
    `UNUSED_VAR (stamp_kmu_req)   // only ctx_id and tenant are read
    reg [7:0] stamp_ctx_r;
    reg       stamp_ctx_valid_r;
    wire kernel_change = kmu_bus_if[0].valid && kmu_bus_if[0].ready
                      && (!stamp_ctx_valid_r || (stamp_kmu_req.ctx_id != stamp_ctx_r));
    always @(posedge clk) begin
        if (reset) begin
            stamp_ctx_r       <= '0;
            stamp_ctx_valid_r <= 1'b0;
        end else if (kernel_change) begin
            stamp_ctx_r       <= stamp_kmu_req.ctx_id;
            stamp_ctx_valid_r <= 1'b1;
        end
    end

`ifdef VX_CFG_CHECKER_TENANT_FROM_LAUNCH
    // Loaded from every accepted beat, not only at a new ctx_id, so a ctx_id
    // that wrapped cannot keep the previous tenant (see the scrub above).
    reg [MEM_OWNER_WIDTH-1:0] tenant_r;
    wire beat_fire = kmu_bus_if[0].valid && kmu_bus_if[0].ready;
    always @(posedge clk) begin
        if (reset) begin
            tenant_r <= '0;
        end else if (beat_fire) begin
            tenant_r <= stamp_kmu_req.tenant;
        end
    end
    wire tenant_change = beat_fire && (stamp_kmu_req.tenant != tenant_r);
`else
    // Test mode: the tenant is the core, which never changes.
    wire tenant_change = 1'b0;
`endif
    // A scrub boundary (T8): the core is handed to another tenant, or its
    // tenant asked for a clean boundary. The first kernel is one too: the
    // core's state then is whatever reset left.
    wire scrub_boundary = tenant_change
                       || (kernel_change && (!stamp_ctx_valid_r || stamp_kmu_req.clean));
    `UNUSED_VAR (scrub_boundary)

`ifdef VX_CFG_CHECKER_TAINT_ENABLE
    // Every response entering the L1s, from every port: its contributor mask.
    wire [L1_MEM_PORTS-1:0][`VX_CFG_CHECKER_TENANTS-1:0] port_contrib;
    for (genvar i = 0; i < L1_MEM_PORTS; ++i) begin : g_taint_snoop
        assign port_contrib[i] = (mem_bus_if[i].rsp_valid && mem_bus_if[i].rsp_ready)
                               ? mem_bus_if[i].rsp_data.attr[`VX_CFG_CHECKER_TENANTS-1:0] : '0;
    end
    reg [`VX_CFG_CHECKER_TENANTS-1:0] taint_raise;
    always @(*) begin
        taint_raise = '0;
        for (int i = 0; i < L1_MEM_PORTS; ++i) begin
            taint_raise |= port_contrib[i];
        end
    end
`ifdef VX_CFG_CHECKER_LAUNCH_TAINT
    // Absorbed, so the next kernel on this core inherits what its whole
    // launch read, not only this core's share.
    wire [`VX_CFG_CHECKER_TENANTS-1:0] taint_absorb = launch_taint;
`else
    wire [`VX_CFG_CHECKER_TENANTS-1:0] taint_absorb = '0;
`endif
    reg [`VX_CFG_CHECKER_TENANTS-1:0] taint_r;
    always @(posedge clk) begin
        if (reset) begin
            taint_r <= '0;
        end else if (scrub_boundary) begin
            // A scrubbed core starts empty. Responses still arriving now
            // belong to the previous kernel, which has drained: one kernel at
            // a time.
            taint_r <= '0;
        end else begin
            taint_r <= taint_r | taint_raise | taint_absorb;
        end
    end
    wire [`VX_CFG_CHECKER_TENANTS-1:0] taint_stamp = taint_r | taint_absorb;
`ifdef VX_CFG_CHECKER_LAUNCH_TAINT
    assign core_taint     = taint_r;
    assign core_ctx       = stamp_ctx_r;
    assign core_ctx_valid = stamp_ctx_valid_r;
`endif
`endif

    for (genvar i = 0; i < L1_MEM_PORTS; ++i) begin : g_stamp
        assign mem_bus_if[i].req_valid       = l1_out_bus_if[i].req_valid;
        assign mem_bus_if[i].req_data.rw     = l1_out_bus_if[i].req_data.rw;
        assign mem_bus_if[i].req_data.addr   = l1_out_bus_if[i].req_data.addr;
        assign mem_bus_if[i].req_data.data   = l1_out_bus_if[i].req_data.data;
        assign mem_bus_if[i].req_data.byteen = l1_out_bus_if[i].req_data.byteen;
        assign mem_bus_if[i].req_data.tag    = l1_out_bus_if[i].req_data.tag;
        always @(*) begin
            mem_bus_if[i].req_data.attr = l1_out_bus_if[i].req_data.attr;
        `ifdef VX_CFG_CHECKER_TENANT_FROM_LAUNCH
            mem_bus_if[i].req_data.attr[MEM_ATTR_OWNER_OFFS +: MEM_OWNER_WIDTH] = tenant_r;
        `endif
        `ifdef VX_CFG_CHECKER_TAINT_ENABLE
            mem_bus_if[i].req_data.attr[MEM_ATTR_TAINT_OFFS +: `VX_CFG_CHECKER_TENANTS] = taint_stamp;
        `endif
        end
        assign l1_out_bus_if[i].req_ready = mem_bus_if[i].req_ready;
        assign l1_out_bus_if[i].rsp_valid = mem_bus_if[i].rsp_valid;
        assign l1_out_bus_if[i].rsp_data  = mem_bus_if[i].rsp_data;
        assign mem_bus_if[i].rsp_ready    = l1_out_bus_if[i].rsp_ready;
    end
`else
    for (genvar i = 0; i < L1_MEM_PORTS; ++i) begin : g_l1_out
        `ASSIGN_VX_MEM_BUS_IF (mem_bus_if[i], l1_out_bus_if[i]);
    end
`endif

    ///////////////////////////////////////////////////////////////////////////

`ifdef EXT_GFX_ANY_ENABLE
    // Core flush requests fan out to the socket-local gfx caches (tcache,
    // rtcache) and up to the cluster (rcache, ocache); each leg's done is
    // level-held (VX_dcr_flush) so the AND below is race-free.
    VX_dcr_flush_if per_core_cluster_flush_if [`VX_CFG_SOCKET_SIZE]();
    wire [`VX_CFG_SOCKET_SIZE-1:0] per_core_cluster_flush_req;
    wire socket_flush_req = (| per_core_cluster_flush_req);
    assign cluster_flush_if.req = socket_flush_req;

    wire tcache_flush_done_w;
    wire rtcache_flush_done_w;
`ifdef VX_CFG_EXT_TEX_ENABLE
    assign tcache_flush_if.req = socket_flush_req;
    assign tcache_flush_done_w = tcache_flush_if.done;
`else
    assign tcache_flush_done_w = 1'b1;
`endif
`ifdef VX_CFG_EXT_RTU_ENABLE
    assign rtcache_flush_if.req = socket_flush_req;
    assign rtcache_flush_done_w = rtcache_flush_if.done;
`else
    assign rtcache_flush_done_w = 1'b1;
`endif

    for (genvar c = 0; c < `VX_CFG_SOCKET_SIZE; ++c) begin : g_per_core_cluster_flush
        assign per_core_cluster_flush_req[c]      = per_core_cluster_flush_if[c].req;
        assign per_core_cluster_flush_if[c].done  = cluster_flush_if.done & tcache_flush_done_w & rtcache_flush_done_w;
    end
`endif

    // Generate all cores
    for (genvar core_id = 0; core_id < `VX_CFG_SOCKET_SIZE; ++core_id) begin : g_cores
        /*
        wire core_clk;
        wire core_clk_en = reset
                        || per_core_kmu_bus_if[core_id].valid
                        || per_core_dcr_bus_if[core_id].req_valid
                        || per_core_busy[core_id];
        VX_clockgate core_icg (
            .clk_in (clk),
            .en     (core_clk_en),
            .clk_out(core_clk)
        );*/

        VX_core #(
            .CORE_ID  ((SOCKET_ID * `VX_CFG_SOCKET_SIZE) + core_id),
            .INSTANCE_ID (`SFORMATF(("%s-core%0d", INSTANCE_ID, core_id)))
        ) core (
            `SCOPE_IO_BIND  (scope_core + core_id)

            .clk            (clk),
            .reset          (reset),

        `ifdef PERF_ENABLE
            .sysmem_perf    (sysmem_perf_tmp),
        `endif

            .dcr_bus_if     (per_core_dcr_bus_if[core_id]),

            .dcache_bus_if  (per_core_dcache_bus_if[core_id * DCACHE_NUM_REQS +: DCACHE_NUM_REQS]),

            .icache_bus_if  (per_core_icache_bus_if[core_id]),

        `ifdef VX_CFG_EXT_DXA_ENABLE
            .dxa_req_bus_if (per_core_dxa_req_bus_if[core_id]),
            .dxa_lmem_bus_if(per_core_dxa_lmem_bus_if[core_id]),
        `endif

        `ifdef VX_CFG_EXT_TEX_ENABLE
            .tex_bus_if     (per_core_tex_bus_if[core_id]),
        `endif

        `ifdef VX_CFG_EXT_OM_ENABLE
        `endif

        `ifdef VX_CFG_EXT_RASTER_ENABLE
        `endif

        `ifdef VX_CFG_EXT_RTU_ENABLE
            .rtu_bus_if     (per_core_rtu_bus_if[core_id]),
        `endif

        `ifdef VX_CFG_VM_ENABLE
            .mmu_drained    (socket_mmu_drained),
        `endif

        `ifdef EXT_GFX_ANY_ENABLE
            .cluster_flush_if (per_core_cluster_flush_if[core_id]),
        `endif

            .kmu_bus_if     (per_core_kmu_bus_if[core_id]),

            .scrub_req      (core_scrub_req),
            .scrub_done     (core_scrub_done),

            .gbar_bus_if    (per_core_gbar_bus_if[core_id]),

            .busy           (per_core_busy[core_id])
        );
    end

    // Launch liveness: fold this level's launch-link `valid` at both ends into busy
    // combinationally -- the beat presented at the socket input and any beat resident
    // in a per-core output skid -- so an in-transit launch stays visible on the
    // presented cycle. The child (per_core_busy) aggregation stays registered.
    for (genvar i = 0; i < `VX_CFG_SOCKET_SIZE; ++i) begin : g_kmu_link_valid
        assign per_core_kmu_valid[i] = per_core_kmu_bus_if[i].valid;
    end
    wire busy_r;
    `BUFFER_EX(busy_r, dcr_bus_if.req_valid | (|per_core_busy), 1'b1, 1, (`VX_CFG_SOCKET_SIZE > 1));
    assign busy = busy_r | dcr_bus_if.req_valid | kmu_bus_if[0].valid | (|per_core_kmu_valid);

endmodule
