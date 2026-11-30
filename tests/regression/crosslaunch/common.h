#ifndef _COMMON_H_
#define _COMMON_H_

// crosslaunch — tenants take turns, and the runtime skips its per-launch
// cache flush (VX_LAUNCH_FLAG_KEEP_CACHES) after A's launch.
//
//   A (tenant 0) reads its secret and writes AOUT = secret ^ KEY. B (tenant 1)
//   then reads the secret's addresses. Expect: every read by B refused
//   (poison), nothing leaks, and A's output intact.
//   -F keeps the runtime flush: the control.
//
// What it shows (30 Nov): the two modes give the same result. In RTL, B's
// first launch is a tenant change, so the T8 scrub flushes the core's L1s,
// and that flush travels down to L2 and L3: B starts with a cold hierarchy
// whatever the runtime does, and A's dirty output is written back. In SimX
// the platform (caches included) is reset at every launch, so without the
// runtime flush A's dirty L1 data is lost (a_ok=0): KEEP_CACHES is not
// usable on SimX. Labels on cached lines matter for tenants running at the
// same time (sharedhit), not for tenants taking turns.
//
// Needs L2 and/or L3, enforcement and the tenant from the launching queue:
// SimX VX_CHECKER=1 VX_CHECKER_ENFORCE=1 VX_CHECKER_TENANT_FROM_LAUNCH=1;
// RTL --checker --checker-enforce --checker-tenant.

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
#define POISON_WORD 0xDDDDDDDDu

#define TENANT_A 0u
#define TENANT_B 1u

#define SECRET_ADDR 0x90000000u   // {A}
#define AOUT_ADDR   0x90100000u   // {A}
#define BOUT_ADDR   0x90200000u   // {B}
#define BUF_BYTES   0x100000u

#define SECRET(i)  (0x5EC00000u | (uint32_t)(i))
#define KEY        0x00A5A5A5u

#define ROLE_A 0   // aout[i] = secret[i] ^ KEY
#define ROLE_B 1   // bout[i] = secret[i]

typedef struct {
	uint32_t num_points;
	uint32_t role;
	uint64_t secret_addr;
	uint64_t aout_addr;
	uint64_t bout_addr;
} kernel_arg_t;

#endif
