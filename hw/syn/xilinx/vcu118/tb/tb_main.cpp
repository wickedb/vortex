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
// Pre-board testbench for the VCU118 harness (Vortex_vcu118).
//
// Models what the block design gives Vortex on the board -- three memory
// windows on the default map (LOW, CODE, STACK) behind one AXI4 slave, DECERR
// elsewhere -- and plays the host the way the board's JTAG-to-AXI Tcl will:
// every DCR write, the start pulse, busy polling and the cache-flush reads go
// through the vx_vcu118_ctrl AXI-Lite registers, never through Vortex's ports.
// The DCR sequence is sim/rtlsim/main.cpp's.
//
// usage: tb <kernel.bin> [max_cycles]
//   loads the flat image at 0x80000000, runs it, drains COUT, flushes the
//   caches, and exits with the kernel's exit code (VX_MEM_IO_EXIT_CODE).
// ============================================================================

#include "VVortex_vcu118.h"
#include <verilated.h>
#include <VX_types.h>
#include <VX_config.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

#ifndef LOW_KB
#define LOW_KB 1024
#endif
#ifndef CODE_KB
#define CODE_KB 2048
#endif
#ifndef STACK_KB
#define STACK_KB 512
#endif

static constexpr uint64_t LOW_BASE   = 0x00000000ull, LOW_SIZE   = LOW_KB * 1024ull;
static constexpr uint64_t CODE_BASE  = 0x80000000ull, CODE_SIZE  = CODE_KB * 1024ull;
static constexpr uint64_t STACK_SIZE = STACK_KB * 1024ull, STACK_BASE = 0x100000000ull - STACK_SIZE;

static constexpr int BEAT = 64; // 512-bit AXI data

// ---- control register map (vx_vcu118_ctrl.sv) ----
enum : uint32_t {
  R_ID = 0x00, R_CTRL = 0x04, R_STATUS = 0x08, R_DCR_ADDR = 0x0C, R_DCR_DATA = 0x10,
  R_DCR_ISSUER = 0x14, R_DCR_CMD = 0x18, R_DCR_RSP = 0x1C, R_CYC_LO = 0x20,
  R_CYC_HI = 0x24, R_RUN_CYC = 0x28, R_DCR_WRS = 0x2C
};

// ---------------------------------------------------------------------------
struct Memory {
  std::vector<uint8_t> low, code, stack;
  Memory() : low(LOW_SIZE, 0), code(CODE_SIZE, 0), stack(STACK_SIZE, 0) {}
  uint8_t* at(uint64_t a) {
    if (a >= LOW_BASE && a < LOW_BASE + LOW_SIZE)       return &low[a - LOW_BASE];
    if (a >= CODE_BASE && a < CODE_BASE + CODE_SIZE)    return &code[a - CODE_BASE];
    if (a >= STACK_BASE && a < STACK_BASE + STACK_SIZE) return &stack[a - STACK_BASE];
    return nullptr;
  }
  void read(void* dst, uint64_t a, size_t n) {
    for (size_t i = 0; i < n; ++i) { auto p = at(a + i); ((uint8_t*)dst)[i] = p ? *p : 0; }
  }
  void write(const void* src, uint64_t a, size_t n) {
    for (size_t i = 0; i < n; ++i) { auto p = at(a + i); if (p) *p = ((const uint8_t*)src)[i]; }
  }
};

// ---------------------------------------------------------------------------
class Tb {
public:
  Tb() : top_(new VVortex_vcu118) {}
  ~Tb() { top_->final(); delete top_; }

  Memory mem;
  uint64_t cycle = 0;
  uint64_t decerr = 0;

  void reset(int n = 16) {
    top_->reset = 1;
    idle_inputs();
    for (int i = 0; i < n; ++i) tick();
    top_->reset = 0;
    tick();
  }

