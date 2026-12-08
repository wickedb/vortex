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

// ============================================================================
// vx_vcu118_core -- board harness around the unmodified Vortex_axi: one AXI4
// memory master (to block RAM, later DDR4) and the vx_vcu118_ctrl AXI-Lite
// slave that stands in for rtlsim's host side. Not part of the evaluated
// design; hw/rtl is used as is.
// ============================================================================

module vx_vcu118_core import VX_gpu_pkg::*; #(
    parameter C_M_AXI_DATA_WIDTH = 512,
    parameter C_M_AXI_ADDR_WIDTH = 32,
    parameter C_M_AXI_ID_WIDTH   = 16
) (
    input  wire clk,
    input  wire reset,

    output wire                               m_axi_mem_awvalid,
    input  wire                               m_axi_mem_awready,
    output wire  [C_M_AXI_ADDR_WIDTH-1:0]     m_axi_mem_awaddr,
    output wire  [C_M_AXI_ID_WIDTH-1:0]       m_axi_mem_awid,
    output wire  [7:0]                        m_axi_mem_awlen,
    output wire  [2:0]                        m_axi_mem_awsize,
    output wire  [1:0]                        m_axi_mem_awburst,
    output wire  [1:0]                        m_axi_mem_awlock,
    output wire  [3:0]                        m_axi_mem_awcache,
    output wire  [2:0]                        m_axi_mem_awprot,
    output wire  [3:0]                        m_axi_mem_awqos,
    output wire                               m_axi_mem_wvalid,
    input  wire                               m_axi_mem_wready,
    output wire  [C_M_AXI_DATA_WIDTH-1:0]     m_axi_mem_wdata,
    output wire  [C_M_AXI_DATA_WIDTH/8-1:0]   m_axi_mem_wstrb,
    output wire                               m_axi_mem_wlast,
    input  wire                               m_axi_mem_bvalid,
    output wire                               m_axi_mem_bready,
    input  wire  [C_M_AXI_ID_WIDTH-1:0]       m_axi_mem_bid,
    input  wire  [1:0]                        m_axi_mem_bresp,
    output wire                               m_axi_mem_arvalid,
    input  wire                               m_axi_mem_arready,
    output wire  [C_M_AXI_ADDR_WIDTH-1:0]     m_axi_mem_araddr,
    output wire  [C_M_AXI_ID_WIDTH-1:0]       m_axi_mem_arid,
    output wire  [7:0]                        m_axi_mem_arlen,
    output wire  [2:0]                        m_axi_mem_arsize,
    output wire  [1:0]                        m_axi_mem_arburst,
    output wire  [1:0]                        m_axi_mem_arlock,
    output wire  [3:0]                        m_axi_mem_arcache,
    output wire  [2:0]                        m_axi_mem_arprot,
    output wire  [3:0]                        m_axi_mem_arqos,
    input  wire                               m_axi_mem_rvalid,
    output wire                               m_axi_mem_rready,
    input  wire  [C_M_AXI_DATA_WIDTH-1:0]     m_axi_mem_rdata,
    input  wire                               m_axi_mem_rlast,
    input  wire  [C_M_AXI_ID_WIDTH-1:0]       m_axi_mem_rid,
    input  wire  [1:0]                        m_axi_mem_rresp,

    input  wire                               s_axi_ctrl_awvalid,
    output wire                               s_axi_ctrl_awready,
    input  wire  [7:0]                        s_axi_ctrl_awaddr,
    input  wire                               s_axi_ctrl_wvalid,
    output wire                               s_axi_ctrl_wready,
    input  wire  [31:0]                       s_axi_ctrl_wdata,
    input  wire  [3:0]                        s_axi_ctrl_wstrb,
    output wire                               s_axi_ctrl_bvalid,
    input  wire                               s_axi_ctrl_bready,
    output wire  [1:0]                        s_axi_ctrl_bresp,
    input  wire                               s_axi_ctrl_arvalid,
    output wire                               s_axi_ctrl_arready,
    input  wire  [7:0]                        s_axi_ctrl_araddr,
    output wire                               s_axi_ctrl_rvalid,
    input  wire                               s_axi_ctrl_rready,
    output wire  [31:0]                       s_axi_ctrl_rdata,
    output wire  [1:0]                        s_axi_ctrl_rresp,

    output wire                              busy
);
    // Vortex is held in reset by the board reset or by CTRL.vx_reset.
    wire vx_reset_ctrl;
    reg  vx_reset_r;
    always @(posedge clk) vx_reset_r <= reset | vx_reset_ctrl;

    wire                           dcr_req_valid, dcr_req_rw;
    wire [VX_DCR_ADDR_WIDTH-1:0]   dcr_req_addr;
    wire [VX_DCR_DATA_WIDTH-1:0]   dcr_req_data;
    wire [VX_DCR_ISSUER_WIDTH-1:0] dcr_req_issuer;
    wire                           dcr_rsp_valid;
    wire [VX_DCR_DATA_WIDTH-1:0]   dcr_rsp_data;
    wire                           start, start_ack;
    wire [2*`VX_CFG_CHECKER_TENANTS-1:0] setup_seq;
    wire [`VX_CFG_CHECKER_TENANTS-1:0]   setup_refused;

    vx_vcu118_ctrl #(
        .DCR_ADDR_W   (VX_DCR_ADDR_WIDTH),
        .DCR_DATA_W   (VX_DCR_DATA_WIDTH),
        .DCR_ISSUER_W (VX_DCR_ISSUER_WIDTH),
        .TENANTS      (`VX_CFG_CHECKER_TENANTS)
    ) ctrl (
        .clk (clk),
        .reset (reset),
        .s_axi_awvalid  (s_axi_ctrl_awvalid),
        .s_axi_awready  (s_axi_ctrl_awready),
        .s_axi_awaddr   (s_axi_ctrl_awaddr),
        .s_axi_wvalid   (s_axi_ctrl_wvalid),
        .s_axi_wready   (s_axi_ctrl_wready),
        .s_axi_wdata    (s_axi_ctrl_wdata),
        .s_axi_wstrb    (s_axi_ctrl_wstrb),
        .s_axi_bvalid   (s_axi_ctrl_bvalid),
        .s_axi_bready   (s_axi_ctrl_bready),
        .s_axi_bresp    (s_axi_ctrl_bresp),
        .s_axi_arvalid  (s_axi_ctrl_arvalid),
        .s_axi_arready  (s_axi_ctrl_arready),
        .s_axi_araddr   (s_axi_ctrl_araddr),
        .s_axi_rvalid   (s_axi_ctrl_rvalid),
        .s_axi_rready   (s_axi_ctrl_rready),
        .s_axi_rdata    (s_axi_ctrl_rdata),
        .s_axi_rresp    (s_axi_ctrl_rresp),
        .vx_reset       (vx_reset_ctrl),
        .dcr_req_valid  (dcr_req_valid),
        .dcr_req_rw     (dcr_req_rw),
        .dcr_req_addr   (dcr_req_addr),
        .dcr_req_data   (dcr_req_data),
        .dcr_req_issuer (dcr_req_issuer),
        .dcr_rsp_valid  (dcr_rsp_valid),
        .dcr_rsp_data   (dcr_rsp_data),
        .setup_seq      (setup_seq),
        .setup_refused  (setup_refused),
        .start          (start),
        .busy           (busy),
        .start_ack      (start_ack)
    );

    // Vortex_axi takes per-bank arrays; this harness has one bank.
    wire                              a_awvalid [1];
    wire                              a_awready [1];
    wire [C_M_AXI_ADDR_WIDTH-1:0]     a_awaddr [1];
    wire [C_M_AXI_ID_WIDTH-1:0]       a_awid [1];
    wire [7:0]                        a_awlen [1];
    wire [2:0]                        a_awsize [1];
    wire [1:0]                        a_awburst [1];
    wire [1:0]                        a_awlock [1];
    wire [3:0]                        a_awcache [1];
    wire [2:0]                        a_awprot [1];
    wire [3:0]                        a_awqos [1];
    wire                              a_wvalid [1];
    wire                              a_wready [1];
    wire [C_M_AXI_DATA_WIDTH-1:0]     a_wdata [1];
    wire [C_M_AXI_DATA_WIDTH/8-1:0]   a_wstrb [1];
    wire                              a_wlast [1];
    wire                              a_bvalid [1];
    wire                              a_bready [1];
    wire [C_M_AXI_ID_WIDTH-1:0]       a_bid [1];
    wire [1:0]                        a_bresp [1];
    wire                              a_arvalid [1];
    wire                              a_arready [1];
    wire [C_M_AXI_ADDR_WIDTH-1:0]     a_araddr [1];
    wire [C_M_AXI_ID_WIDTH-1:0]       a_arid [1];
    wire [7:0]                        a_arlen [1];
    wire [2:0]                        a_arsize [1];
    wire [1:0]                        a_arburst [1];
    wire [1:0]                        a_arlock [1];
    wire [3:0]                        a_arcache [1];
    wire [2:0]                        a_arprot [1];
    wire [3:0]                        a_arqos [1];
    wire                              a_rvalid [1];
    wire                              a_rready [1];
    wire [C_M_AXI_DATA_WIDTH-1:0]     a_rdata [1];
    wire                              a_rlast [1];
    wire [C_M_AXI_ID_WIDTH-1:0]       a_rid [1];
    wire [1:0]                        a_rresp [1];
    wire [3:0] a_awregion [1];
    wire [3:0] a_arregion [1];
    `UNUSED_VAR (a_awregion)
    `UNUSED_VAR (a_arregion)

    assign m_axi_mem_awvalid = a_awvalid[0];
    assign a_awready[0] = m_axi_mem_awready;
    assign m_axi_mem_awaddr = a_awaddr[0];
    assign m_axi_mem_awid = a_awid[0];
    assign m_axi_mem_awlen = a_awlen[0];
    assign m_axi_mem_awsize = a_awsize[0];
    assign m_axi_mem_awburst = a_awburst[0];
    assign m_axi_mem_awlock = a_awlock[0];
    assign m_axi_mem_awcache = a_awcache[0];
    assign m_axi_mem_awprot = a_awprot[0];
    assign m_axi_mem_awqos = a_awqos[0];
    assign m_axi_mem_wvalid = a_wvalid[0];
    assign a_wready[0] = m_axi_mem_wready;
    assign m_axi_mem_wdata = a_wdata[0];
    assign m_axi_mem_wstrb = a_wstrb[0];
    assign m_axi_mem_wlast = a_wlast[0];
    assign a_bvalid[0] = m_axi_mem_bvalid;
    assign m_axi_mem_bready = a_bready[0];
    assign a_bid[0] = m_axi_mem_bid;
    assign a_bresp[0] = m_axi_mem_bresp;
    assign m_axi_mem_arvalid = a_arvalid[0];
    assign a_arready[0] = m_axi_mem_arready;
    assign m_axi_mem_araddr = a_araddr[0];
    assign m_axi_mem_arid = a_arid[0];
    assign m_axi_mem_arlen = a_arlen[0];
    assign m_axi_mem_arsize = a_arsize[0];
    assign m_axi_mem_arburst = a_arburst[0];
    assign m_axi_mem_arlock = a_arlock[0];
    assign m_axi_mem_arcache = a_arcache[0];
    assign m_axi_mem_arprot = a_arprot[0];
    assign m_axi_mem_arqos = a_arqos[0];
    assign a_rvalid[0] = m_axi_mem_rvalid;
    assign m_axi_mem_rready = a_rready[0];
    assign a_rdata[0] = m_axi_mem_rdata;
    assign a_rlast[0] = m_axi_mem_rlast;
    assign a_rid[0] = m_axi_mem_rid;
    assign a_rresp[0] = m_axi_mem_rresp;

    Vortex_axi #(
        .AXI_DATA_WIDTH (C_M_AXI_DATA_WIDTH),
        .AXI_ADDR_WIDTH (C_M_AXI_ADDR_WIDTH),
        .AXI_TID_WIDTH  (C_M_AXI_ID_WIDTH),
        .AXI_NUM_BANKS  (1)
    ) vortex (
        .clk            (clk),
        .reset          (vx_reset_r),
        .m_axi_awvalid   (a_awvalid),
        .m_axi_awready   (a_awready),
        .m_axi_awaddr    (a_awaddr),
        .m_axi_awid      (a_awid),
        .m_axi_awlen     (a_awlen),
        .m_axi_awsize    (a_awsize),
        .m_axi_awburst   (a_awburst),
        .m_axi_awlock    (a_awlock),
        .m_axi_awcache   (a_awcache),
        .m_axi_awprot    (a_awprot),
        .m_axi_awqos     (a_awqos),
        .m_axi_wvalid    (a_wvalid),
        .m_axi_wready    (a_wready),
        .m_axi_wdata     (a_wdata),
        .m_axi_wstrb     (a_wstrb),
        .m_axi_wlast     (a_wlast),
        .m_axi_bvalid    (a_bvalid),
        .m_axi_bready    (a_bready),
        .m_axi_bid       (a_bid),
        .m_axi_bresp     (a_bresp),
        .m_axi_arvalid   (a_arvalid),
        .m_axi_arready   (a_arready),
        .m_axi_araddr    (a_araddr),
        .m_axi_arid      (a_arid),
        .m_axi_arlen     (a_arlen),
        .m_axi_arsize    (a_arsize),
        .m_axi_arburst   (a_arburst),
        .m_axi_arlock    (a_arlock),
        .m_axi_arcache   (a_arcache),
        .m_axi_arprot    (a_arprot),
        .m_axi_arqos     (a_arqos),
        .m_axi_rvalid    (a_rvalid),
        .m_axi_rready    (a_rready),
        .m_axi_rdata     (a_rdata),
        .m_axi_rlast     (a_rlast),
        .m_axi_rid       (a_rid),
        .m_axi_rresp     (a_rresp),
        .m_axi_awregion (a_awregion),
        .m_axi_arregion (a_arregion),
        .dcr_req_valid  (dcr_req_valid),
        .dcr_req_rw     (dcr_req_rw),
        .dcr_req_addr   (dcr_req_addr),
        .dcr_req_data   (dcr_req_data),
        .dcr_req_issuer (dcr_req_issuer),
        .dcr_rsp_valid  (dcr_rsp_valid),
        .dcr_rsp_data   (dcr_rsp_data),
        .setup_seq      (setup_seq),
        .setup_refused  (setup_refused),
        .start          (start),
        .busy           (busy),
        .start_ack      (start_ack)
    );

endmodule
