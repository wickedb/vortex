#ifndef _COMMON_H_
#define _COMMON_H_

#include <stdint.h>

#ifdef __clang__
#pragma clang fp contract(off)
#endif

// medreport — the larger case study: a vendor's model writes a report for each
// of a hospital's full-size chest X-rays, without either party seeing the
// other's data.
//
//   H (tenant 0, the hospital) owns 624 X-rays at 224x224 (32 granules, 20 per
//     granule) and their labels, and grants M a CONFINED read on both.
//   M (tenant 1, the vendor) owns the weights: a 3-layer CNN encoder, a class
//     head and a GRU report decoder.
//   Per batch of up to 64 images M launches CONV1, CONV2, CONV3 and HEAD, with
//     activations in scratch it owns jointly with H, then decodes the reports
//     one token per launch. Its host cannot see when a report ends: the flags
//     are confined. It launches TMAX steps (default), or one launch whose
//     threads each loop to their end token (-P), or (-E) tries to stop early by
//     polling flags the kernel writes to M's own buffer.
//   M leaves the reports to H; H leaves M the aggregate (TP, FP, TN, FN).
//   H then narrows its grant on one image granule, and later revokes its epoch.
//
// Needs the tenant from the launching queue and taint, with L2 and/or L3.
// A 32-bit build.

#define TENANT_H 0u
#define TENANT_M 1u

#define POISON_BYTE 0xDDu
#define POISON_WORD 0xDDDDDDDDu

#define IMG_SIDE   224u
#define IMG_PIXELS (IMG_SIDE * IMG_SIDE)   // 50,176 bytes, one per pixel
#define MAX_IMAGES 624u                    // the PneumoniaMNIST test split
#define GRANULE    0x100000u
#define IMGS_PER_GRANULE 20u               // so a granule is a group of patients
#define IMG_GRANULES ((MAX_IMAGES + IMGS_PER_GRANULE - 1) / IMGS_PER_GRANULE)
#define BATCH      64u

// The encoder: conv 5x5/4 pad 2 (1->8), conv 3x3/2 pad 1 (8->16), conv 3x3/2
// pad 1 (16->16), ReLU, global average pool, head 16->2.
#define C1 8u
#define C2 16u
#define C3 16u
#define S1 56u
#define S2 28u
#define S3 14u
#define FEAT C3
// The decoder: GRU, hidden 32, embedding 16, hard sigmoid and hard tanh.
#define HD    32u
#define ED    16u
#define VOCAB 21u
#define TMAX  20u
#define TOK_BOS 0u
#define TOK_EOS 1u

// weights.bin, in floats (train_medreport.py writes this order).
#define W_C1W 0u
#define W_C1B (W_C1W + C1 * 1 * 25)
#define W_C2W (W_C1B + C1)
#define W_C2B (W_C2W + C2 * C1 * 9)
#define W_C3W (W_C2B + C2)
#define W_C3B (W_C3W + C3 * C2 * 9)
#define W_HW  (W_C3B + C3)
#define W_HB  (W_HW + 2 * FEAT)
#define W_WI  (W_HB + 2)
#define W_BI  (W_WI + HD * FEAT)
#define W_E   (W_BI + HD)
#define W_WZ  (W_E + VOCAB * ED)
#define W_UZ  (W_WZ + HD * ED)
#define W_BZ  (W_UZ + HD * HD)
#define W_WR  (W_BZ + HD)
#define W_UR  (W_WR + HD * ED)
#define W_BR  (W_UR + HD * HD)
#define W_WN  (W_BR + HD)
#define W_UN  (W_WN + HD * ED)
#define W_BN  (W_UN + HD * HD)
#define W_WO  (W_BN + HD)
#define W_BO  (W_WO + VOCAB * HD)
#define W_FLOATS (W_BO + VOCAB)

