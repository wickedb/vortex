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

// ============================================================================
// vx_vcu118_ctrl -- AXI-Lite control registers for the VCU118 proof-of-concept
// board harness. Board harness only: it is not part of the evaluated design
// (hw/rtl is untouched), it stands in for the host side of sim/rtlsim's
// processor.cpp, and it drives Vortex_axi's ports exactly as rtlsim does:
//
//   * a DCR write is a one-cycle req_valid pulse with rw=1 and the issuer
//     (tenant / command queue) alongside; a DCR read is the same pulse with
//     rw=0, data=tag, issuer=0, and the response is caught on rsp_valid;
//   * a launch is a one-cycle start pulse; busy covers the run.
//
// A JTAG-to-AXI master in the block design is the only client, so one
// outstanding transaction per channel is enough.
//
// Register map (32-bit, byte addresses):
//   0x00 ID          R   0x56583138 ("VX18")
//   0x04 CTRL        RW  bit0 vx_reset (level, resets to 1: Vortex held in reset)
//                    W   bit1 start (self-clearing one-cycle pulse)
//   0x08 STATUS      R   bit0 busy, bit1 start_ack seen since the last start,
//                        bit2 DCR read response captured since the last read
//   0x0C DCR_ADDR    RW
//   0x10 DCR_DATA    RW  (write data, or the tag of a read)
//   0x14 DCR_ISSUER  RW
//   0x18 DCR_CMD     W   1 = issue a DCR write, 2 = issue a DCR read
//   0x1C DCR_RSP     R   data of the last DCR read response
//   0x20 CYCLES_LO   R   free-running cycle counter; reading LO latches HI
//   0x24 CYCLES_HI   R
//   0x28 RUN_CYCLES  R   cycles from the last start pulse to busy falling
//   0x2C DCR_WRITES  R   DCR writes issued since reset (replay sanity check)
//   0x30 SETUP_SEQ   R   per tenant t, bits [2t+1:2t]: the checker's count of
//                        t's resolved COMMIT/LEAVE writes (mod 4)
//   0x34 SETUP_REFUSED R per tenant t, bit t: t's latest one was refused
// ============================================================================

