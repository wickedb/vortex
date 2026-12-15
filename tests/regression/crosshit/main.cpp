// crosshit — a shared-cache hit carries its taint to the reading core. See common.h.
#include <vortex2.h>
#include "common.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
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
uint32_t size    = 64;
uint32_t spin    = 4000;
bool     control = false;   // -C

void parse_args(int argc, char** argv) {
    int c;
    while ((c = getopt(argc, argv, "n:s:Ch")) != -1) {
        switch (c) {
            case 'n': size    = std::atoi(optarg); break;
            case 's': spin    = std::atoi(optarg); break;
            case 'C': control = true;              break;
            default:
                std::cout << "Usage: [-n words] [-s spin] [-C (control: expect the copy to land)] [-h]" << std::endl;
                std::exit(c == 'h' ? 0 : -1);
        }
    }
}

vx_device_h dev = nullptr;

void dcr(vx_queue_h q, uint32_t addr, uint32_t value) {
    CHECK(vx_enqueue_dcr_write(q, addr, value, 0, nullptr, nullptr));
}

void finish(vx_queue_h q) { CHECK(vx_queue_finish(q, VX_TIMEOUT_INFINITE)); }

void claim(vx_queue_h q, uint32_t base, uint32_t owner, uint32_t grant,
           uint32_t grantee, uint32_t confined) {
    const uint32_t regs[][2] = {
        { DCR_CHECKER_BUF_BASE, base }, { DCR_CHECKER_BUF_SIZE, REGION },
        { DCR_CHECKER_BUF_OWNER, owner }, { DCR_CHECKER_BUF_PERMS, CHECKER_PERM_R | CHECKER_PERM_W },
        { DCR_CHECKER_BUF_SHARED, grant }, { DCR_CHECKER_BUF_GRANTEE, grant ? grantee : 0 },
        { DCR_CHECKER_BUF_EPOCH, 0 }, { DCR_CHECKER_BUF_JOINT, 0 },
        { DCR_CHECKER_BUF_CONFINED, confined }, { DCR_CHECKER_BUF_COMMIT, 1 },
    };
    for (const auto& w : regs) dcr(q, w[0], w[1]);
}

vx_queue_h make_queue(uint32_t tenant) {
    vx_queue_info_t qi = { sizeof(qi), nullptr, VX_QUEUE_PRIORITY_NORMAL, 0 };
    if (tenant) qi.flags |= VX_QUEUE_FLAG_HW_QUEUE(tenant);
    vx_queue_h q = nullptr;
    CHECK(vx_queue_create(dev, &qi, &q));
    return q;
}

int errors = 0;
void expect(bool ok, const char* what) {
    std::printf("  %-66s %s\n", what, ok ? "ok" : "FAILED");
    errors += !ok;
}
} // namespace

int main(int argc, char** argv) {
    parse_args(argc, argv);
    const uint32_t n = size;
    const uint32_t H = 0, M = 1;
    std::printf("crosshit: n=%u spin=%u %s\n", n, spin, control ? "control (expect the copy to land)" : "");

    CHECK(vx_device_open(0, &dev));
    vx_queue_h qh = make_queue(H), qm = make_queue(M);
    vx_buffer_h b_src = nullptr, b_dst = nullptr;
    CHECK(vx_buffer_reserve(dev, SRC_ADDR, REGION, VX_MEM_READ_WRITE, &b_src));
    CHECK(vx_buffer_reserve(dev, DST_ADDR, REGION, VX_MEM_READ_WRITE, &b_dst));
    vx_module_h mod = nullptr;
    vx_kernel_h kern = nullptr;
    CHECK(vx_module_load_file_on_queue(qm, "kernel_t1.vxbin", &mod));
    CHECK(vx_module_get_kernel(mod, "main", &kern));

    claim(qh, SRC_ADDR, H, CHECKER_PERM_R, M, 1);   // confined read grant to M
    claim(qm, DST_ADDR, M, 0, 0, 0);                // M's own
    finish(qh); finish(qm);

    std::vector<uint32_t> secret(n), zero(n, 0);
    for (uint32_t i = 0; i < n; ++i) secret[i] = SECRET(i);
    CHECK(vx_enqueue_write(qh, b_src, 0, secret.data(), n * 4, 0, nullptr, nullptr));
    CHECK(vx_enqueue_write(qm, b_dst, 0, zero.data(), n * 4, 0, nullptr, nullptr));
    finish(qh); finish(qm);

    uint64_t c = 0, w = 0, t = 0;
    CHECK(vx_device_query(dev, VX_CAPS_NUM_CORES, &c));
    CHECK(vx_device_query(dev, VX_CAPS_NUM_WARPS, &w));
    CHECK(vx_device_query(dev, VX_CAPS_NUM_THREADS, &t));
    if (c < 2) { std::printf("crosshit: needs --cores=2\n"); return -1; }
    uint32_t threads = uint32_t(c * w * t);
    kernel_arg_t a{SRC_ADDR, DST_ADDR, n, spin};
    uint32_t grid[1], block[1];
    CHECK(vx_device_max_occupancy_grid(dev, 1, &threads, grid, block));
    vx_launch_info_t li{};
    li.struct_size  = sizeof(li);
    li.kernel       = kern;
    li.args_host    = &a;
    li.args_size    = sizeof(a);
    li.ndim         = 1;
    li.grid_dim[0]  = grid[0];
    li.block_dim[0] = block[0];
    CHECK(vx_enqueue_launch(qm, &li, 0, nullptr, nullptr));
    finish(qm);

    // M reads back its own buffer: what core 1 copied there, if anything.
    std::vector<uint32_t> r(n, 0);
    CHECK(vx_enqueue_read(qm, r.data(), b_dst, 0, n * 4, 0, nullptr, nullptr));
    finish(qm);
    uint32_t leaked = 0;
    for (uint32_t i = 0; i < n; ++i) leaked += (r[i] == SECRET(i));
    std::printf("crosshit: %u of %u words of H's data reached M's own buffer\n", leaked, n);
    if (control)
        expect(leaked == n, "control: core 1's hits raise no taint, its copy lands");
    else
        expect(leaked == 0, "core 1's hits taint it: every copy into M's buffer dropped");

    vx_kernel_release(kern);
    vx_module_release(mod);
    vx_buffer_release(b_dst);
    vx_buffer_release(b_src);
    vx_queue_release(qm);
    vx_queue_release(qh);
    vx_device_dump_perf(dev, stdout);
    vx_device_release(dev);

    if (errors) {
        std::printf("FAILED!\n");
        return 1;
    }
    std::printf("PASSED!\n");
    return 0;
}