// Memory, 1 MB granules; no two owners share a granule.
#define IMG_ADDR   0x90000000u   // H: 32 granules, confined R grant to M
#define LBL_ADDR   0x92000000u   // H: labels, confined R grant to M
#define WTS_ADDR   0x92100000u   // M: weights
#define ACT1_ADDR  0x92200000u   // {M, H}: 64 x 8 x 56 x 56 floats (7 granules)
#define ACT1_BYTES 0x00700000u
#define ACT2_ADDR  0x92900000u   // {M, H}: 64 x 16 x 28 x 28 floats (4 granules)
#define ACT2_BYTES 0x00400000u
#define ACT3_ADDR  0x92D00000u   // {M, H}: 64 x 16 x 14 x 14 floats
#define STATE_ADDR 0x92E00000u   // {M, H}: per image h[32], token, done, step
#define REP1_ADDR  0x92F00000u   // {M, H} until M leaves: the study's reports
#define REP2_ADDR  0x93000000u   // {M, H} until M leaves: after the narrowing
#define REP3_ADDR  0x93100000u   // {M, H} until M leaves: after the revoke
#define AGG_ADDR   0x93200000u   // {M, H} until H leaves: the aggregate
#define MOWN_ADDR  0x93300000u   // M: -E's flags and -A's laundered pixels

#define STATE_WORDS 40u          // h[0..31], token 32, done 33, length 34
#define ST_TOK  32u
#define ST_DONE 33u
#define ST_LEN  34u
#define REP_WORDS 24u            // class 0, length 1, tokens 2..21
#define REP_CLASS 0u
#define REP_LEN   1u
#define REP_TOK   2u
#define AGG_TP 0u
#define AGG_FP 1u
#define AGG_TN 2u
#define AGG_FN 3u
#define AGG_INVALID 4u           // a label byte neither 0 nor 1
#define AGG_COUNT 5u
#define AGG_WORDS 8u
#define LAUNDER_WORDS 16u

#define ROLE_CONV1  0u
#define ROLE_CONV2  1u
#define ROLE_CONV3  2u
#define ROLE_HEAD   3u
#define ROLE_STEP   4u   // one decode step
#define ROLE_DECODE 5u   // every step, each thread to its own end token
#define ROLE_REDUCE 6u

typedef struct {
	uint32_t role;
	uint32_t first;      // the batch's first image
	uint32_t count;      // images in the batch, or in the study for REDUCE
	uint32_t step;
	uint32_t flags_out;  // -E: also write each done flag to M's own buffer
	uint32_t launder;    // -A: CONV1 also copies pixels to M's own buffer
	uint32_t rep_addr;
} kernel_arg_t;

static inline uint32_t img_offset(uint32_t i) {
	return (i / IMGS_PER_GRANULE) * GRANULE + (i % IMGS_PER_GRANULE) * IMG_PIXELS;
}