module vx_vcu118_ctrl #(
    parameter DCR_ADDR_W   = 12,
    parameter DCR_DATA_W   = 32,
    parameter DCR_ISSUER_W = 3,
    parameter TENANTS      = 8
) (
    input  wire                     clk,
    input  wire                     reset,

    input  wire                     s_axi_awvalid,
    output wire                     s_axi_awready,
    input  wire [7:0]               s_axi_awaddr,
    input  wire                     s_axi_wvalid,
    output wire                     s_axi_wready,
    input  wire [31:0]              s_axi_wdata,
    input  wire [3:0]               s_axi_wstrb,
    output wire                     s_axi_bvalid,
    input  wire                     s_axi_bready,
    output wire [1:0]               s_axi_bresp,
    input  wire                     s_axi_arvalid,
    output wire                     s_axi_arready,
    input  wire [7:0]               s_axi_araddr,
    output wire                     s_axi_rvalid,
    input  wire                     s_axi_rready,
    output wire [31:0]              s_axi_rdata,
    output wire [1:0]               s_axi_rresp,

    output wire                     vx_reset,

    output reg                      dcr_req_valid,
    output reg                      dcr_req_rw,
    output reg [DCR_ADDR_W-1:0]     dcr_req_addr,
    output reg [DCR_DATA_W-1:0]     dcr_req_data,
    output reg [DCR_ISSUER_W-1:0]   dcr_req_issuer,
    input  wire                     dcr_rsp_valid,
    input  wire [DCR_DATA_W-1:0]    dcr_rsp_data,

    input  wire [2*TENANTS-1:0]     setup_seq,
    input  wire [TENANTS-1:0]       setup_refused,

    output reg                      start,
    input  wire                     busy,
    input  wire                     start_ack
);
    localparam [31:0] ID_VALUE = 32'h56583138;

    localparam [7:0] A_ID = 8'h00, A_CTRL = 8'h04, A_STATUS = 8'h08,
                     A_DCR_ADDR = 8'h0C, A_DCR_DATA = 8'h10, A_DCR_ISSUER = 8'h14,
                     A_DCR_CMD = 8'h18, A_DCR_RSP = 8'h1C, A_CYC_LO = 8'h20,
                     A_CYC_HI = 8'h24, A_RUN_CYC = 8'h28, A_DCR_WRS = 8'h2C,
                     A_SETUP_SEQ = 8'h30, A_SETUP_REF = 8'h34;

    // ---- write channel: take AW and W independently, then answer B ----
    reg        aw_full, w_full, b_pending;
    reg [7:0]  aw_addr;
    reg [31:0] w_data;

    assign s_axi_awready = ~aw_full & ~b_pending;
    assign s_axi_wready  = ~w_full  & ~b_pending;
    assign s_axi_bvalid  = b_pending;
    assign s_axi_bresp   = 2'b00;

    wire do_write = aw_full & w_full & ~b_pending;

    // ---- registers ----
    reg                    vx_reset_r;
    reg [DCR_ADDR_W-1:0]   r_dcr_addr;
    reg [DCR_DATA_W-1:0]   r_dcr_data;
    reg [DCR_ISSUER_W-1:0] r_dcr_issuer;
    reg [DCR_DATA_W-1:0]   r_dcr_rsp;
    reg                    rsp_seen, ack_seen;
    reg [63:0]             cycles;
    reg [31:0]             cyc_hi_latch;
    reg [31:0]             run_cycles, run_ctr;
    reg                    running, busy_seen;
    reg [31:0]             dcr_writes;

    assign vx_reset = vx_reset_r;

    always @(posedge clk) begin
        if (reset) begin
            aw_full <= 1'b0; w_full <= 1'b0; b_pending <= 1'b0;
            aw_addr <= '0;   w_data <= '0;
            vx_reset_r    <= 1'b1;
            r_dcr_addr    <= '0; r_dcr_data <= '0; r_dcr_issuer <= '0;
            r_dcr_rsp     <= '0;
            rsp_seen      <= 1'b0; ack_seen <= 1'b0;
            dcr_req_valid <= 1'b0; dcr_req_rw <= 1'b0;
            dcr_req_addr  <= '0;   dcr_req_data <= '0; dcr_req_issuer <= '0;
            start         <= 1'b0;
            running       <= 1'b0; busy_seen <= 1'b0;
            run_ctr       <= '0;   run_cycles <= '0;
            dcr_writes    <= '0;
        end else begin
            // one-cycle pulses
            dcr_req_valid <= 1'b0;
            start         <= 1'b0;

            if (s_axi_awvalid && s_axi_awready) begin aw_full <= 1'b1; aw_addr <= s_axi_awaddr; end
            if (s_axi_wvalid  && s_axi_wready)  begin w_full  <= 1'b1; w_data  <= s_axi_wdata;  end
            if (b_pending && s_axi_bready) b_pending <= 1'b0;

            if (do_write) begin
                aw_full   <= 1'b0;
                w_full    <= 1'b0;
                b_pending <= 1'b1;
                case (aw_addr)
                    A_CTRL: begin
                        vx_reset_r <= w_data[0];
                        if (w_data[1]) begin
                            start     <= 1'b1;
                            ack_seen  <= 1'b0;
                            running   <= 1'b1;
                            busy_seen <= 1'b0;
                            run_ctr   <= '0;
                        end
                    end
                    A_DCR_ADDR:   r_dcr_addr   <= w_data[DCR_ADDR_W-1:0];
                    A_DCR_DATA:   r_dcr_data   <= w_data[DCR_DATA_W-1:0];
                    A_DCR_ISSUER: r_dcr_issuer <= w_data[DCR_ISSUER_W-1:0];
                    A_DCR_CMD: begin
                        if (w_data[1:0] == 2'd1) begin
                            dcr_req_valid  <= 1'b1;
                            dcr_req_rw     <= 1'b1;
                            dcr_req_addr   <= r_dcr_addr;
                            dcr_req_data   <= r_dcr_data;
                            dcr_req_issuer <= r_dcr_issuer;
                            dcr_writes     <= dcr_writes + 32'd1;
                        end else if (w_data[1:0] == 2'd2) begin
                            dcr_req_valid  <= 1'b1;
                            dcr_req_rw     <= 1'b0;
                            dcr_req_addr   <= r_dcr_addr;
                            dcr_req_data   <= r_dcr_data;
                            dcr_req_issuer <= '0;
                            rsp_seen       <= 1'b0;
                        end
                    end
                    default:;
                endcase
            end

            if (dcr_rsp_valid) begin
                r_dcr_rsp <= dcr_rsp_data;
                rsp_seen  <= 1'b1;
            end
            if (start_ack) ack_seen <= 1'b1;

            // run timer: start pulse -> busy rises -> busy falls
            if (running) begin
                run_ctr <= run_ctr + 32'd1;
                if (busy) busy_seen <= 1'b1;
                if (busy_seen && ~busy) begin
                    running    <= 1'b0;
                    run_cycles <= run_ctr;
                end
            end
        end
    end

    always @(posedge clk) begin
        if (reset) cycles <= '0;
        else       cycles <= cycles + 64'd1;
    end

    // ---- read channel ----
    reg        r_pending;
    reg [31:0] r_data;
    assign s_axi_arready = ~r_pending;
    assign s_axi_rvalid  = r_pending;
    assign s_axi_rdata   = r_data;
    assign s_axi_rresp   = 2'b00;

    always @(posedge clk) begin
        if (reset) begin
            r_pending    <= 1'b0;
            r_data       <= '0;
            cyc_hi_latch <= '0;
        end else begin
            if (r_pending && s_axi_rready) r_pending <= 1'b0;
            if (s_axi_arvalid && s_axi_arready) begin
                r_pending <= 1'b1;
                case (s_axi_araddr)
                    A_ID:         r_data <= ID_VALUE;
                    A_CTRL:       r_data <= {31'd0, vx_reset_r};
                    A_STATUS:     r_data <= {29'd0, rsp_seen, ack_seen, busy};
                    A_DCR_ADDR:   r_data <= 32'(r_dcr_addr);
                    A_DCR_DATA:   r_data <= 32'(r_dcr_data);
                    A_DCR_ISSUER: r_data <= 32'(r_dcr_issuer);
                    A_DCR_RSP:    r_data <= 32'(r_dcr_rsp);
                    A_CYC_LO: begin
                        r_data       <= cycles[31:0];
                        cyc_hi_latch <= cycles[63:32];
                    end
                    A_CYC_HI:     r_data <= cyc_hi_latch;
                    A_RUN_CYC:    r_data <= run_cycles;
                    A_DCR_WRS:    r_data <= dcr_writes;
                    A_SETUP_SEQ:  r_data <= 32'(setup_seq);
                    A_SETUP_REF:  r_data <= 32'(setup_refused);
                    default:      r_data <= 32'hDEADBEEF;
                endcase
            end
        end
    end

    wire unused_ok = &{1'b0, s_axi_wstrb};
    `ifdef VERILATOR
    /* verilator lint_off UNUSED */ wire _unused = unused_ok; /* verilator lint_on UNUSED */
    `endif
endmodule
