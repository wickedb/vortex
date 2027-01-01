#ifndef _COMMON_H_
#define _COMMON_H_

// cfgread — the checker's configuration window is write-only: no tenant can
// read back a claim, staged or committed, its own or another's. H (tenant 0)
// commits one claim and stages a second with distinctive values; then H and
// M (tenant 1) read every register of the window, and each word must equal
// what that register read before H's setup. The same read, of H's own
// launch register, must return its value, so a silent read path cannot pass.
// Run with: VX_CHECKER=1 VX_CHECKER_ENFORCE=1 and --cores=2.
// Mirror of the checker DCR registers in VX_types.toml.
#define DCR_KMU_STARTUP_ARG0     0x014
#define DCR_CHECKER_STATE_BEGIN  0x300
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
#define DCR_CHECKER_STATE_END    0x340

#define CHECKER_PERM_R 0x1
#define CHECKER_PERM_W 0x2

#define VALUE(i) (0x0f000000u | ((i) * 3u))

typedef struct {
	uint32_t num_points;
	uint64_t dst_addr;
} kernel_arg_t;

#endif
