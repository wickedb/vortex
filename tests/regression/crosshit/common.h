#ifndef _COMMON_H_
#define _COMMON_H_

// crosshit — the taint a shared-cache hit carries. H (tenant 0) grants M
// (tenant 1) a confined read of its granule SRC. One launch of M spans two
// cores: core 0 reads SRC, filling the shared caches and tainting itself;
// core 1 waits, then reads the same lines as shared-cache hits and copies
// them into DST, a granule M alone owns. Core 1 is tainted only if the
// delivering cache computes the hit's contribution from the line's label,
// and then its copies are dropped. Taint is per core, so core 0's reads say
// nothing about core 1.
//
// Run with --cores=2, a shared cache (--l2cache and/or --l3cache), and in
// SimX VX_CHECKER=1 VX_CHECKER_ENFORCE=1 VX_CHECKER_TAINT=1
// VX_CHECKER_TENANT_FROM_LAUNCH=1. -C expects the copy to land: run it with
// VX_CHECKER_CTL_HIT_NO_TAINT=1 (SimX), where a hit raises no taint, as with
// taint resolved only where a request reaches memory. Without a shared
// cache no read hits, and both arms must find no leak.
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

#define REGION   0x100000u
#define SRC_ADDR 0x90000000u
#define DST_ADDR 0x90100000u

#define SECRET(i) (0x5EC00000u | (uint32_t)(i))

typedef struct {
	uint32_t src_addr;
	uint32_t dst_addr;
	uint32_t words;
	uint32_t spin;
} kernel_arg_t;

#endif
