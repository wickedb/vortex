#ifndef _COMMON_H_
#define _COMMON_H_

#include <cstdint>

// revokeone: withdraw one patient's granule out of N granted to a partner,
// keeping the other N-1. Two ways:
//   -m0 epoch:  renew the N-1 under the next lease, then advance the epoch
//               (the victim's lease expires); no flush.
//   -m1 narrow: re-commit the victim without its grant; the runtime flushes.
// The host counts the setup writes each takes.

#define WORDS_PER_GRANULE 16
#define SECRET(g, i) (0x5E000000u | ((uint32_t)(g) << 8) | (uint32_t)(i))
#define POISON_WORD  0xDDDDDDDDu

typedef struct {
  uint32_t num_granules;
  uint32_t pad;
  uint64_t base;        // granule 0 of the owner's data
  uint64_t granule;     // granule size in bytes
  uint64_t probe_addr;  // uint32_t[num_granules * WORDS_PER_GRANULE]
} kernel_arg_t;

#endif
