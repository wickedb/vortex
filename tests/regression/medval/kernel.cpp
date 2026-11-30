#include <vx_spawn2.h>
#include "common.h"

// The host recomputes every prediction in this exact order, so no fused
// multiply-add: each product and sum rounds as it does on the host.
#pragma clang fp contract(off)

static void infer(const kernel_arg_t* arg, uint32_t i) {
	const uint32_t H = arg->hidden;
	auto x  = reinterpret_cast<const uint8_t*>(arg->img_addr) + i * IMG_PIXELS;
	auto W1 = reinterpret_cast<const float*>(arg->wts_addr);
	auto b1 = W1 + H * IMG_PIXELS;
	auto W2 = b1 + H;
	auto b2 = W2 + NUM_CLASSES * H;
	const float inv255 = 1.0f / 255.0f;

	float z0 = b2[0], z1 = b2[1];
	for (uint32_t j = 0; j < H; ++j) {
		const float* w = W1 + j * IMG_PIXELS;
		float acc = b1[j];
		for (uint32_t k = 0; k < IMG_PIXELS; ++k)
			acc += w[k] * (float(x[k]) * inv255);
		float h = acc > 0.0f ? acc : 0.0f;
		z0 += W2[j] * h;
		z1 += W2[H + j] * h;
	}
	uint32_t pixsum = 0;
	for (uint32_t k = 0; k < IMG_PIXELS; ++k)
		pixsum += x[k];
	uint32_t label = reinterpret_cast<const uint8_t*>(arg->lbl_addr)[i];
	auto pred = reinterpret_cast<uint32_t*>(arg->pred_addr);
	pred[i] = (z1 > z0 ? 1u : 0u) | (label << 1) | (pixsum << 9);

	if (arg->launder) {
		auto src = reinterpret_cast<const uint32_t*>(x);
		auto dst = reinterpret_cast<volatile uint32_t*>(arg->mown_addr) + i * LAUNDER_WORDS;
		for (uint32_t k = 0; k < LAUNDER_WORDS; ++k)
			dst[k] = src[k];
	}
}

static void reduce(const kernel_arg_t* arg) {
	auto pred = reinterpret_cast<const uint32_t*>(arg->pred_addr);
	uint32_t c[AGG_WORDS] = {};
	for (uint32_t i = 0; i < arg->num_images; ++i) {
		uint32_t w = pred[i], p = RES_PRED(w), l = RES_LABEL(w);
		if (l > 1)           ++c[AGG_INVALID];
		else if (p && l)     ++c[AGG_TP];
		else if (p && !l)    ++c[AGG_FP];
		else if (!p && !l)   ++c[AGG_TN];
		else                 ++c[AGG_FN];
		c[AGG_PIXSUM] += RES_PIXSUM(w);
	}
	c[AGG_COUNT] = arg->num_images;
	auto agg = reinterpret_cast<uint32_t*>(arg->agg_addr);
	for (uint32_t k = 0; k < AGG_WORDS; ++k)
		agg[k] = c[k];
}

__kernel void kernel_main(kernel_arg_t* __UNIFORM__ arg) {
	uint32_t idx = blockIdx.x * blockDim.x + threadIdx.x;
	if (arg->role == ROLE_REDUCE) {
		if (idx == 0)
			reduce(arg);
	} else if (idx < arg->num_images) {
		infer(arg, idx);
	}
}
