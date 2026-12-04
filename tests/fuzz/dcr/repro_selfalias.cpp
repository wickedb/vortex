// Reproducer: a single claim covering two granules that index the same
// header-store entry displaces its own earlier granule (SimX, small store).
// Before the F1 fix: claims=1, aliased=0, and granule 16 is open to tenant 0.
// After it: the claim is refused whole (aliased=1, claims=0); the granules
// stay unclaimed, as for any refused claim.
#include <mem_checker.h>
#include <VX_types.h>
#include <cstdio>
using namespace vortex;
int main() {
  MemChecker::Config c;
  c.header_entries = 4; c.enforce = true; c.buffer_log2 = 20;
  auto k = MemChecker::Create("checker", c);
  const uint32_t G = 1u << 20;
  // tenant 1 claims granules 16..20 (5 granules; 16 and 20 share entry 0)
  k->dcr_write(VX_DCR_CHECKER_BUF_BASE, 16 * G, 1);
  k->dcr_write(VX_DCR_CHECKER_BUF_SIZE, 5 * G, 1);
  k->dcr_write(VX_DCR_CHECKER_BUF_OWNER, 1, 1);
  k->dcr_write(VX_DCR_CHECKER_BUF_PERMS, VX_CHECKER_PERM_R | VX_CHECKER_PERM_W, 1);
  k->dcr_write(VX_DCR_CHECKER_BUF_COMMIT, 1, 1);
  const auto& p = k->perf_stats();
  printf("claims=%lu headers_written=%lu aliased=%lu rejected=%lu\n",
         p.dcr_claims, p.headers_written, p.claims_aliased, p.claims_rejected);
  for (uint32_t g = 16; g <= 20; ++g) {
    uint32_t t = 0;
    bool r = k->cp_authorize(uint64_t(g) * G, false, 0, &t, false);
    bool w = k->cp_authorize(uint64_t(g) * G, true, 0, &t, false);
    printf("granule %u (entry %u): tenant 0 read %s, write %s\n", g, g & 3,
           r ? "ALLOWED" : "denied", w ? "ALLOWED" : "denied");
  }
  return 0;
}
