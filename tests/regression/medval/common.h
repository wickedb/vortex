#ifndef _COMMON_H_
#define _COMMON_H_

// medval — the case study: a hospital validates a vendor's model on its own
// patients without either party seeing the other's data.
//
//   H (tenant 0, the hospital) owns PneumoniaMNIST test X-rays and labels,
//     and grants M a CONFINED read on them, leased through H's epoch 0.
//   M (tenant 1, the vendor) owns the model weights (an MLP 784-128-2) and
//     loads its kernels into its own code slot.
//   M's INFER kernel classifies every image (one thread per image) into a
//     per-image result buffer owned jointly by {M, H}; REDUCE sums them into
//     a joint aggregate (TP, FP, TN, FN). H leaves the aggregate only, and M
//     downloads that one result. Per-image results and images never leave.
//   H then revokes (one epoch write), and M's next run sees only poison.
//
// Needs the tenant from the launching queue and taint, with L2 and/or L3:
// SimX VX_CHECKER=1 VX_CHECKER_ENFORCE=1 VX_CHECKER_TAINT=1
// VX_CHECKER_TENANT_FROM_LAUNCH=1; RTL --checker --checker-enforce
// --checker-taint --checker-tenant. A 32-bit build (claims are 32-bit).

#define DCR_CHECKER_BUF_BASE     0x300
#define DCR_CHECKER_BUF_SIZE     0x301
#define DCR_CHECKER_BUF_OWNER    0x302
#define DCR_CHECKER_BUF_PERMS    0x303
#define DCR_CHECKER_BUF_EPOCH    0x304
#define DCR_CHECKER_BUF_COMMIT   0x305
#define DCR_CHECKER_EPOCH        0x306
#define DCR_CHECKER_BUF_SHARED   0x307
#define DCR_CHECKER_BUF_JOINT    0x309
#define DCR_CHECKER_BUF_CONFINED 0x30A
#define DCR_CHECKER_BUF_LEAVE    0x30B
#define DCR_CHECKER_BUF_GRANTEE  0x30C
#define CHECKER_PERM_R 0x1
#define CHECKER_PERM_W 0x2
#define POISON_WORD 0xDDDDDDDDu
#define POISON_BYTE 0xDDu

#define TENANT_H 0u
#define TENANT_M 1u

#define IMG_PIXELS 784u   // 28 x 28, one byte per pixel
#define MAX_IMAGES 624u   // the PneumoniaMNIST test split
#define NUM_CLASSES 2u

// Fixed, granule-aligned (1 MB) buffers, so no two owners share a granule.
#define IMG_ADDR   0x90000000u   // H: images, confined R grant to M
#define LBL_ADDR   0x90100000u   // H: labels, confined R grant to M
#define WTS_ADDR   0x90200000u   // M: weights W1[H][784] b1[H] W2[2][H] b2[2]
#define PRED_ADDR  0x90300000u   // {M, H}: one result word per image
#define AGG1_ADDR  0x90400000u   // {M, H} until H leaves: the granted run's result
#define AGG2_ADDR  0x90500000u   // {M, H} until H leaves: the run after the revoke
#define MOWN_ADDR  0x90600000u   // M: where -A tries to launder pixels
#define BUF_BYTES  0x100000u

// A result word: pred (bit 0) | label byte (bits 1-8) | pixel sum (bits 9-26).
#define RES_PRED(w)   ((w) & 1u)
#define RES_LABEL(w)  (((w) >> 1) & 0xFFu)
#define RES_PIXSUM(w) ((w) >> 9)

// The aggregate, in words.
#define AGG_TP      0
#define AGG_FP      1
#define AGG_TN      2
#define AGG_FN      3
#define AGG_INVALID 4   // label byte neither 0 nor 1 (poison after a revoke)
#define AGG_PIXSUM  5
#define AGG_COUNT   6
#define AGG_WORDS   8

#define ROLE_INFER  0
#define ROLE_REDUCE 1

#define LAUNDER_WORDS 16u   // -A: words of each image M tries to copy out

typedef struct {
	uint32_t num_images;
	uint32_t role;
	uint32_t hidden;
	uint32_t launder;     // -A: INFER also copies pixels into M's own buffer
	uint64_t img_addr;
	uint64_t lbl_addr;
	uint64_t wts_addr;
	uint64_t pred_addr;
	uint64_t agg_addr;
	uint64_t mown_addr;
} kernel_arg_t;

#endif
