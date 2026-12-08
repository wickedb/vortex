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

// CP -> Vortex GPU bundle. Kept in its own file so Verilator's
// interface-by-filename discovery picks it up from -y include paths.
//
// Carries the DCR request/response pair (request side asserted by the CP's
// VX_cp_dcr_proxy; response captured from Vortex.sv's dcr_rsp outputs)
// plus the KMU launch handshake.
interface VX_cp_gpu_if;

  // DCR request (CP master)
  logic                          dcr_req_valid;
  logic                          dcr_req_rw;
  logic [`VX_DCR_ADDR_BITS-1:0] dcr_req_addr;
  logic [`VX_DCR_DATA_BITS-1:0] dcr_req_data;
  // The queue (tenant) the request is issued for: the command's queue, or
  // the launching queue during a launch-shadow replay (authorship).
  logic [`VX_DCR_ISSUER_BITS-1:0] dcr_req_issuer;
  logic                          dcr_req_ready;

  // DCR response (Vortex master)
  logic                          dcr_rsp_valid;
  logic [`VX_DCR_DATA_BITS-1:0] dcr_rsp_data;

  // KMU launch. `start_ack` is the KMU's acknowledgement of `start`, raised
  // in the cycle the launch first shows in `busy`: it tells the CP that the
  // `busy` it sees from then on is this launch's.
  logic start;
  logic busy;
  logic start_ack;

  // Checker setup outcomes per queue (Vortex's setup_seq/setup_refused):
  // the DCR proxy waits on them after a COMMIT or LEAVE.
  logic [2*`VX_CFG_CHECKER_TENANTS-1:0] setup_seq;
  logic [`VX_CFG_CHECKER_TENANTS-1:0]   setup_refused;

  modport master (
    output dcr_req_valid, dcr_req_rw, dcr_req_addr, dcr_req_data, dcr_req_issuer,
    input  dcr_req_ready, dcr_rsp_valid, dcr_rsp_data, busy, start_ack,
    input  setup_seq, setup_refused,
    output start
  );

  modport slave (
    input  dcr_req_valid, dcr_req_rw, dcr_req_addr, dcr_req_data, dcr_req_issuer,
    output dcr_req_ready, dcr_rsp_valid, dcr_rsp_data, busy, start_ack,
    output setup_seq, setup_refused,
    input  start
  );
endinterface : VX_cp_gpu_if