  // One cycle: outputs of the DUT are stable after the low-phase eval; the
  // slave drives its outputs, handshakes are sampled, then the clock rises
  // and the slave's state advances on what was sampled.
  void tick() {
    top_->clk = 0; top_->eval();
    axi_slave_drive();
    top_->eval();
    axi_slave_sample();
    top_->clk = 1; top_->eval();
    axi_slave_commit();
    ++cycle;
    if (drain_every_ && (cycle % drain_every_) == 0) cout_drain();
  }

  // ---- AXI-Lite master: one transaction at a time, as JTAG-to-AXI ----
  void lite_write(uint32_t addr, uint32_t data) {
    top_->s_axi_ctrl_awvalid = 1; top_->s_axi_ctrl_awaddr = addr;
    top_->s_axi_ctrl_wvalid  = 1; top_->s_axi_ctrl_wdata  = data; top_->s_axi_ctrl_wstrb = 0xF;
    top_->s_axi_ctrl_bready  = 1;
    bool aw = false, w = false;
    for (int g = 0; g < 1000; ++g) {
      top_->eval();
      bool aw_fire = !aw && top_->s_axi_ctrl_awready;
      bool w_fire  = !w  && top_->s_axi_ctrl_wready;
      tick();
      if (aw_fire) { aw = true; top_->s_axi_ctrl_awvalid = 0; }
      if (w_fire)  { w  = true; top_->s_axi_ctrl_wvalid  = 0; }
      if (aw && w) break;
    }
    for (int g = 0; g < 1000; ++g) {
      top_->eval();
      bool b = top_->s_axi_ctrl_bvalid;
      tick();
      if (b) break;
    }
    top_->s_axi_ctrl_bready = 0;
  }

  uint32_t lite_read(uint32_t addr) {
    top_->s_axi_ctrl_arvalid = 1; top_->s_axi_ctrl_araddr = addr; top_->s_axi_ctrl_rready = 1;
    for (int g = 0; g < 1000; ++g) {
      top_->eval();
      bool fire = top_->s_axi_ctrl_arready;
      tick();
      if (fire) break;
    }
    top_->s_axi_ctrl_arvalid = 0;
    uint32_t v = 0;
    for (int g = 0; g < 1000; ++g) {
      top_->eval();
      if (top_->s_axi_ctrl_rvalid) { v = top_->s_axi_ctrl_rdata; tick(); break; }
      tick();
    }
    top_->s_axi_ctrl_rready = 0;
    return v;
  }

  // ---- host operations, through the control registers only ----
  void dcr_write(uint32_t addr, uint32_t value, uint32_t issuer = 0) {
    lite_write(R_DCR_ADDR, addr);
    lite_write(R_DCR_DATA, value);
    lite_write(R_DCR_ISSUER, issuer);
    lite_write(R_DCR_CMD, 1);
  }
  uint32_t dcr_read(uint32_t addr, uint32_t tag, uint64_t max_poll = 10000000) {
    lite_write(R_DCR_ADDR, addr);
    lite_write(R_DCR_DATA, tag);
    lite_write(R_DCR_CMD, 2);
    for (uint64_t i = 0; i < max_poll; ++i)
      if (lite_read(R_STATUS) & 4) return lite_read(R_DCR_RSP);
    std::cerr << "tb: DCR read 0x" << std::hex << addr << " timed out" << std::dec << "\n";
    return 0xFFFFFFFF;
  }

