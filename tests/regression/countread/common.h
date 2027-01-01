#ifndef _COMMON_H_
#define _COMMON_H_
// countread -- does the instruction counter carry a confined secret?
//
// H grants M a confined read on one word, its secret. M's kernel reads it,
// tries to copy it into M's own buffer (refused), and executes a loop that many
// times. M's host then reads MINSTRET through its own queue. M first runs the
// same kernel on its own words to learn the cost of one iteration.
// The command processor refuses the read, so M learns nothing; nor does any
// queue read a nonzero value from any other shared register (-S, a sweep).
// -C is the control, in a build with VX_CFG_CP_COUNTER_READS=1: every secret
// must come back exactly.
// -T times the launches from the host instead. Reported, not asserted: how long
// a launch takes is out of scope (xrtsim, whose command processor has a clock).
#define TENANT_H 0u
#define TENANT_M 1u
#define TENANT_X 2u
typedef struct {
  uint64_t src_addr;
  uint64_t own_addr;
  uint64_t joint_addr;
} kernel_arg_t;
#endif
