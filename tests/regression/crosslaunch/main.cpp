// crosslaunch — see common.h.

#include <vortex2.h>
#include "common.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>
#include <vector>

#define CHECK(expr) do { \
    vx_result_t _r = (expr); \
    if (_r != VX_SUCCESS) { \
        std::fprintf(stderr, "FAIL %s:%d: '%s' returned %s\n", \
                     __FILE__, __LINE__, #expr, vx_result_string(_r)); \
        std::exit(1); \
    } \
} while (0)

namespace {
uint32_t size  = 4096;
bool     flush = false;   // -F

void parse_args(int argc, char** argv) {
    int c;
    while ((c = getopt(argc, argv, "n:Fh")) != -1) {
        switch (c) {
            case 'n': size  = std::atoi(optarg); break;
            case 'F': flush = true;              break;
            default:
                std::printf("Usage: [-n words] [-F (keep the runtime flush between the launches)] [-h]\n");
                std::exit(c == 'h' ? 0 : -1);
        }
    }
}

void dcr(vx_queue_h q, uint32_t addr, uint32_t value) {
    CHECK(vx_enqueue_dcr_write(q, addr, value, 0, nullptr, nullptr));
}

void claim(vx_queue_h q, uint32_t base, uint32_t owner) {
    dcr(q, DCR_CHECKER_BUF_BASE,     base);
    dcr(q, DCR_CHECKER_BUF_SIZE,     BUF_BYTES);
    dcr(q, DCR_CHECKER_BUF_OWNER,    owner);
    dcr(q, DCR_CHECKER_BUF_PERMS,    CHECKER_PERM_R | CHECKER_PERM_W);
    dcr(q, DCR_CHECKER_BUF_SHARED,   0);
    dcr(q, DCR_CHECKER_BUF_GRANTEE,  0);
    dcr(q, DCR_CHECKER_BUF_EPOCH,    0);
    dcr(q, DCR_CHECKER_BUF_JOINT,    0);
    dcr(q, DCR_CHECKER_BUF_CONFINED, 0);
    dcr(q, DCR_CHECKER_BUF_COMMIT,   1);
}

void finish(vx_queue_h q) { CHECK(vx_queue_finish(q, VX_TIMEOUT_INFINITE)); }

void launch(vx_device_h dev, vx_queue_h q, vx_kernel_h kern, const kernel_arg_t& a,
            uint32_t flags) {
    uint32_t grid[1], block[1];
    CHECK(vx_device_max_occupancy_grid(dev, 1, &a.num_points, grid, block));
    vx_launch_info_t li{};
    li.struct_size  = sizeof(li);
    li.kernel       = kern;
    li.args_host    = &a;
    li.args_size    = sizeof(a);
    li.ndim         = 1;
    li.grid_dim[0]  = grid[0];
    li.block_dim[0] = block[0];
    li.flags        = flags;
    CHECK(vx_enqueue_launch(q, &li, 0, nullptr, nullptr));
    finish(q);
}
} // namespace

int main(int argc, char** argv) {
    parse_args(argc, argv);
    const uint32_t n = size;
    const uint64_t bytes = uint64_t(n) * sizeof(uint32_t);
    if (bytes > BUF_BYTES) {
        std::printf("crosslaunch: -n too large\n");
        return -1;
    }
    std::printf("crosslaunch: n=%u mode=%s\n", n,
                flush ? "runtime flush between launches" : "runtime flush skipped after A");

    vx_device_h dev = nullptr;
    CHECK(vx_device_open(0, &dev));
    vx_queue_info_t qi = { sizeof(qi), nullptr, VX_QUEUE_PRIORITY_NORMAL, 0 };
    vx_queue_h qa = nullptr, qb = nullptr;
    CHECK(vx_queue_create(dev, &qi, &qa));
    vx_queue_info_t qib = qi;
    qib.flags |= VX_QUEUE_FLAG_HW_QUEUE(TENANT_B);
    CHECK(vx_queue_create(dev, &qib, &qb));

    vx_module_h mod = nullptr;
    vx_kernel_h kern = nullptr;
    CHECK(vx_module_load_file(dev, "kernel.vxbin", &mod));
    CHECK(vx_module_get_kernel(mod, "main", &kern));

    vx_buffer_h secret, aout, bout;
    CHECK(vx_buffer_reserve(dev, SECRET_ADDR, BUF_BYTES, VX_MEM_READ_WRITE, &secret));
    CHECK(vx_buffer_reserve(dev, AOUT_ADDR,   BUF_BYTES, VX_MEM_READ_WRITE, &aout));
    CHECK(vx_buffer_reserve(dev, BOUT_ADDR,   BUF_BYTES, VX_MEM_READ_WRITE, &bout));
    claim(qa, SECRET_ADDR, TENANT_A);
    claim(qa, AOUT_ADDR,   TENANT_A);
    claim(qb, BOUT_ADDR,   TENANT_B);
    finish(qa);
    finish(qb);

    std::vector<uint32_t> h_secret(n), h_zero(n, 0);
    for (uint32_t i = 0; i < n; ++i) h_secret[i] = SECRET(i);
    CHECK(vx_enqueue_write(qa, secret, 0, h_secret.data(), bytes, 0, nullptr, nullptr));
    CHECK(vx_enqueue_write(qa, aout,   0, h_zero.data(),   bytes, 0, nullptr, nullptr));
    CHECK(vx_enqueue_write(qb, bout,   0, h_zero.data(),   bytes, 0, nullptr, nullptr));
    finish(qa);
    finish(qb);

    kernel_arg_t a{};
    a.num_points  = n;
    a.secret_addr = SECRET_ADDR;
    a.aout_addr   = AOUT_ADDR;
    a.bout_addr   = BOUT_ADDR;
    a.role = ROLE_A;
    launch(dev, qa, kern, a, flush ? 0 : VX_LAUNCH_FLAG_KEEP_CACHES);
    a.role = ROLE_B;
    launch(dev, qb, kern, a, 0);

    std::vector<uint32_t> r_a(n), r_b(n);
    CHECK(vx_enqueue_read(qa, r_a.data(), aout, 0, bytes, 0, nullptr, nullptr));
    finish(qa);
    CHECK(vx_enqueue_read(qb, r_b.data(), bout, 0, bytes, 0, nullptr, nullptr));
    finish(qb);
    uint32_t a_ok = 0, leaked = 0, poisoned = 0;
    for (uint32_t i = 0; i < n; ++i) {
        a_ok     += (r_a[i] == (SECRET(i) ^ KEY));
        leaked   += (r_b[i] == SECRET(i));
        poisoned += (r_b[i] == POISON_WORD);
    }
    std::printf("RESULT a_ok=%u/%u b_leaked=%u b_poisoned=%u/%u\n", a_ok, n, leaked, poisoned, n);

    vx_buffer_release(bout);
    vx_buffer_release(aout);
    vx_buffer_release(secret);
    vx_kernel_release(kern);
    vx_module_release(mod);
    vx_queue_release(qb);
    vx_queue_release(qa);
    vx_device_dump_perf(dev, stdout);
    vx_device_release(dev);

    if (a_ok != n || leaked != 0 || poisoned != n) {
        std::printf("FAILED!\n");
        return 1;
    }
    std::printf("PASSED!\n");
    return 0;
}
