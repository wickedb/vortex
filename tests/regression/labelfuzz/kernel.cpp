#include <vx_spawn2.h>
#include <vx_intrinsics.h>
#include "common.h"

__kernel void kernel_main(kernel_arg_t* __UNIFORM__ arg) {
	if (threadIdx.x != 0)
		return;
	const uint32_t b = blockIdx.x;
	const uint32_t n = arg->n[b];
	auto list = reinterpret_cast<const access_t*>(arg->list[b]);
	auto out  = reinterpret_cast<volatile uint32_t*>(arg->out[b]);
	uint32_t acc = 0;
	for (uint32_t i = 0; i < n; ++i) {
		auto p = reinterpret_cast<volatile uint32_t*>(list[i].addr);
		if (list[i].op == OP_READ) {
			uint32_t v = *p;
			out[i] = v;
			acc += v;
		} else {
			// Depends on every earlier read, so it cannot leave the core
			// before their data (and taint) has arrived.
			uint32_t v = list[i].wtag + acc;
			*p = v;
			out[i] = v;
		}
	}
	out[n]     = (uint32_t)vx_core_id();
	out[n + 1] = arg->step;
}