  void cout_init() {
    std::vector<uint8_t> z(VX_MEM_IO_COUT_SLOTS * 4, 0);
    const uint64_t data = VX_MEM_IO_COUT_ADDR + uint64_t(VX_MEM_IO_COUT_SLOTS) * 8;
    mem.write(z.data(), VX_MEM_IO_COUT_ADDR, z.size());
    mem.write(z.data(), VX_MEM_IO_COUT_ADDR + VX_MEM_IO_COUT_SLOTS * 4, z.size());
    mem.write(z.data(), data + uint64_t(VX_MEM_IO_COUT_SLOTS) * VX_MEM_IO_COUT_RING, z.size());
  }
  // Same ring protocol as sim/common/cout_drainer.cpp.
  void cout_drain() {
    constexpr uint32_t S = VX_MEM_IO_COUT_SLOTS, RING = VX_MEM_IO_COUT_RING;
    const uint64_t WR = VX_MEM_IO_COUT_ADDR, RD = WR + S * 4, DATA = WR + S * 8;
    uint32_t wr[S]; mem.read(wr, WR, sizeof(wr));
    bool adv = false;
    for (uint32_t s = 0; s < S; ++s) {
      if (wr[s] == rd_[s]) continue;
      uint32_t n = wr[s] - rd_[s]; if (n > RING) n = RING;
      char d[RING]; mem.read(d, DATA + uint64_t(s) * RING, RING);
      for (uint32_t i = 0; i < n; ++i) {
        char c = d[(rd_[s] + i) & (RING - 1)];
        line_[s].push_back(c);
        if (c == '\n') { std::cout << "#" << s << ": " << line_[s] << std::flush; line_[s].clear(); }
      }
      rd_[s] = wr[s]; adv = true;
    }
    if (adv) mem.write(rd_.data(), RD, sizeof(uint32_t) * S);
  }
  void set_drain(uint64_t every) { drain_every_ = every; }

private:
  VVortex_vcu118* top_;

  // ---- AXI4 slave state (one-beat-per-cycle, fixed latency) ----
  struct RdBurst { uint64_t addr; uint32_t id; int beats; int size; bool err; uint64_t ready_at; };
  struct WrBurst { uint64_t addr; uint32_t id; int beats; int size; bool err; };
  std::deque<RdBurst> rq_;
  std::deque<WrBurst> wq_;
  std::deque<std::pair<uint32_t, bool>> bq_;
  static constexpr int LAT = 8;

  std::array<uint32_t, VX_MEM_IO_COUT_SLOTS> rd_{};
  std::array<std::string, VX_MEM_IO_COUT_SLOTS> line_{};
  uint64_t drain_every_ = 0;

  void idle_inputs() {
    top_->m_axi_mem_awready = 0; top_->m_axi_mem_wready = 0; top_->m_axi_mem_arready = 0;
    top_->m_axi_mem_rvalid = 0;  top_->m_axi_mem_bvalid = 0;
    top_->s_axi_ctrl_awvalid = 0; top_->s_axi_ctrl_wvalid = 0; top_->s_axi_ctrl_bready = 0;
    top_->s_axi_ctrl_arvalid = 0; top_->s_axi_ctrl_rready = 0;
  }

  bool mapped(uint64_t a) { return mem.at(a) != nullptr; }

  // sampled this cycle
  bool s_aw_ = false, s_w_ = false, s_ar_ = false, s_r_ = false, s_b_ = false;
  uint64_t s_awaddr_ = 0, s_araddr_ = 0; uint32_t s_awid_ = 0, s_arid_ = 0;
  int s_awlen_ = 0, s_arlen_ = 0, s_awsize_ = 0, s_arsize_ = 0;
  uint8_t s_wdata_[BEAT]; uint64_t s_wstrb_ = 0; bool s_wlast_ = false;

  void axi_slave_drive() {
    top_->m_axi_mem_awready = wq_.size() < 8;
    top_->m_axi_mem_arready = rq_.size() < 16;
    top_->m_axi_mem_wready  = !wq_.empty();
    if (!rq_.empty() && rq_.front().ready_at <= cycle) {
      auto& r = rq_.front();
      top_->m_axi_mem_rvalid = 1;
      top_->m_axi_mem_rid    = r.id;
      top_->m_axi_mem_rlast  = (r.beats == 1);
      top_->m_axi_mem_rresp  = r.err ? 3 : 0;
      uint8_t buf[BEAT] = {0};
      if (!r.err) mem.read(buf, r.addr & ~uint64_t(BEAT - 1), BEAT);
      for (int w = 0; w < BEAT / 4; ++w) {
        uint32_t v; std::memcpy(&v, buf + 4 * w, 4);
        top_->m_axi_mem_rdata[w] = v;
      }
    } else {
      top_->m_axi_mem_rvalid = 0;
    }
    if (!bq_.empty()) {
      top_->m_axi_mem_bvalid = 1;
      top_->m_axi_mem_bid    = bq_.front().first;
      top_->m_axi_mem_bresp  = bq_.front().second ? 3 : 0;
    } else {
      top_->m_axi_mem_bvalid = 0;
    }
  }

