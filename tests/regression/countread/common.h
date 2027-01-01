#ifndef _COMMON_H_
#define _COMMON_H_
// countread -- does the instruction counter carry a confined secret?
//
// H grants M a confined read on one word, its secret. M's kernel reads it,
// tries to copy it into M's own buffer (refused), and executes a loop that many
// times. M's host then reads MINSTRET through its own queue. M first runs the
// same kernel on its own words to learn the cost of one iteration.
// Reported, not asserted: the counter is a known limit of the prototype.
#define TENANT_H 0u
#define TENANT_M 1u
#define TENANT_X 2u
typedef struct {
  uint64_t src_addr;
  uint64_t own_addr;
  uint64_t joint_addr;
} kernel_arg_t;
#endif
