#ifndef _COMMON_H_
#define _COMMON_H_

// residue — the kernel-change scrub (spec T8, T12): what one kernel leaves on
// a core (local memory, its stack) must not reach the next kernel across a
// scrub boundary. Kernel A writes a pattern into its local memory and a stack
// array; kernel B reads the same locations without writing them and counts
// words that still hold A's pattern (B's own start-up code may have used its
// stack, so only A's exact values count as residue).
//
//   default  A, then a clean boundary, then B, both from queue 0: B finds none.
//   -n       no clean boundary: B finds A's values (same tenant, no scrub):
//            the control that the test can see residue at all.
//   -t       B is launched by another tenant (queue 1); needs the tenant from
//            the launching queue (RTL --checker-tenant): B finds none.
//   -C       with -N: the control must also see A's CSRs. RTL only: the RTL
//            keeps per-warp CSRs across a same-tenant launch, while SimX
//            resets them at every launch, so its control sees none.
//
// CSRs: A sets frm, fflags, mtvec and mepc on every warp; B counts, per task,
// how many of the four still hold A's values (0..4). The startup code writes
// none of them, so anything B sees is A's.
//
// The register banks are scrubbed too; this test does not reach them.

#define PAT(i) (0xC0FFE000u | ((i) & 0xFFFu))
#define STACK_WORDS 32

#define CSR_FRM_PAT    3u           // RUP; A runs no FP, B runs no FP
#define CSR_FFLAGS_PAT 0x15u        // NV | OF | NX: never raised by B
#define CSR_MTVEC_PAT  0xC0FFE100u  // 4-aligned, direct mode; nothing traps
#define CSR_MEPC_PAT   0xC0FFE200u

typedef struct {
	uint32_t num_points;
	uint32_t mode;           // 0: A (write), 1: B (read)
	uint64_t lmem_hits_addr; // B: per task, local-memory words holding A's pattern
	uint64_t stack_hits_addr;// B: per task, stack words holding A's pattern
	uint64_t csr_hits_addr;  // B: per task, CSRs (of 4) holding A's values
} kernel_arg_t;

#endif
