#include <vx_spawn2.h>
#include "common.h"

__kernel void kernel_main(kernel_arg_t* __UNIFORM__ arg) {
	uint32_t i = blockIdx.x * blockDim.x + threadIdx.x;
	if (i >= arg->num_points)
		return;
	auto secret = reinterpret_cast<const uint32_t*>(arg->secret_addr);
	if (arg->role == ROLE_A)
		reinterpret_cast<uint32_t*>(arg->aout_addr)[i] = secret[i] ^ KEY;
	else
		reinterpret_cast<uint32_t*>(arg->bout_addr)[i] = secret[i];
}
