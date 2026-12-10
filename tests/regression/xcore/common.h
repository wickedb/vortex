#ifndef _COMMON_H_
#define _COMMON_H_

#include <cstdint>

// xcore: two cores of one launch pass confined data to each other through a
// global barrier's timing, outside memory. Core 0 reads H's word under a
// confined grant and arrives late at the barrier for each 1 bit; core 1 times
// the barrier, decodes the word and writes it to M's own buffer.

#define SECRET_WORD 0x5EC2E7A5u
#define SENTINEL    0x0BADC0DEu

typedef struct {
  uint64_t secret_addr;  // H's word (confined grant to M)
  uint64_t out_addr;     // M's own buffer: [0] decoded word, [1..2] calibration
  uint32_t bits;         // rounds after the two calibration rounds
  uint32_t delay;        // cycles core 0 waits before arriving for a 1 bit
} kernel_arg_t;

#endif
