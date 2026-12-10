#ifndef _COMMON_H_
#define _COMMON_H_

#include <cstdint>

// labelfuzz: differential fuzzing of the labeled data path. The host draws a
// random sequence of claims, re-commits, revokes and launches over a few
// granules for three tenants, runs it, and checks every read value and every
// write against a reference judgment of the same rules. Run on a
// write-through shared level (L2 only) so memory is exact after each launch.

#define OP_READ  0u
#define OP_WRITE 1u

typedef struct {
  uint32_t addr;
  uint32_t op;
  uint32_t wtag;   // a write stores wtag + the sum of this list's earlier reads
  uint32_t pad;
} access_t;

typedef struct {
  uint32_t n[2];      // accesses per block; block 1 only reads
  uint32_t step;
  uint32_t pad;
  uint64_t list[2];   // access_t[n[b]]
  uint64_t out[2];    // uint32_t[n[b] + 2]: values, then core id, then step
} kernel_arg_t;

#endif
