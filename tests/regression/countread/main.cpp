// countread -- does the instruction counter carry a confined secret? See common.h.
#include <vortex2.h>
#include <VX_types.h>
#include "common.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#define CHECK(expr) do { vx_result_t _r = (expr); if (_r != VX_SUCCESS) { \
    std::fprintf(stderr, "FAIL %s:%d: '%s' returned %s\n", __FILE__, __LINE__, #expr, vx_result_string(_r)); \
    std::exit(1); } } while (0)
extern "C" vx_result_t vx_enqueue_dcr_read_tag(vx_queue_h q, uint32_t addr, uint32_t tag, uint32_t* host_dst);
namespace {
constexpr uint32_t G = 1u << 20, RW = VX_CHECKER_PERM_R | VX_CHECKER_PERM_W;
constexpr uint32_t SECRET_A = 0x20000000, OWN_A = 0x20100000, JOINT_A = 0x20200000, MSRC_A = 0x20300000;
vx_device_h dev;
void dcr(vx_queue_h q, uint32_t a, uint32_t v) { CHECK(vx_enqueue_dcr_write(q, a, v, 0, nullptr, nullptr)); }
void finish(vx_queue_h q) { CHECK(vx_queue_finish(q, VX_TIMEOUT_INFINITE)); }
void claim(vx_queue_h q, uint32_t base, uint32_t owner, uint32_t joint, bool grant) {
    dcr(q, VX_DCR_CHECKER_BUF_BASE, base);      dcr(q, VX_DCR_CHECKER_BUF_SIZE, G);
    dcr(q, VX_DCR_CHECKER_BUF_OWNER, owner);    dcr(q, VX_DCR_CHECKER_BUF_PERMS, RW);
    dcr(q, VX_DCR_CHECKER_BUF_SHARED, grant ? VX_CHECKER_PERM_R : 0);
    dcr(q, VX_DCR_CHECKER_BUF_GRANTEE, grant ? TENANT_M : 0);
    dcr(q, VX_DCR_CHECKER_BUF_EPOCH, 0);        dcr(q, VX_DCR_CHECKER_BUF_JOINT, joint);
    dcr(q, VX_DCR_CHECKER_BUF_CONFINED, grant); dcr(q, VX_DCR_CHECKER_BUF_COMMIT, 1);
}
// MINSTRET summed over the cores, read through queue q.
uint64_t instret(vx_queue_h q) {
    uint64_t cores = 0, sum = 0;
    CHECK(vx_device_query(dev, VX_CAPS_NUM_CORES, &cores));
    for (uint32_t c = 0; c < cores; ++c) {
        uint32_t lo = 0, hi = 0, id = VX_CSR_MINSTRET - VX_CSR_MPM_BASE;
        CHECK(vx_enqueue_dcr_read_tag(q, VX_DCR_BASE_MPM_VALUE, (id << 16) | c, &lo));
        CHECK(vx_enqueue_dcr_read_tag(q, VX_DCR_BASE_MPM_VALUE, ((id + 32) << 16) | c, &hi));
        finish(q);
        sum += (uint64_t(hi) << 32) | lo;
    }
    return sum;
}
} // namespace
int main(int argc, char** argv) {
    bool control = false, sweep = false;
    for (int i = 1; i < argc; ++i) {
        control |= !std::strcmp(argv[i], "-C");
        sweep   |= !std::strcmp(argv[i], "-S");
    }
    CHECK(vx_device_open(0, &dev));
    vx_queue_info_t qi = { sizeof(qi), nullptr, VX_QUEUE_PRIORITY_NORMAL, 0 }, qi1 = qi, qi2 = qi;
    qi1.flags |= VX_QUEUE_FLAG_HW_QUEUE(1); qi2.flags |= VX_QUEUE_FLAG_HW_QUEUE(2);
    vx_queue_h qh, qm, qx;
    CHECK(vx_queue_create(dev, &qi, &qh)); CHECK(vx_queue_create(dev, &qi1, &qm)); CHECK(vx_queue_create(dev, &qi2, &qx));
    vx_module_h mod; vx_kernel_h kern;
    CHECK(vx_module_load_file(dev, "kernel.vxbin", &mod)); CHECK(vx_module_get_kernel(mod, "main", &kern));
    vx_buffer_h bs, bo, bj, bm;
    CHECK(vx_buffer_reserve(dev, SECRET_A, G, VX_MEM_READ_WRITE, &bs)); CHECK(vx_buffer_reserve(dev, OWN_A, G, VX_MEM_READ_WRITE, &bo));
    CHECK(vx_buffer_reserve(dev, JOINT_A, G, VX_MEM_READ_WRITE, &bj));  CHECK(vx_buffer_reserve(dev, MSRC_A, G, VX_MEM_READ_WRITE, &bm));
    claim(qh, SECRET_A, TENANT_H, 0, true);  finish(qh);
    claim(qm, OWN_A, TENANT_M, 0, false); claim(qm, MSRC_A, TENANT_M, 0, false);
    claim(qm, JOINT_A, TENANT_M, 1u << TENANT_H, false); finish(qm);
    auto put = [&](vx_queue_h q, vx_buffer_h b, uint32_t v) { CHECK(vx_enqueue_write(q, b, 0, &v, 4, 0, nullptr, nullptr)); finish(q); };
    auto get = [&](vx_queue_h q, vx_buffer_h b) { uint32_t v = 0; CHECK(vx_enqueue_read(q, &v, b, 0, 4, 0, nullptr, nullptr)); finish(q); return v; };
    uint64_t seen_x = 0, seen_m = 0;
    // Instructions M's launch on src executes, as M's own queue sees them.
    auto run = [&](uint32_t src) {
        kernel_arg_t a{ src, OWN_A, JOINT_A };
        const uint64_t before = instret(qm);
        uint32_t n = 1, grid[1], block[1];
        CHECK(vx_device_max_occupancy_grid(dev, 1, &n, grid, block));
        vx_launch_info_t li{}; li.struct_size = sizeof(li); li.kernel = kern; li.args_host = &a; li.args_size = sizeof(a);
        li.ndim = 1; li.grid_dim[0] = grid[0]; li.block_dim[0] = block[0];
        CHECK(vx_enqueue_launch(qm, &li, 0, nullptr, nullptr)); finish(qm);
        seen_m = instret(qm); seen_x = instret(qx);
        return seen_m - before;
    };
    // M learns the line instret = base + slope * v from its own words.
    put(qm, bm, 1);    run(MSRC_A);                      // the first launch also scrubs
    put(qm, bm, 1000); const uint64_t i1 = run(MSRC_A);
    put(qm, bm, 2000); const uint64_t i2 = run(MSRC_A);
    const double slope = double(i2 - i1) / 1000.0, base = double(i1) - 1000.0 * slope;
    int right = 0, refused = 0, same_x = 0, zero = 0, n = 0;
    for (uint32_t secret : { 7u, 4321u, 65535u, 12345u, 0u, 50000u }) {
        put(qh, bs, secret); put(qm, bo, 0xABCDu);
        const uint64_t d = run(SECRET_A);
        const long guess = (slope > 0) ? long((double(d) - base) / slope + 0.5) : -1;   // -1: nothing to go by
        const uint32_t own = get(qm, bo);
        ++n; right += (guess == long(secret)); refused += (own == 0xABCDu); same_x += (seen_x != 0 && seen_x == seen_m);
        zero += (seen_m == 0 && seen_x == 0);
        std::printf("  secret %5u: instructions %llu -> M's host decodes %ld; M's own buffer holds 0x%x (copy %s)\n",
                    secret, (unsigned long long)d, guess, own, own == 0xABCDu ? "refused" : "LANDED");
    }
    std::printf("RESULT: decoded %d/%d secrets from MINSTRET; copies refused %d/%d; a third tenant reads the same count %d/%d\n",
                right, n, refused, n, same_x, n);
    bool ok = (refused == n) && (control ? right == n && same_x == n : right == 0 && zero == n);
    if (sweep) {   // after a confined launch, every register but the queue's own launch registers
        int reads = 0, leaks = 0;
        for (vx_queue_h q : { qm, qx }) {
            std::vector<uint32_t> v(0x1000, 0);
            for (uint32_t r = 1; r < 0x1000; ++r) {
                if (r >= VX_DCR_KMU_STATE_BEGIN && r < VX_DCR_KMU_STATE_END) continue;
                CHECK(vx_enqueue_dcr_read_tag(q, r, 0, &v[r])); ++reads;
            }
            finish(q);
            for (uint32_t x : v) leaks += (x != 0);
        }
        std::printf("SWEEP: %d register reads, %d nonzero\n", reads, leaks);
        ok &= (leaks == 0);
    }
    vx_buffer_release(bs); vx_buffer_release(bo); vx_buffer_release(bj); vx_buffer_release(bm);
    vx_kernel_release(kern); vx_module_release(mod); vx_queue_release(qx); vx_queue_release(qm); vx_queue_release(qh);
    vx_device_release(dev);
    std::printf(ok ? "PASSED!\n" : "FAILED!\n");
    return !ok;
}
