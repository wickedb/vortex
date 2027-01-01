#include <vx_spawn2.h>
#include "common.h"
__kernel void kernel_main(kernel_arg_t* __UNIFORM__ arg) {
	if (blockIdx.x * blockDim.x + threadIdx.x != 0)
		return;
	uint32_t v = *reinterpret_cast<volatile uint32_t*>(arg->src_addr);
	*reinterpret_cast<volatile uint32_t*>(arg->joint_addr) = v;  // lands: H co-owns it
	*reinterpret_cast<volatile uint32_t*>(arg->own_addr) = v;    // refused once tainted
	for (uint32_t i = 0; i < v; ++i)
		__asm__ volatile("nop");
}
