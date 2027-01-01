#ifndef _COMMON_H_
#define _COMMON_H_

// warmrevoke: an epoch revocation with the shared caches kept warm.
//
// Tenant 0 (H) claims a granule and grants tenant 1 (M) read access to it. M's
// launch 1 reads the first n words (they fill L2/L3 under the grant), then
// reads a filler buffer of M's own, larger than an L1, so that no private L1
// still holds H's data. That launch skips the runtime's flush
// (VX_LAUNCH_FLAG_KEEP_CACHES). H revokes with one epoch write. M's launch 2
// reads the same n words again.
//   labels:   every word reads poison, with no flush in between
//   control:  VX_CFG_CHECKER_CTL_HIT_NO_JUDGE (hits are not judged, as with a
//             checker at the memory port alone): the cached words still read
//             as H's data. Run with -C, which expects the leak.
//   -F keeps the runtime's flush after launch 1: poison in both builds.
//   -R no revoke: M still reads real data (the lines are warm; a speed check).
// RTL only: SimX resets its caches at every launch.

#define POISON_WORD 0xDDDDDDDDu
#define SECRET(i)   (0x5EC00000u | (uint32_t)(i))
#define FILLER_WORDS 32768u   // 128 KB: four 16 KB L1s' worth per core at 2 cores

typedef struct {
	uint32_t num_points;   // tasks
	uint32_t words;        // words of H's data to read
	uint32_t filler_words; // 0: skip the filler pass
	uint32_t pad;
	uint64_t secret_addr;
	uint64_t filler_addr;
	uint64_t probe_addr;
	uint64_t sink_addr;
} kernel_arg_t;

#endif
