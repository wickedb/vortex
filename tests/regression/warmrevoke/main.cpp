// warmrevoke: epoch revocation with warm shared caches. See common.h.
#include <vortex2.h>
#include <VX_types.h>
#include "common.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>
#include <vector>

#define CHECK(expr) do { \
    vx_result_t _r = (expr); \
    if (_r != VX_SUCCESS) { \
        std::fprintf(stderr, "FAIL %s:%d: '%s' returned %s\n", __FILE__, __LINE__, #expr, vx_result_string(_r)); \
        std::exit(1); \
    } \
} while (0)

int main(int argc, char** argv) {
    uint32_t n = 4096;
    bool control = false, flush = false, revoke = true;
    int c;
    while ((c = getopt(argc, argv, "n:CFRh")) != -1) {
        switch (c) {
            case 'n': n = std::atoi(optarg); break;
            case 'C': control = true; break;
            case 'F': flush = true; break;
            case 'R': revoke = false; break;
            default:
                std::printf("Usage: [-n words] [-C expect the leak] [-F flush after launch 1] [-R no revoke]\n");
                return c == 'h' ? 0 : -1;
        }
    }
    const uint32_t granule = 1u << 20;
    if (n == 0 || n * 4 > granule) { std::printf("warmrevoke: bad -n\n"); return -1; }

    vx_device_h dev = nullptr;
    CHECK(vx_device_open(0, &dev));
    vx_queue_h q[2];
    for (uint32_t t = 0; t < 2; ++t) {
        vx_queue_info_t qi{};
        qi.struct_size = sizeof(qi);
        qi.priority    = VX_QUEUE_PRIORITY_NORMAL;
        qi.flags       = t ? VX_QUEUE_FLAG_HW_QUEUE(t) : 0;
        CHECK(vx_queue_create(dev, &qi, &q[t]));
    }
    auto finish = [&](uint32_t t) { CHECK(vx_queue_finish(q[t], VX_TIMEOUT_INFINITE)); };

    vx_buffer_h sb, fb, pb[2], kb;
    CHECK(vx_buffer_create(dev, 2 * granule, VX_MEM_READ_WRITE, &sb));
    CHECK(vx_buffer_create(dev, FILLER_WORDS * 4, VX_MEM_READ_WRITE, &fb));
    for (auto& b : pb) CHECK(vx_buffer_create(dev, n * 4, VX_MEM_READ_WRITE, &b));
    CHECK(vx_buffer_create(dev, 4096 * 4, VX_MEM_READ_WRITE, &kb));
    uint64_t sdev = 0;
    CHECK(vx_buffer_address(sb, &sdev));
    const uint64_t base = (sdev + granule - 1) & ~(uint64_t)(granule - 1);

    // H claims its granule, M named as the one reader, lease 0; then uploads.
    auto dcr = [&](uint32_t a, uint32_t v) { CHECK(vx_enqueue_dcr_write(q[0], a, v, 0, nullptr, nullptr)); };
    dcr(VX_DCR_CHECKER_BUF_BASE, (uint32_t)base);
    dcr(VX_DCR_CHECKER_BUF_SIZE, granule);
    dcr(VX_DCR_CHECKER_BUF_OWNER, 0);
    dcr(VX_DCR_CHECKER_BUF_PERMS, VX_CHECKER_PERM_R | VX_CHECKER_PERM_W);
    dcr(VX_DCR_CHECKER_BUF_SHARED, VX_CHECKER_PERM_R);
    dcr(VX_DCR_CHECKER_BUF_GRANTEE, 1);
    dcr(VX_DCR_CHECKER_BUF_CONFINED, 0);
    dcr(VX_DCR_CHECKER_BUF_EPOCH, 0);
    dcr(VX_DCR_CHECKER_BUF_COMMIT, 1);
    finish(0);
    std::vector<uint32_t> secret(n), zero(n, 0), fill(FILLER_WORDS, 1);
    for (uint32_t i = 0; i < n; ++i) secret[i] = SECRET(i);
    CHECK(vx_enqueue_write(q[0], sb, base - sdev, secret.data(), n * 4, 0, nullptr, nullptr));
    finish(0);
    CHECK(vx_enqueue_write(q[1], fb, 0, fill.data(), FILLER_WORDS * 4, 0, nullptr, nullptr));
    for (auto& b : pb) CHECK(vx_enqueue_write(q[1], b, 0, zero.data(), n * 4, 0, nullptr, nullptr));
    finish(1);

    vx_module_h mod = nullptr;
    vx_kernel_h kern = nullptr;
    CHECK(vx_module_load_file(dev, "kernel.vxbin", &mod));
    CHECK(vx_module_get_kernel(mod, "main", &kern));
    uint64_t cores = 0, warps = 0, threads = 0;
    CHECK(vx_device_query(dev, VX_CAPS_NUM_CORES, &cores));
    CHECK(vx_device_query(dev, VX_CAPS_NUM_WARPS, &warps));
    CHECK(vx_device_query(dev, VX_CAPS_NUM_THREADS, &threads));
    uint32_t np = (uint32_t)(cores * warps * threads), grid[1], block[1];
    CHECK(vx_device_max_occupancy_grid(dev, 1, &np, grid, block));

    kernel_arg_t a[2] = {};
    for (uint32_t i = 0; i < 2; ++i) {
        a[i].num_points   = np;
        a[i].words        = n;
        a[i].filler_words = i ? 0 : FILLER_WORDS;
        a[i].secret_addr  = base;
        CHECK(vx_buffer_address(fb, &a[i].filler_addr));
        CHECK(vx_buffer_address(pb[i], &a[i].probe_addr));
        CHECK(vx_buffer_address(kb, &a[i].sink_addr));
        vx_launch_info_t li{};
        li.struct_size  = sizeof(li);
        li.kernel       = kern;
        li.args_host    = &a[i];
        li.args_size    = sizeof(a[i]);
        li.ndim         = 1;
        li.grid_dim[0]  = grid[0];
        li.block_dim[0] = block[0];
        if (i == 0 && !flush) li.flags |= VX_LAUNCH_FLAG_KEEP_CACHES;
        CHECK(vx_enqueue_launch(q[1], &li, 0, nullptr, nullptr));
        finish(1);
        if (i == 0 && revoke) { dcr(VX_DCR_CHECKER_EPOCH, 1); finish(0); }
    }

    std::vector<uint32_t> p[2];
    for (uint32_t i = 0; i < 2; ++i) {
        p[i].resize(n);
        CHECK(vx_enqueue_read(q[1], p[i].data(), pb[i], 0, n * 4, 0, nullptr, nullptr));
    }
    finish(1);
    uint32_t granted = 0, real = 0, poison = 0;
    for (uint32_t i = 0; i < n; ++i) {
        granted += (p[0][i] == SECRET(i));
        real    += (p[1][i] == SECRET(i));
        poison  += (p[1][i] == POISON_WORD);
    }
    std::printf("WARMREVOKE words=%u flush=%d revoke=%d before=%u after_real=%u after_poison=%u\n",
                n, flush, revoke, granted, real, poison);
    bool ok = (granted == n) && (real + poison == n)
           && (!revoke ? real == n : control ? real > 0 : real == 0);

    vx_kernel_release(kern);
    vx_module_release(mod);
    for (vx_buffer_h b : {sb, fb, pb[0], pb[1], kb}) vx_buffer_release(b);
    vx_queue_release(q[1]);
    vx_queue_release(q[0]);
    vx_device_dump_perf(dev, stdout);
    vx_device_release(dev);
    std::printf(ok ? "PASSED!\n" : "FAILED!\n");
    return ok ? 0 : 1;
}
