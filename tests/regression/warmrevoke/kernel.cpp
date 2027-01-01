#include <vx_spawn2.h>
#include <vx_intrinsics.h>
#include "common.h"

// One task per hardware thread, each walking its own stride.
__kernel void kernel_main(kernel_arg_t* __UNIFORM__ arg) {
	uint32_t idx = blockIdx.x * blockDim.x + threadIdx.x;
	uint32_t np  = arg->num_points;
	auto secret  = reinterpret_cast<volatile uint32_t*>(arg->secret_addr);
	auto filler  = reinterpret_cast<volatile uint32_t*>(arg->filler_addr);
	auto probe   = reinterpret_cast<uint32_t*>(arg->probe_addr);
	auto sink    = reinterpret_cast<uint32_t*>(arg->sink_addr);

	uint32_t n = arg->words;
	for (uint32_t i = idx; i < n; i += np) probe[i] = secret[i];

	uint32_t acc = 0, f = arg->filler_words;
	// Every task reads the whole filler, one word per 64 B line, so each core's
	// L1 is overwritten however the tasks were placed.
	for (uint32_t i = 0; i < f; i += 16) acc += filler[i];
	sink[idx] = acc;
}
