#include <vx_spawn2.h>
#include <vx_intrinsics.h>
#include "common.h"

// Out of line: an inlined per-thread guard loses its divergence handling.
__attribute__((noinline)) static void reader(const kernel_arg_t* a, uint32_t lane, uint32_t lanes) {
	volatile const uint32_t* src = reinterpret_cast<volatile const uint32_t*>(a->src_addr);
	uint32_t acc = 0;
	for (uint32_t w = lane; w < a->words; w += lanes)
		acc += src[w];
	__asm__ volatile ("" :: "r"(acc));
}

__attribute__((noinline)) static void copier(const kernel_arg_t* a, uint32_t lane, uint32_t lanes) {
	for (volatile uint32_t i = 0; i < a->spin; i = i + 1) {}
	volatile const uint32_t* src = reinterpret_cast<volatile const uint32_t*>(a->src_addr);
	volatile uint32_t* dst = reinterpret_cast<volatile uint32_t*>(a->dst_addr);
	for (uint32_t w = lane; w < a->words; w += lanes)
		dst[w] = src[w];
}

__kernel void kernel_main(kernel_arg_t* __UNIFORM__ arg) {
	const uint32_t lanes = vx_num_warps() * vx_num_threads();
	const uint32_t lane  = vx_warp_id() * vx_num_threads() + vx_thread_id();
	if (vx_core_id() == 0)
		reader(arg, lane, lanes);
	else if (vx_core_id() == 1)
		copier(arg, lane, lanes);
}
