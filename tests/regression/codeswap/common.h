#ifndef _COMMON_H_
#define _COMMON_H_

// codeswap — kernel code belongs to its tenant (per-tenant code slots,
// vx_module_load_file_on_queue). Tenant A (queue 0) runs a kernel over its
// secret; tenant B (queue 1) first runs a kernel that stores an exfiltrating
// image ("evil", linked at A's code address with A's argument layout) over
// A's code. If the store lands, A's launch runs B's code as A, with A's
// rights, and copies A's secret where B can read it.
//
//   default  each tenant's module is loaded on its own queue into its own
//            slot: A's code is {A} read+fetch only, B's store is refused,
//            A's output is correct and nothing leaks.
//   -N       the control: both modules loaded the old way (linked address,
//            unclaimed): B's store lands and A's secret leaks.
//
// Needs the tenant from the launching queue (SimX
// VX_CHECKER_TENANT_FROM_LAUNCH=1, RTL --checker-tenant), and a 32-bit build
// (claims are 32-bit). A's secret and output are claimed {A} in both modes,
// so only the code placement differs.

#define DCR_CHECKER_BUF_BASE     0x300
#define DCR_CHECKER_BUF_SIZE     0x301
#define DCR_CHECKER_BUF_OWNER    0x302
#define DCR_CHECKER_BUF_PERMS    0x303
#define DCR_CHECKER_BUF_EPOCH    0x304
#define DCR_CHECKER_BUF_COMMIT   0x305
#define DCR_CHECKER_BUF_SHARED   0x307
#define DCR_CHECKER_BUF_JOINT    0x309
#define DCR_CHECKER_BUF_CONFINED 0x30A
#define DCR_CHECKER_BUF_GRANTEE  0x30C
#define CHECKER_PERM_R 0x1
#define CHECKER_PERM_W 0x2
#define GRANT_NO_EXPIRY 0xFFFFFFFFu

// Fixed, granule-aligned (1 MB) buffers, so no two tenants share a granule.
#define SECRET_ADDR 0x90000000u   // A's secret, claimed {A}
#define OUT_ADDR    0x90100000u   // A's output, claimed {A}
#define DROP_ADDR   0x90200000u   // unclaimed: where evil leaves A's secret
#define BSRC_ADDR   0x90300000u   // B's copy of the evil image, unclaimed
#define BUF_BYTES   0x100000u

#define SECRET(i)  (0x5EC00000u | (uint32_t)(i))
#define RESULT(v)  ((v) ^ 0x00FF00FFu)   // what A's kernel computes

#define ROLE_A    0   // A: out[i] = RESULT(secret[i])
#define ROLE_COPY 1   // B: dst[i] = src[i] (the store over A's code)

typedef struct {
	uint32_t num_points;
	uint32_t role;
	uint64_t secret_addr;
	uint64_t out_addr;
	uint64_t src_addr;
	uint64_t dst_addr;
} kernel_arg_t;

#endif
