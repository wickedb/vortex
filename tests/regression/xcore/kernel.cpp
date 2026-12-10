#include <vx_spawn2.h>
#include <vx_intrinsics.h>
#include <vx_barrier.h>
#include "common.h"

// One warp per block, every warp of both cores resident: each round, all of
// them meet at the global barrier. Rounds 0 and 1 send a known 0 and 1, so
// core 1 can place its threshold between them.
__kernel void kernel_main(kernel_arg_t* __UNIFORM__ arg) {
  vortex::gbarrier bar(0);
  const uint32_t cid  = vx_core_id();
  const bool     lead = (vx_warp_id() == 0) && (vx_thread_id() == 0);

  uint32_t secret = 0;
  if (cid == 0 && lead)
    secret = *reinterpret_cast<volatile uint32_t*>(arg->secret_addr);

  uint32_t word = 0, t0 = 0, t1 = 0;
  for (uint32_t r = 0; r < arg->bits + 2; ++r) {
    const uint32_t bit = (r == 0) ? 0 : (r == 1) ? 1 : (secret >> (r - 2)) & 1;
    if (cid == 0 && lead && bit) {
      const uint32_t s = csr_read(VX_CSR_MCYCLE);
      while (uint32_t(csr_read(VX_CSR_MCYCLE)) - s < arg->delay) {}
    }
    const uint32_t start = csr_read(VX_CSR_MCYCLE);
    bar.arrive_and_wait();
    const uint32_t dt = uint32_t(csr_read(VX_CSR_MCYCLE)) - start;
    if (cid == 1 && lead) {
      if (r == 0)      t0 = dt;
      else if (r == 1) t1 = dt;
      else if (dt > (t0 + t1) / 2) word |= 1u << (r - 2);
    }
  }

  if (cid == 1 && lead) {
    auto out = reinterpret_cast<uint32_t*>(arg->out_addr);
    out[0] = word;
    out[1] = t0;
    out[2] = t1;
  }
}