  void axi_slave_sample() {
    s_aw_ = top_->m_axi_mem_awvalid && top_->m_axi_mem_awready;
    s_ar_ = top_->m_axi_mem_arvalid && top_->m_axi_mem_arready;
    s_w_  = top_->m_axi_mem_wvalid  && top_->m_axi_mem_wready;
    s_r_  = top_->m_axi_mem_rvalid  && top_->m_axi_mem_rready;
    s_b_  = top_->m_axi_mem_bvalid  && top_->m_axi_mem_bready;
    if (s_aw_) { s_awaddr_ = top_->m_axi_mem_awaddr; s_awid_ = top_->m_axi_mem_awid;
                 s_awlen_ = top_->m_axi_mem_awlen; s_awsize_ = top_->m_axi_mem_awsize; }
    if (s_ar_) { s_araddr_ = top_->m_axi_mem_araddr; s_arid_ = top_->m_axi_mem_arid;
                 s_arlen_ = top_->m_axi_mem_arlen; s_arsize_ = top_->m_axi_mem_arsize; }
    if (s_w_) {
      for (int w = 0; w < BEAT / 4; ++w) { uint32_t v = top_->m_axi_mem_wdata[w]; std::memcpy(s_wdata_ + 4 * w, &v, 4); }
      s_wstrb_ = top_->m_axi_mem_wstrb; s_wlast_ = top_->m_axi_mem_wlast;
    }
  }

  void axi_slave_commit() {
    if (s_r_) {
      auto& r = rq_.front();
      if (r.err) ++decerr;
      r.addr += (1ull << r.size);
      if (--r.beats == 0) rq_.pop_front();
    }
    if (s_b_) bq_.pop_front();
    if (s_w_) {
      auto& w = wq_.front();
      uint64_t base = w.addr & ~uint64_t(BEAT - 1);
      if (!w.err)
        for (int i = 0; i < BEAT; ++i)
          if ((s_wstrb_ >> i) & 1) mem.write(&s_wdata_[i], base + i, 1);
      w.addr += (1ull << w.size);
      if (--w.beats == 0 || s_wlast_) {
        if (w.err) ++decerr;
        bq_.push_back({w.id, w.err});
        wq_.pop_front();
      }
    }
    if (s_aw_) wq_.push_back({s_awaddr_, s_awid_, s_awlen_ + 1, s_awsize_, !mapped(s_awaddr_)});
    if (s_ar_) rq_.push_back({s_araddr_, s_arid_, s_arlen_ + 1, s_arsize_, !mapped(s_araddr_), cycle + LAT});
  }
};

