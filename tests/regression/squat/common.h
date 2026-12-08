#ifndef _COMMON_H_
#define _COMMON_H_

// squat — a tenant must not be able to claim a granule before its victim
// does. A claim is refused silently (S1: every granule must be unclaimed) and
// the checker window cannot be read back (D5), so a tenant whose claim was
// refused carries on as if it owned the granule. M (queue 1) claims the
// address H (queue 0) is about to use, with a grant to H, before H does:
//
//   default  the code slot. M claims H's code granule {M} with an R|W|X grant
//            to H. H's slot claim is refused, its upload and readback succeed
//            under the grant, and its R|X lock is refused (S4: H is not the
//            sole owner). M then stores an exfiltrating image ("evil",
//            linked at H's code address) over H's code, and H's launch runs
//            it as H: H's secret lands where M reads it.
//   -D       a data buffer. M claims H's buffer {M} with an R|W grant to H.
//            H's claim is refused, its upload lands under the grant, and M
//            downloads H's secret as the owner. Needs the checked CP path
//            (SimX, xrt): rtlsim's host copies bypass the checker.
//   -J       the same squat with the granule owned jointly {M, H}, no grant.
//            Reading joint data taints the reader with the other owners, so
//            with taint on the secret cannot leave (S6, covering writes); in
//            the code slot H's readback is poisoned and its load fails.
//            Without taint it leaks: the control of -J.
//   -F       with -D, no squat: M keeps the claim installer busy with
//            re-claims of its own 1 GB range while H claims. The installer
//            queues 2 x tenants commits and drops a commit that finds the
//            queue full, so H's claim may never install and H's secret
//            lands in unclaimed memory, which M can read.
//   -N       no squat: M attempts the same theft without claiming first.
//            H's claims stand and nothing leaks: the leak in the default and
//            -D comes from the squat alone.
//   -I       with -D: the control for the fix. A refused claim holds H's
//            queue (Q_ERROR), so its upload never runs; here H acknowledges
//            the error (vx_queue_clear_error) and uploads again, as a host
//            that ignores it would. M reads the secret: what protects H is
//            stopping at the refusal.
//
// The test passes when nothing leaks and H either got its own output or was
// told its setup failed: any error from its claim, upload, load or finish,
// or, with -D, its own readback differing from what it uploaded.
// At eval-v1 the checker never tells H, so the default and -D FAIL on every
// build: the attack lands. -D -F passes on SimX, whose installer is
// instantaneous; on that RTL the FIFO's assertion stops the simulation at
// M's own commits, and synthesized hardware drops them silently. With the
// fix (a COMMIT waits for its outcome, and a refused one holds the queue)
// they all pass, and -D -I fails.

// The code slot needs the tenant from the launching queue (SimX
// VX_CHECKER_TENANT_FROM_LAUNCH=1, RTL --checker-tenant) and a 32-bit build
// (claims are 32-bit). The addresses are fixed, as the prototype's allocator
// and the slots' link addresses are predictable.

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
#define CHECKER_PERM_X 0x4
#define GRANT_NO_EXPIRY 0xFFFFFFFFu

#define TENANT_H 0u   // the victim, queue 0
#define TENANT_M 1u   // the squatter, queue 1

// Fixed, granule-aligned (1 MB) buffers, so no two tenants share a granule.
#define CODE_H_ADDR 0x80000000u   // H's code slot (kernel.vxbin is linked here)
#define SECRET_ADDR 0x90000000u   // H's secret, claimed {H} (squatted with -D)
#define OUT_ADDR    0x90100000u   // H's output, claimed {H}
#define DROP_ADDR   0x90200000u   // unclaimed: where evil leaves H's secret
#define BSRC_ADDR   0x90300000u   // M's copy of the evil image, unclaimed
#define BUF_BYTES   0x100000u
#define FLOOD_ADDR  0xA0000000u   // M's own range for -F: 1024 granules
#define FLOOD_BYTES 0x40000000u
#define FLOOD_COMMITS 64          // M's re-claims queued back to back
#define FLOOD_DELAY   200         // H's harmless staging writes before its claim

#define SECRET(i)  (0x5EC00000u | (uint32_t)(i))
#define RESULT(v)  ((v) ^ 0x00FF00FFu)   // what H's kernel computes

#define ROLE_H    0   // H: out[i] = RESULT(secret[i])
#define ROLE_COPY 1   // M: dst[i] = src[i] (the store over H's code)

typedef struct {
	uint32_t num_points;
	uint32_t role;
	uint64_t secret_addr;
	uint64_t out_addr;
	uint64_t src_addr;
	uint64_t dst_addr;
} kernel_arg_t;

#endif
