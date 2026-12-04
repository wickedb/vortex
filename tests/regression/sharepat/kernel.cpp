#include <vx_spawn2.h>
#include "common.h"

// The host recomputes every prediction in this exact order (see medval).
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
	uint32_t label = arg->lbl_addr ? reinterpret_cast<const uint8_t*>(arg->lbl_addr)[i] : 0u;
	auto pred = reinterpret_cast<uint32_t*>(arg->pred_addr);
	pred[i] = (z1 > z0 ? 1u : 0u) | (label << 1) | (pixsum << 9);
}

static void count(const kernel_arg_t* arg, bool labels_from_lbl) {
	auto pred = reinterpret_cast<const uint32_t*>(arg->pred_addr);
	auto lbl  = reinterpret_cast<const uint8_t*>(arg->lbl_addr);
	uint32_t c[AGG_WORDS] = {};
	for (uint32_t i = 0; i < arg->num_images; ++i) {
		uint32_t w = pred[i], p = RES_PRED(w);
		uint32_t l = labels_from_lbl ? lbl[i] : RES_LABEL(w);
		if (l > 1 || (labels_from_lbl && w == POISON_WORD)) ++c[AGG_INVALID];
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
	switch (arg->role) {
	case ROLE_REDUCE: if (idx == 0) count(arg, false); break;
	case ROLE_SCORE:  if (idx == 0) count(arg, true);  break;
	case ROLE_COPY: {
		auto src = reinterpret_cast<const uint32_t*>(arg->src_addr);
		auto dst = reinterpret_cast<volatile uint32_t*>(arg->dst_addr);
		for (uint32_t k = idx; k < arg->count; k += arg->nthreads)
			dst[k] = src[k];
		break;
	}
	case ROLE_SUM: {      // the consumer: per-thread partial sums of the shared buffer
		auto src = reinterpret_cast<const uint32_t*>(arg->src_addr);
		auto dst = reinterpret_cast<volatile uint32_t*>(arg->dst_addr);
		uint32_t acc = 0;
		for (uint32_t k = idx; k < arg->count; k += arg->nthreads)
			acc += src[k];
		if (idx < arg->nthreads) dst[idx] = acc;
		break;
	}
	default: if (idx < arg->num_images) infer(arg, idx); break;
	}
}
