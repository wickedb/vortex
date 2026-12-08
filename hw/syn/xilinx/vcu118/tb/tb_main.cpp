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
// usage: tb <script.vxh>   (host-script format below main's comment)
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
#include <sstream>
#include <cstdlib>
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
  R_CYC_HI = 0x24, R_RUN_CYC = 0x28, R_DCR_WRS = 0x2C, R_SETUP_SEQ = 0x30,
  R_SETUP_REF = 0x34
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
// Host script (.vxh): the same file the board's vx_host.tcl executes over
// JTAG-to-AXI. One op per line, '#' comments, numbers in C syntax.
//
//   reset 1|0               CTRL.vx_reset (hold / release Vortex)
//   wait N                  idle N cycles (the board host ignores it)
//   load ADDR FILE          binary file into device memory
//   zero ADDR LEN           clear device memory
//   w32 ADDR VAL            32-bit device-memory write
//   coutinit                clear the COUT ring indices (Device::vx_init)
//   dcrw ADDR VAL [ISSUER]  DCR write through the bridge; skipped if ISSUER is held
//   commit ISSUER [ignore]  the checker's BUF_COMMIT from ISSUER, then wait for
//                           its outcome (SETUP_SEQ moves). Refused, ISSUER is
//                           held, as the command processor holds a queue: its
//                           later dcrw and start are skipped. With `ignore`
//                           the refusal is only logged.
//   dcrr ADDR TAG [EXPECT]  DCR read through the bridge
//   start [TENANT]          launch pulse; skipped if TENANT is held
//   waitidle [MAXCYC]       poll STATUS.busy until it rises and falls; drain COUT
//                           (nothing to wait for after a skipped start)
//   flush NCORES            cache-flush DCR read for cores 0..NCORES-1
//   expect32 ADDR VAL       32-bit device-memory read, compared
//   exitcode [EXPECT]       read VX_MEM_IO_EXIT_CODE, compared (default 0)
//   dump ADDR LEN FILE      device memory to a file
//   print TEXT...           echo
//
// Exit status: 0 when every expectation held, 1 otherwise; 2+ for errors.
// ---------------------------------------------------------------------------
static uint64_t num(const std::string& t) { return std::stoull(t, nullptr, 0); }