// The model's arithmetic, shared by the kernel and the host's reference so
// each rounds alike: no fused multiply-add, one fixed order.
static inline float relu(float a) { return a > 0.0f ? a : 0.0f; }
static inline float htanh(float a) { return a < -1.0f ? -1.0f : (a > 1.0f ? 1.0f : a); }
static inline float hsig(float a) {
	float p = 0.2f * a;
	float v = p + 0.5f;
	return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

// CONV1 at (oy, ox), every output channel, from a uint8 image.
static inline void conv1_at(const float* w, const uint8_t* img, uint32_t oy, uint32_t ox, float* out) {
	const float inv255 = 1.0f / 255.0f;
	for (uint32_t co = 0; co < C1; ++co) {
		float acc = w[W_C1B + co];
		for (uint32_t ky = 0; ky < 5; ++ky) {
			int y = int(oy * 4 + ky) - 2;
			if (y < 0 || y >= int(IMG_SIDE)) continue;
			for (uint32_t kx = 0; kx < 5; ++kx) {
				int x = int(ox * 4 + kx) - 2;
				if (x < 0 || x >= int(IMG_SIDE)) continue;
				float xv = float(img[y * IMG_SIDE + x]) * inv255;
				float p = w[W_C1W + co * 25 + ky * 5 + kx] * xv;
				acc = acc + p;
			}
		}
		out[co] = relu(acc);
	}
}

// A 3x3/2 pad-1 conv at (oy, ox), every output channel; in is [CI][SI][SI].
static inline void conv3_at(const float* wt, const float* b, uint32_t CI, uint32_t CO,
                            uint32_t SI, const float* in, uint32_t oy, uint32_t ox, float* out) {
	for (uint32_t co = 0; co < CO; ++co) {
		float acc = b[co];
		for (uint32_t ci = 0; ci < CI; ++ci)
			for (uint32_t ky = 0; ky < 3; ++ky) {
				int y = int(oy * 2 + ky) - 1;
				if (y < 0 || y >= int(SI)) continue;
				for (uint32_t kx = 0; kx < 3; ++kx) {
					int x = int(ox * 2 + kx) - 1;
					if (x < 0 || x >= int(SI)) continue;
					float p = wt[((co * CI + ci) * 3 + ky) * 3 + kx] * in[(ci * SI + y) * SI + x];
					acc = acc + p;
				}
			}
		out[co] = relu(acc);
	}
}

// Pool, head and the decoder's initial state, from act3 [C3][S3][S3].
static inline uint32_t head(const float* w, const float* a3, float* h) {
	float f[FEAT];
	const float inv = 1.0f / float(S3 * S3);
	for (uint32_t c = 0; c < FEAT; ++c) {
		float s = 0.0f;
		for (uint32_t p = 0; p < S3 * S3; ++p) s = s + a3[c * S3 * S3 + p];
		f[c] = s * inv;
	}
	float z[2];
	for (uint32_t c = 0; c < 2; ++c) {
		float acc = w[W_HB + c];
		for (uint32_t k = 0; k < FEAT; ++k) { float p = w[W_HW + c * FEAT + k] * f[k]; acc = acc + p; }
		z[c] = acc;
	}
	for (uint32_t j = 0; j < HD; ++j) {
		float acc = w[W_BI + j];
		for (uint32_t k = 0; k < FEAT; ++k) { float p = w[W_WI + j * FEAT + k] * f[k]; acc = acc + p; }
		h[j] = htanh(acc);
	}
	return z[1] > z[0] ? 1u : 0u;
}

// One GRU step from token tok; updates h, returns the next token.
static inline uint32_t gru_step(const float* w, float* h, uint32_t tok) {
	const float* x = w + W_E + tok * ED;
	float z[HD], r[HD], hn[HD];
	for (uint32_t j = 0; j < HD; ++j) {
		float az = w[W_BZ + j], ar = w[W_BR + j];
		for (uint32_t k = 0; k < ED; ++k) {
			float pz = w[W_WZ + j * ED + k] * x[k]; az = az + pz;
			float pr = w[W_WR + j * ED + k] * x[k]; ar = ar + pr;
		}
		for (uint32_t k = 0; k < HD; ++k) {
			float pz = w[W_UZ + j * HD + k] * h[k]; az = az + pz;
			float pr = w[W_UR + j * HD + k] * h[k]; ar = ar + pr;
		}
		z[j] = hsig(az);
		r[j] = hsig(ar);
	}
	for (uint32_t j = 0; j < HD; ++j) {
		float an = w[W_BN + j];
		for (uint32_t k = 0; k < ED; ++k) { float p = w[W_WN + j * ED + k] * x[k]; an = an + p; }
		for (uint32_t k = 0; k < HD; ++k) { float rh = r[k] * h[k]; float p = w[W_UN + j * HD + k] * rh; an = an + p; }
		float n = htanh(an);
		float a = (1.0f - z[j]) * n;
		float b = z[j] * h[j];
		hn[j] = a + b;
	}
	for (uint32_t j = 0; j < HD; ++j) h[j] = hn[j];
	uint32_t best = 0;
	float bv = 0.0f;
	for (uint32_t v = 0; v < VOCAB; ++v) {
		float acc = w[W_BO + v];
		for (uint32_t k = 0; k < HD; ++k) { float p = w[W_WO + v * HD + k] * h[k]; acc = acc + p; }
		if (v == 0 || acc > bv) { bv = acc; best = v; }
	}
	return best;
}

#endif
