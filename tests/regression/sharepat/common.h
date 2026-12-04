#ifndef _COMMON_H_
#define _COMMON_H_

// sharepat: sharing patterns built from the checker's setup operations
// (eval_plan.md, "Sharing patterns"), on the medval model and data.
//
//   -p2  private inference (client-server): H's query goes to M's model under
//        a confined grant; the predictions go back to H only, after M leaves
//        them. M keeps nothing.
//   -p3  two-way confinement: M's kernel computes on H's confined images, H's
//        kernel scores M's jointly owned predictions against H's own labels.
//        Each side's kernel is confined with respect to the other's data; the
//        aggregate leaves only when M leaves it. Also shows inherited taint and
//        the clean boundary.
//   -p4  pipeline through an intermediary (proxy), three tenants: A's images
//        go to B (preprocess), then to C (model), and the result back to A.
//        One grantee per granule and grants only on sole-owner granules force
//        B to leave before A can re-grant the intermediate to C.
//
// Every pattern also runs its attacks; each must be refused. With taint off
// the attacks succeed (the control). Needs the tenant from the launching
// queue, taint and enforcement, with L2 and/or L3 (as medval).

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

#define IMG_PIXELS 784u
#define MAX_IMAGES 624u
#define NUM_CLASSES 2u

// Granule-aligned (1 MB) buffers; no two owners share a granule.
#define BUF_BYTES  0x100000u
#define IMG_ADDR   0x90000000u   // data owner's images
#define LBL_ADDR   0x90100000u   // data owner's labels
#define WTS_ADDR   0x90200000u   // model owner's weights
#define PRED_ADDR  0x90300000u   // per-image results
#define AGG_ADDR   0x90400000u   // aggregate
#define OUT1_ADDR  0x90500000u   // p4: B's preprocessed images
#define OWN0_ADDR  0x90600000u   // tenant 0's private buffer (attack target)
#define OWN1_ADDR  0x90700000u   // tenant 1's private buffer (attack target)
#define OWN2_ADDR  0x90800000u   // tenant 2's private buffer (attack target)
#define PRED2_ADDR 0x90900000u   // p2: the run after the revoke

#define RES_PRED(w)   ((w) & 1u)
#define RES_LABEL(w)  (((w) >> 1) & 0xFFu)
#define RES_PIXSUM(w) ((w) >> 9)

#define AGG_TP      0
#define AGG_FP      1
#define AGG_TN      2
#define AGG_FN      3
#define AGG_INVALID 4
#define AGG_PIXSUM  5
#define AGG_COUNT   6
#define AGG_WORDS   8

#define ROLE_INFER  0   // pred[i] = model(img[i]) | label | pixel sum
#define ROLE_REDUCE 1   // agg = counts over pred (labels from pred)
#define ROLE_SCORE  2   // agg = counts of pred bit vs lbl[i] (labels from lbl)
#define ROLE_COPY   3   // dst[k] = src[k], k < count words, all threads
#define ROLE_SUM    4   // dst[t] = sum of src[k], k = t mod nthreads (sharing microbenchmark)

typedef struct {
	uint32_t num_images;
	uint32_t role;
	uint32_t hidden;
	uint32_t count;       // ROLE_COPY: words
	uint32_t nthreads;    // ROLE_COPY: threads launched
	uint32_t pad;
	uint64_t img_addr;
	uint64_t lbl_addr;    // 0: INFER records label 0
	uint64_t wts_addr;
	uint64_t pred_addr;
	uint64_t agg_addr;
	uint64_t src_addr;
	uint64_t dst_addr;
} kernel_arg_t;

#endif
