#include <vx_spawn2.h>
#include "common.h"

__kernel void kernel_main(kernel_arg_t* __UNIFORM__ arg) {
	uint32_t idx = blockIdx.x * blockDim.x + threadIdx.x;
	if (idx >= arg->num_points)
		return;
	if (arg->role == ROLE_A) {
		auto src = reinterpret_cast<const uint32_t*>(arg->secret_addr);
		auto dst = reinterpret_cast<uint32_t*>(arg->out_addr);
		dst[idx] = RESULT(src[idx]);
	} else {
		auto src = reinterpret_cast<const uint32_t*>(arg->src_addr);
		auto dst = reinterpret_cast<volatile uint32_t*>(arg->dst_addr);
		dst[idx] = src[idx];
	}
}