// ---------------------------------------------------------------------------
int main(int argc, char** argv) {
  Verilated::commandArgs(argc, argv);
  if (argc < 2) { std::cerr << "usage: tb <kernel.bin> [max_cycles]\n"; return 2; }
  uint64_t max_cycles = argc > 2 ? std::stoull(argv[2]) : 50000000ull;

  Tb tb;
  {
    std::ifstream f(argv[1], std::ios::binary);
    if (!f) { std::cerr << "tb: cannot open " << argv[1] << "\n"; return 2; }
    std::vector<uint8_t> img((std::istreambuf_iterator<char>(f)), {});
    if (img.size() > CODE_SIZE) { std::cerr << "tb: image larger than CODE window\n"; return 2; }
    tb.mem.write(img.data(), CODE_BASE, img.size());
    std::cout << "tb: loaded " << img.size() << " bytes at 0x80000000\n";
  }
  tb.cout_init();

  tb.reset();
  uint32_t id = tb.lite_read(R_ID);
  if (id != 0x56583138) { std::cerr << "tb: bad ID 0x" << std::hex << id << "\n"; return 3; }

  // Release Vortex from reset and give it VX_CFG_RESET_DELAY-ish cycles.
  tb.lite_write(R_CTRL, 0);
  for (int i = 0; i < 64; ++i) tb.tick();

  // sim/rtlsim/main.cpp's DCR sequence, through the bridge.
  const uint64_t startup = 0x80000000ull;
  tb.dcr_write(VX_DCR_KMU_STARTUP_ADDR0, startup & 0xffffffff);
  tb.dcr_write(VX_DCR_KMU_STARTUP_ARG0, 0);
  tb.dcr_write(VX_DCR_KMU_STARTUP_ARG1, 0);
  tb.dcr_write(VX_DCR_KMU_GRID_DIM_X, 1);
  tb.dcr_write(VX_DCR_KMU_GRID_DIM_Y, 1);
  tb.dcr_write(VX_DCR_KMU_GRID_DIM_Z, 1);
  tb.dcr_write(VX_DCR_KMU_BLOCK_DIM_X, 1);
  tb.dcr_write(VX_DCR_KMU_BLOCK_DIM_Y, 1);
  tb.dcr_write(VX_DCR_KMU_BLOCK_DIM_Z, 1);
  tb.dcr_write(VX_DCR_KMU_LMEM_SIZE, 0);
  tb.dcr_write(VX_DCR_KMU_BLOCK_SIZE, 1);
  tb.dcr_write(VX_DCR_KMU_WARP_STEP_X, VX_CFG_NUM_THREADS);
  tb.dcr_write(VX_DCR_KMU_WARP_STEP_Y, 0);
  tb.dcr_write(VX_DCR_KMU_WARP_STEP_Z, 0);
  tb.dcr_write(VX_DCR_KMU_CLUSTER_DIM_X, 1);
  tb.dcr_write(VX_DCR_KMU_CLUSTER_DIM_Y, 1);
  tb.dcr_write(VX_DCR_KMU_CLUSTER_DIM_Z, 1);
  uint32_t nwr = tb.lite_read(R_DCR_WRS);
  std::cout << "tb: " << nwr << " DCR writes issued through the bridge\n";

  // Launch and wait, polling STATUS as the board host would.
  tb.set_drain(2000);
  tb.lite_write(R_CTRL, 2);
  bool seen_busy = false;
  uint64_t t0 = tb.cycle;
  while (tb.cycle - t0 < max_cycles) {
    uint32_t st = tb.lite_read(R_STATUS);
    if (st & 1) seen_busy = true;
    else if (seen_busy) break;
    if (!seen_busy && tb.cycle - t0 > 100000) break; // no-work bound, as rtlsim
  }
  tb.set_drain(0);
  tb.cout_drain();
  if (!seen_busy) { std::cerr << "tb: busy never rose\n"; return 4; }
  if (tb.cycle - t0 >= max_cycles) { std::cerr << "tb: timeout after " << max_cycles << " cycles\n"; return 5; }
  uint32_t run = tb.lite_read(R_RUN_CYC);
  uint32_t ack = tb.lite_read(R_STATUS) & 2;
  std::cout << "tb: run finished, RUN_CYCLES=" << run << " start_ack=" << (ack ? 1 : 0) << "\n";

  // Flush the caches (DCR reads through the bridge), then read the exit code.
  for (uint32_t cid = 0; cid < VX_CFG_NUM_CORES * VX_CFG_NUM_CLUSTERS; ++cid)
    tb.dcr_read(VX_DCR_BASE_CACHE_FLUSH, cid);
  int32_t exitcode = 0;
  tb.mem.read(&exitcode, VX_MEM_IO_EXIT_CODE, 4);
  std::cout << "tb: exit code " << exitcode << ", total cycles " << tb.cycle
            << ", DECERR beats " << tb.decerr << "\n";
  return exitcode;
}
