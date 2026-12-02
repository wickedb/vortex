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

// Vortex_vcu118 -- Verilog shell for the block design's module reference
// (2019.2 wants a Verilog/VHDL top); the logic is in vx_vcu118_core.sv.
// X_INTERFACE attributes let IP integrator infer the AXI interfaces.

module Vortex_vcu118 #(
    parameter C_M_AXI_DATA_WIDTH = 512,
    parameter C_M_AXI_ADDR_WIDTH = 32,
    parameter C_M_AXI_ID_WIDTH   = 16
) (
    (* X_INTERFACE_PARAMETER = "ASSOCIATED_BUSIF m_axi_mem:s_axi_ctrl, ASSOCIATED_RESET reset" *)
    input  wire clk,
    (* X_INTERFACE_PARAMETER = "POLARITY ACTIVE_HIGH" *)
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
    vx_vcu118_core #(
        .C_M_AXI_DATA_WIDTH (C_M_AXI_DATA_WIDTH),
        .C_M_AXI_ADDR_WIDTH (C_M_AXI_ADDR_WIDTH),
        .C_M_AXI_ID_WIDTH   (C_M_AXI_ID_WIDTH)
    ) core (
        .clk   (clk),
        .reset (reset),
        .m_axi_mem_awvalid  (m_axi_mem_awvalid),
        .m_axi_mem_awready  (m_axi_mem_awready),
        .m_axi_mem_awaddr   (m_axi_mem_awaddr),
        .m_axi_mem_awid     (m_axi_mem_awid),
        .m_axi_mem_awlen    (m_axi_mem_awlen),
        .m_axi_mem_awsize   (m_axi_mem_awsize),
        .m_axi_mem_awburst  (m_axi_mem_awburst),
        .m_axi_mem_awlock   (m_axi_mem_awlock),
        .m_axi_mem_awcache  (m_axi_mem_awcache),
        .m_axi_mem_awprot   (m_axi_mem_awprot),
        .m_axi_mem_awqos    (m_axi_mem_awqos),
        .m_axi_mem_wvalid   (m_axi_mem_wvalid),
        .m_axi_mem_wready   (m_axi_mem_wready),
        .m_axi_mem_wdata    (m_axi_mem_wdata),
        .m_axi_mem_wstrb    (m_axi_mem_wstrb),
        .m_axi_mem_wlast    (m_axi_mem_wlast),
        .m_axi_mem_bvalid   (m_axi_mem_bvalid),
        .m_axi_mem_bready   (m_axi_mem_bready),
        .m_axi_mem_bid      (m_axi_mem_bid),
        .m_axi_mem_bresp    (m_axi_mem_bresp),
        .m_axi_mem_arvalid  (m_axi_mem_arvalid),
        .m_axi_mem_arready  (m_axi_mem_arready),
        .m_axi_mem_araddr   (m_axi_mem_araddr),
        .m_axi_mem_arid     (m_axi_mem_arid),
        .m_axi_mem_arlen    (m_axi_mem_arlen),
        .m_axi_mem_arsize   (m_axi_mem_arsize),
        .m_axi_mem_arburst  (m_axi_mem_arburst),
        .m_axi_mem_arlock   (m_axi_mem_arlock),
        .m_axi_mem_arcache  (m_axi_mem_arcache),
        .m_axi_mem_arprot   (m_axi_mem_arprot),
        .m_axi_mem_arqos    (m_axi_mem_arqos),
        .m_axi_mem_rvalid   (m_axi_mem_rvalid),
        .m_axi_mem_rready   (m_axi_mem_rready),
        .m_axi_mem_rdata    (m_axi_mem_rdata),
        .m_axi_mem_rlast    (m_axi_mem_rlast),
        .m_axi_mem_rid      (m_axi_mem_rid),
        .m_axi_mem_rresp    (m_axi_mem_rresp),
        .s_axi_ctrl_awvalid  (s_axi_ctrl_awvalid),
        .s_axi_ctrl_awready  (s_axi_ctrl_awready),
        .s_axi_ctrl_awaddr   (s_axi_ctrl_awaddr),
        .s_axi_ctrl_wvalid   (s_axi_ctrl_wvalid),
        .s_axi_ctrl_wready   (s_axi_ctrl_wready),
        .s_axi_ctrl_wdata    (s_axi_ctrl_wdata),
        .s_axi_ctrl_wstrb    (s_axi_ctrl_wstrb),
        .s_axi_ctrl_bvalid   (s_axi_ctrl_bvalid),
        .s_axi_ctrl_bready   (s_axi_ctrl_bready),
        .s_axi_ctrl_bresp    (s_axi_ctrl_bresp),
        .s_axi_ctrl_arvalid  (s_axi_ctrl_arvalid),
        .s_axi_ctrl_arready  (s_axi_ctrl_arready),
        .s_axi_ctrl_araddr   (s_axi_ctrl_araddr),
        .s_axi_ctrl_rvalid   (s_axi_ctrl_rvalid),
        .s_axi_ctrl_rready   (s_axi_ctrl_rready),
        .s_axi_ctrl_rdata    (s_axi_ctrl_rdata),
        .s_axi_ctrl_rresp    (s_axi_ctrl_rresp),
        .busy  (busy)
    );
endmodule
