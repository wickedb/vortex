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

#pragma once

#include "memory.h"
#include "cache.h"
#include "constants.h"
#include "cluster.h"
#include "kmu.h"
#include "sec/checker.h"
#include "sec/mem_checker.h"

namespace vortex {

class ProcessorImpl {
public:
  struct PerfStats {
    Cache::PerfStats l3cache;
    Memory::PerfStats memsim;
#ifdef VX_CFG_VM_ENABLE
    Ptw::PerfStats ptw;
#endif
    uint64_t mem_reads = 0;
    uint64_t mem_writes = 0;
    uint64_t mem_latency = 0;
  };

  ProcessorImpl();
  ~ProcessorImpl();

  // Emits the checker counters (VX_CHECKER_STATS=1) at most once per object.
  // Normally called from ~ProcessorImpl, but also registered with atexit():
  // a host that never releases the device — PoCL does not, so every OpenCL
  // workload under tests/opencl exits with the Processor still alive — would
  // otherwise produce no counters at all, and §8.4 requires reading
  // claims_rejected / claims_aliased before a run's protection can be trusted.
  void dump_checker_stats();

  void attach_ram(RAM* mem);

  void reset();

  int run();

  // Single-cycle step; see Processor::cycle() doc. Lazily initializes
  // (resets + starts KMU) on the first call after construction or
  // after reset() has been invoked.
  bool cycle();

  // `issuer` is the command-processor queue (tenant) that sent the write.
  int dcr_write(uint32_t addr, uint32_t value, uint32_t issuer = 0);

  int dcr_read(uint32_t addr, uint32_t tag, uint32_t* value);

  // A checker COMMIT or LEAVE from queue `issuer`: issued, and returned once
  // the checker has resolved it. True when it was refused. Never refused
  // when no checker is built.
  bool setup_write(uint32_t addr, uint32_t value, uint32_t issuer);

  // The checker on the command processor's device path (D7): judges one
  // device line a CP command moves for queue `issuer`. Proceeds when no
  // checker is built. See MemChecker::cp_authorize.
  bool cp_authorize(uint64_t addr, bool is_write, uint32_t issuer,
                    uint32_t* taint, bool to_host);

  PerfStats perf_stats() const;

  Kmu& kmu()       { return *kmu_; }

  // The pre-send hook slot on Memory is owned by the pass-through checker, so
  // an external telemetry consumer (the SST backend) is chained behind it
  // rather than replacing it. Both observers see every request; neither can
  // perturb one, since the hook signature is const-ref by design.
  void set_mem_telemetry_hook(Memory::PreSendHook hook) {
    mem_telemetry_hook_ = std::move(hook);
  }

  // Pass-through checker (Phase 1): observes every request crossing the
  // LLC→DRAM boundary. Zero functional effect.
  const Checker& checker() const { return checker_; }

  // Inline checker (Phase 2+): only constructed when VX_CHECKER is set in the
  // environment. Null otherwise, in which case l3cache_ binds straight to
  // memsim_ exactly as upstream.
  const MemChecker* mem_checker() const { return mem_checker_.get(); }

  // Functional backing store (device physical memory). Exposed so the raster
  // early-Z stage can read the committed depth buffer synchronously during its
  // walk (a peek, not a substitute for the cycle-modeled ocache path).
  RAM* ram() const { return ram_; }

  bool any_running() const;

  class Core* get_first_core() const;

  // Drain dirty data from caches (write-back path) all the way to DRAM.
  // Walks L1 dcaches → L2 → L3, ticking the simulator between phases so
  // each level's evictions reach the next before that level itself flushes.
  void flush_caches();

  // At a launch: the kernel-change scrub if it crosses a scrub boundary (T8).
  void scrub_boundary();

private:

  // A grid-less launch is a delegated draw launch: the KMU walks no CTAs and
  // the frame kick is forwarded to every cluster's raster engine instead.
  void forward_delegated_launch();

  // True once the device walker has latched a page fault.
  bool mmu_fault_pending() const;

  // Guards dump_checker_stats() against emitting twice when both the
  // destructor and the atexit hook fire.
  bool        checker_stats_dumped_ = false;

  Kmu::Ptr    kmu_;
  std::vector<Cluster::Ptr> clusters_;
  Memory::Ptr memsim_;
#ifdef VX_CFG_VM_ENABLE
  uint64_t    mmu_satp_ = 0;    // assembled from the two DCR halves
  // Device-level walker: one Ptw serves every cluster's L2 TLB, its PTE
  // fetches riding the LLC.
  Ptw::Ptr    dev_ptw_;
  PtwMux::Ptr dev_ptw_mux_;
#endif
  RAM*        ram_ = nullptr;   // functional backing store (set by attach_ram)
  Cache::Ptr l3cache_;
  Checker     checker_;
  MemChecker::Ptr mem_checker_;
  Memory::PreSendHook mem_telemetry_hook_;
  uint64_t perf_mem_reads_;
  uint64_t perf_mem_writes_;
  uint64_t perf_mem_latency_;
  uint64_t perf_mem_pending_reads_;
  // Tracks whether cycle() has done its first-call init (reset +
  // kmu_->start()). reset() clears it so a back-to-back kernel launch
  // via cycle() re-dispatches the KMU.
  bool is_cycle_initialized_;
};

}