int main(int argc, char** argv) {
  Verilated::commandArgs(argc, argv);
  if (argc < 2) { std::cerr << "usage: tb <script.vxh>\n"; return 2; }
  std::string script = argv[1];
  std::string dir = script.find('/') == std::string::npos ? "." : script.substr(0, script.rfind('/'));
  std::ifstream in(script);
  if (!in) { std::cerr << "tb: cannot open " << script << "\n"; return 2; }

  Tb tb;
  tb.reset();
  uint32_t id = tb.lite_read(R_ID);
  if (id != 0x56583138) { std::cerr << "tb: bad ID 0x" << std::hex << id << "\n"; return 3; }

  int failures = 0, lineno = 0;
  uint32_t held = 0;          // tenants whose claim was refused
  bool skipped_start = false;
  auto is_held = [&](uint64_t tenant) { return tenant < 32 && ((held >> tenant) & 1); };
  std::string line;
  while (std::getline(in, line)) {
    ++lineno;
    auto h = line.find('#'); if (h != std::string::npos) line.resize(h);
    std::istringstream ls(line);
    std::vector<std::string> t; std::string w;
    while (ls >> w) t.push_back(w);
    if (t.empty()) continue;
    const std::string& op = t[0];
    auto need = [&](size_t n) {
      if (t.size() < n) { std::cerr << "tb: " << script << ":" << lineno << ": '" << op << "' needs " << n - 1 << " args\n"; std::exit(2); }
    };
    if (op == "reset") { need(2); tb.lite_write(R_CTRL, num(t[1]) ? 1 : 0); }
    else if (op == "wait") { need(2); for (uint64_t i = 0, n = num(t[1]); i < n; ++i) tb.tick(); }
    else if (op == "load") {
      need(3);
      std::string f = t[2][0] == '/' ? t[2] : dir + "/" + t[2];
      std::ifstream b(f, std::ios::binary);
      if (!b) { std::cerr << "tb: cannot open " << f << "\n"; return 2; }
      std::vector<uint8_t> img((std::istreambuf_iterator<char>(b)), {});
      tb.mem.write(img.data(), num(t[1]), img.size());
      std::cout << "tb: load " << img.size() << " bytes at " << t[1] << "\n";
    }
    else if (op == "zero") { need(3); std::vector<uint8_t> z(num(t[2]), 0); tb.mem.write(z.data(), num(t[1]), z.size()); }
    else if (op == "w32") { need(3); uint32_t v = num(t[2]); tb.mem.write(&v, num(t[1]), 4); }
    else if (op == "coutinit") { tb.cout_init(); }
    else if (op == "dcrw") {
      need(3);
      uint64_t iss = t.size() > 3 ? num(t[3]) : 0;
      if (!is_held(iss)) tb.dcr_write(num(t[1]), num(t[2]), iss);
    }
    else if (op == "commit") {
      need(2);
      uint32_t iss = num(t[1]);
      bool ignore = t.size() > 2 && t[2] == "ignore";
      if (is_held(iss)) continue;
      uint32_t seq0 = (tb.lite_read(R_SETUP_SEQ) >> (2 * iss)) & 3;
      tb.dcr_write(VX_DCR_CHECKER_BUF_COMMIT, 1, iss);
      uint64_t polls = 0;
      while (((tb.lite_read(R_SETUP_SEQ) >> (2 * iss)) & 3) == seq0) {
        if (++polls > 1000000) { std::cerr << "tb: commit by tenant " << iss << " never resolved\n"; return 6; }
      }
      bool refused = (tb.lite_read(R_SETUP_REF) >> iss) & 1;
      std::cout << "tb: commit by tenant " << iss << ": " << (refused ? "REFUSED" : "installed")
                << (refused ? (ignore ? " (ignored)" : ", tenant held") : "") << "\n";
      if (refused && !ignore) held |= 1u << iss;
    }
    else if (op == "dcrr") {
      need(3);
      uint32_t v = tb.dcr_read(num(t[1]), num(t[2]));
      if (t.size() > 3 && v != num(t[3])) {
        std::cout << "tb: FAIL dcrr " << t[1] << " = 0x" << std::hex << v << ", expected " << t[3] << std::dec << "\n"; ++failures;
      }
    }
    else if (op == "start") {
      skipped_start = t.size() > 1 && is_held(num(t[1]));
      if (skipped_start) std::cout << "tb: start skipped, tenant " << t[1] << " is held\n";
      else tb.lite_write(R_CTRL, 2);
    }
    else if (op == "waitidle" && skipped_start) { }
    else if (op == "waitidle") {
      uint64_t maxc = t.size() > 1 ? num(t[1]) : 50000000ull;
      tb.set_drain(2000);
      bool seen = false; uint64_t t0 = tb.cycle;
      while (tb.cycle - t0 < maxc) {
        uint32_t st = tb.lite_read(R_STATUS);
        if (st & 1) seen = true; else if (seen) break;
        if (!seen && tb.cycle - t0 > 100000) break;
      }
      tb.set_drain(0); tb.cout_drain();
      // Same rule as vx_host.tcl, whose polls can miss a short run entirely.
      if (!seen && (tb.lite_read(R_STATUS) & 3) == 2) {
        std::cout << "tb: run finished before the first busy poll (start_ack seen)\n";
        seen = true;
      }
      if (!seen) { std::cerr << "tb: busy never rose\n"; return 4; }
      if (tb.cycle - t0 >= maxc) { std::cerr << "tb: timeout after " << maxc << " cycles\n"; return 5; }
      std::cout << "tb: run done, RUN_CYCLES=" << tb.lite_read(R_RUN_CYC)
                << " start_ack=" << ((tb.lite_read(R_STATUS) >> 1) & 1) << "\n";
    }
    else if (op == "flush") { need(2); for (uint32_t c = 0; c < num(t[1]); ++c) tb.dcr_read(VX_DCR_BASE_CACHE_FLUSH, c); }
    else if (op == "expect32") {
      need(3); uint32_t v = 0; tb.mem.read(&v, num(t[1]), 4);
      if (v != (uint32_t)num(t[2])) {
        std::cout << "tb: FAIL expect32 " << t[1] << " = 0x" << std::hex << v << ", expected " << t[2] << std::dec << "\n"; ++failures;
      }
    }
    else if (op == "exitcode") {
      int32_t v = 0; tb.mem.read(&v, VX_MEM_IO_EXIT_CODE, 4);
      int32_t e = t.size() > 1 ? (int32_t)num(t[1]) : 0;
      std::cout << "tb: exit code " << v << "\n";
      if (v != e) { std::cout << "tb: FAIL exit code, expected " << e << "\n"; ++failures; }
    }
    else if (op == "dump") {
      need(4); std::vector<uint8_t> b(num(t[2])); tb.mem.read(b.data(), num(t[1]), b.size());
      std::string f = t[3][0] == '/' ? t[3] : dir + "/" + t[3];
      std::ofstream o(f, std::ios::binary); o.write((const char*)b.data(), b.size());
    }
    else if (op == "print") { std::cout << "tb: " << line.substr(line.find("print") + 6) << "\n"; }
    else { std::cerr << "tb: " << script << ":" << lineno << ": unknown op '" << op << "'\n"; return 2; }
  }
  std::cout << "tb: DCR writes " << tb.lite_read(R_DCR_WRS) << ", cycles " << tb.cycle
            << ", DECERR beats " << tb.decerr << ", " << (failures ? "FAILED" : "PASSED") << "\n";
  return failures ? 1 : 0;
}
