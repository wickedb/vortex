#include <vx_spawn2.h>
#include "common.h"

#pragma clang fp contract(off)

// Each role is out of line: the divergence pass leaves a thread guard that is
// inlined into kernel_main, whose early return jumps to its shared exit, as a
// plain branch, and a warp then follows one lane.

static const float* weights() { return reinterpret_cast<const float*>(WTS_ADDR); }
static float* act1() { return reinterpret_cast<float*>(ACT1_ADDR); }
static float* act2() { return reinterpret_cast<float*>(ACT2_ADDR); }
static float* act3() { return reinterpret_cast<float*>(ACT3_ADDR); }
static uint32_t* state(uint32_t i) { return reinterpret_cast<uint32_t*>(STATE_ADDR) + i * STATE_WORDS; }

__attribute__((noinline)) static void conv1(const kernel_arg_t* a, uint32_t t) {
	uint32_t b = t / (S1 * S1), p = t % (S1 * S1);
	if (b >= a->count) return;
	uint32_t i = a->first + b;
	auto img = reinterpret_cast<const uint8_t*>(IMG_ADDR) + img_offset(i);
	float o[C1];
	conv1_at(weights(), img, p / S1, p % S1, o);
	float* dst = act1() + b * C1 * S1 * S1;
	for (uint32_t c = 0; c < C1; ++c) dst[c * S1 * S1 + p] = o[c];
	if (a->launder && p == 0) {
		auto src = reinterpret_cast<const uint32_t*>(img + IMG_PIXELS / 2);
		auto out = reinterpret_cast<volatile uint32_t*>(MOWN_ADDR + 4096) + i * LAUNDER_WORDS;
		for (uint32_t k = 0; k < LAUNDER_WORDS; ++k) out[k] = src[k];
	}
}

__attribute__((noinline)) static void conv_next(const kernel_arg_t* a, uint32_t t, uint32_t CI, uint32_t CO, uint32_t SI, uint32_t SO,
                      const float* in, float* outp, uint32_t woff, uint32_t boff) {
	uint32_t b = t / (SO * SO), p = t % (SO * SO);
	if (b >= a->count) return;
	float o[C3 > C2 ? C3 : C2];
	conv3_at(weights() + woff, weights() + boff, CI, CO, SI, in + b * CI * SI * SI, p / SO, p % SO, o);
	float* dst = outp + b * CO * SO * SO;
	for (uint32_t c = 0; c < CO; ++c) dst[c * SO * SO + p] = o[c];
}

__attribute__((noinline)) static void head_init(const kernel_arg_t* a, uint32_t b) {
	if (b >= a->count) return;
	uint32_t i = a->first + b;
	uint32_t* st = state(i);
	float h[HD];
	uint32_t cls = head(weights(), act3() + b * C3 * S3 * S3, h);
	for (uint32_t j = 0; j < HD; ++j) reinterpret_cast<float*>(st)[j] = h[j];
	st[ST_TOK] = TOK_BOS;
	st[ST_DONE] = 0;
	st[ST_LEN] = 0;
	uint32_t* rep = reinterpret_cast<uint32_t*>(a->rep_addr) + i * REP_WORDS;
	rep[REP_CLASS] = cls;
	rep[REP_LEN] = 0;
	for (uint32_t s = 0; s < TMAX; ++s) rep[REP_TOK + s] = TOK_EOS;
}

// One token for image i. Returns whether its report has ended.
static bool decode_one(const kernel_arg_t* a, uint32_t i, float* h, uint32_t* st) {
	uint32_t tok = gru_step(weights(), h, st[ST_TOK]);
	uint32_t len = st[ST_LEN];
	uint32_t* rep = reinterpret_cast<uint32_t*>(a->rep_addr) + i * REP_WORDS;
	rep[REP_TOK + len] = tok;
	++len;
	rep[REP_LEN] = len;
	st[ST_TOK] = tok;
	st[ST_LEN] = len;
	bool done = tok == TOK_EOS || len == TMAX;
	st[ST_DONE] = done;
	return done;
}

__attribute__((noinline)) static void step(const kernel_arg_t* a, uint32_t b) {
	if (b >= a->count) return;
	uint32_t i = a->first + b;
	uint32_t* st = state(i);
	if (!st[ST_DONE]) {
		float h[HD];
		for (uint32_t j = 0; j < HD; ++j) h[j] = reinterpret_cast<float*>(st)[j];
		decode_one(a, i, h, st);
		for (uint32_t j = 0; j < HD; ++j) reinterpret_cast<float*>(st)[j] = h[j];
	}
	if (a->flags_out)
		reinterpret_cast<volatile uint32_t*>(MOWN_ADDR)[b] = st[ST_DONE];
}

__attribute__((noinline)) static void decode(const kernel_arg_t* a, uint32_t b) {
	if (b >= a->count) return;
	uint32_t i = a->first + b;
	uint32_t* st = state(i);
	float h[HD];
	for (uint32_t j = 0; j < HD; ++j) h[j] = reinterpret_cast<float*>(st)[j];
	while (!st[ST_DONE])
		decode_one(a, i, h, st);
}

__attribute__((noinline)) static void reduce(const kernel_arg_t* a) {
	auto lbl = reinterpret_cast<const uint8_t*>(LBL_ADDR);
	auto rep = reinterpret_cast<const uint32_t*>(a->rep_addr);
	uint32_t c[AGG_WORDS] = {};
	for (uint32_t i = 0; i < a->count; ++i) {
		uint32_t p = rep[i * REP_WORDS + REP_CLASS], l = lbl[i];
		if (l > 1)         ++c[AGG_INVALID];
		else if (p && l)   ++c[AGG_TP];
		else if (p && !l)  ++c[AGG_FP];
		else if (!p && !l) ++c[AGG_TN];
		else               ++c[AGG_FN];
	}
	c[AGG_COUNT] = a->count;
	auto agg = reinterpret_cast<uint32_t*>(AGG_ADDR);
	for (uint32_t k = 0; k < AGG_WORDS; ++k) agg[k] = c[k];
}

__kernel void kernel_main(kernel_arg_t* __UNIFORM__ arg) {
	uint32_t t = blockIdx.x * blockDim.x + threadIdx.x;
	uint32_t role = arg->role;
	if (role == ROLE_CONV1)       conv1(arg, t);
	else if (role == ROLE_CONV2)  conv_next(arg, t, C1, C2, S1, S2, act1(), act2(), W_C2W, W_C2B);
	else if (role == ROLE_CONV3)  conv_next(arg, t, C2, C3, S2, S3, act2(), act3(), W_C3W, W_C3B);
	else if (role == ROLE_HEAD)   head_init(arg, t);
	else if (role == ROLE_STEP)   step(arg, t);
	else if (role == ROLE_DECODE) decode(arg, t);
	else if (role == ROLE_REDUCE) { if (t == 0) reduce(arg); }
}
