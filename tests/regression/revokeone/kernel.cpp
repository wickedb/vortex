#include <vx_spawn2.h>
#include <vx_intrinsics.h>
#include "common.h"

__kernel void kernel_main(kernel_arg_t* __UNIFORM__ arg) {
	uint32_t idx = blockIdx.x * blockDim.x + threadIdx.x;
	if (idx >= arg->num_granules * WORDS_PER_GRANULE)
		return;
	uint32_t g = idx / WORDS_PER_GRANULE, w = idx % WORDS_PER_GRANULE;
	auto src = reinterpret_cast<volatile uint32_t*>(arg->base + g * arg->granule);
	reinterpret_cast<uint32_t*>(arg->probe_addr)[idx] = src[w];
}
