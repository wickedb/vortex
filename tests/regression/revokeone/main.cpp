// revokeone: per-patient revocation. Tenant 0 (the owner) claims N granules,
// each granted READ to tenant 1. Tenant 1 reads all of them; tenant 0
// withdraws one (-k); tenant 1 reads again: the withdrawn granule is poison,
// the others still read. Prints the setup writes the withdrawal took.
//
// Run with --cores=2 --l2cache --l3cache and the checker with the tenant
// from the launch (one launch per tenant).

#include <iostream>
#include <vector>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <unistd.h>
#include <vortex2.h>
#include <VX_types.h>
#include "common.h"

#define CHECK(expr) do { \
    auto _r = (expr); \
    if (_r != VX_SUCCESS) { \
        std::fprintf(stderr, "FAIL %s:%d: '%s' returned %s\n", \
                     __FILE__, __LINE__, #expr, vx_result_string(_r)); \
        std::exit(1); \
    } \
} while (0)

namespace {
uint32_t num_granules = 8;
int32_t  victim       = -1;      // default: the middle granule
uint32_t mode         = 0;       // 0 epoch, 1 narrow
bool     keep_caches  = false;   // -K: the grantee's first launch skips its flush

void parse_args(int argc, char** argv) {
    int c;
    while ((c = getopt(argc, argv, "g:k:m:Kh")) != -1) {
        switch (c) {
        case 'g': num_granules = std::strtoul(optarg, nullptr, 0); break;
        case 'k': victim       = std::atoi(optarg); break;
        case 'm': mode         = std::strtoul(optarg, nullptr, 0); break;
        case 'K': keep_caches  = true; break;
        default:
            std::cout << "Usage: [-g granules] [-k victim] [-m0 epoch | -m1 narrow | -m2 none] [-K] [-h]" << std::endl;
            std::exit(c == 'h' ? 0 : -1);
        }
    }
}
} // namespace

int main(int argc, char** argv) {
    parse_args(argc, argv);
    if (victim < 0) victim = num_granules / 2;
    if (num_granules == 0 || (uint32_t)victim >= num_granules) {
        std::cout << "need 0 <= victim < granules\nFAILED!" << std::endl;
        return 1;
    }
    uint32_t buf_log2 = 20;
    if (const char* e = std::getenv("VX_CHECKER_BUF_LOG2"))
        if (*e) buf_log2 = std::strtoul(e, nullptr, 0);
    const uint64_t granule = 1ull << buf_log2;
    const uint32_t nw = num_granules * WORDS_PER_GRANULE;

    vx_device_h dev = nullptr;
    CHECK(vx_device_open(0, &dev));
    vx_queue_h q[2] = {};
    for (uint32_t t = 0; t < 2; ++t) {
        vx_queue_info_t qi = { sizeof(qi), nullptr, VX_QUEUE_PRIORITY_NORMAL, 0 };
        qi.flags |= VX_QUEUE_FLAG_HW_QUEUE(t);
        CHECK(vx_queue_create(dev, &qi, &q[t]));
    }

    vx_buffer_h data_buf = nullptr, probe_buf[2] = {};
    CHECK(vx_buffer_create(dev, (num_granules + 2) * granule, VX_MEM_READ_WRITE, &data_buf));
    for (auto& b : probe_buf)
        CHECK(vx_buffer_create(dev, nw * 4, VX_MEM_READ_WRITE, &b));
    uint64_t data_dev = 0;
    CHECK(vx_buffer_address(data_buf, &data_dev));
    const uint64_t base = (data_dev + granule - 1) & ~(granule - 1);

    std::vector<uint32_t> secret(nw);
    for (uint32_t g = 0; g < num_granules; ++g) {
        for (uint32_t i = 0; i < WORDS_PER_GRANULE; ++i) secret[g * WORDS_PER_GRANULE + i] = SECRET(g, i);
        CHECK(vx_enqueue_write(q[0], data_buf, base + g * granule - data_dev, &secret[g * WORDS_PER_GRANULE],
                               WORDS_PER_GRANULE * 4, 0, nullptr, nullptr));
    }

    uint32_t writes = 0;
    auto dcr = [&](uint32_t a, uint32_t v) {
        CHECK(vx_enqueue_dcr_write(q[0], a, v, 0, nullptr, nullptr));
        ++writes;
    };
    // One claim per granule, so each can be withdrawn on its own. The terms
    // other than the range are staged once and stay staged.
    dcr(VX_DCR_CHECKER_BUF_SIZE, (uint32_t)granule);
    dcr(VX_DCR_CHECKER_BUF_OWNER, 0);
    dcr(VX_DCR_CHECKER_BUF_PERMS, VX_CHECKER_PERM_R | VX_CHECKER_PERM_W);
    dcr(VX_DCR_CHECKER_BUF_SHARED, VX_CHECKER_PERM_R);
    dcr(VX_DCR_CHECKER_BUF_GRANTEE, 1);
    dcr(VX_DCR_CHECKER_BUF_CONFINED, 0);
    dcr(VX_DCR_CHECKER_BUF_EPOCH, 0);
    for (uint32_t g = 0; g < num_granules; ++g) {
        dcr(VX_DCR_CHECKER_BUF_BASE, (uint32_t)(base + g * granule));
        dcr(VX_DCR_CHECKER_BUF_COMMIT, 1);
    }
    CHECK(vx_queue_finish(q[0], VX_TIMEOUT_INFINITE));
    const uint32_t setup_writes = writes;

    vx_module_h mod = nullptr;
    vx_kernel_h kern = nullptr;
    CHECK(vx_module_load_file(dev, "kernel.vxbin", &mod));
    CHECK(vx_module_get_kernel(mod, "main", &kern));
    uint32_t grid[1], block[1];
    CHECK(vx_device_max_occupancy_grid(dev, 1, &nw, grid, block));
    kernel_arg_t arg[2] = {};
    for (uint32_t i = 0; i < 2; ++i) {
        arg[i].num_granules = num_granules;
        arg[i].base         = base;
        arg[i].granule      = granule;
        CHECK(vx_buffer_address(probe_buf[i], &arg[i].probe_addr));
    }
    auto launch = [&](uint32_t i, bool keep) {
        vx_launch_info_t li{};
        li.struct_size = sizeof(li);
        li.kernel      = kern;
        li.args_host   = &arg[i];
        li.args_size   = sizeof(arg[i]);
        li.ndim        = 1;
        li.grid_dim[0] = grid[0];
        li.block_dim[0]= block[0];
        if (keep) li.flags |= VX_LAUNCH_FLAG_KEEP_CACHES;
        CHECK(vx_enqueue_launch(q[1], &li, 0, nullptr, nullptr));
        CHECK(vx_queue_finish(q[1], VX_TIMEOUT_INFINITE));
    };

    launch(0, keep_caches);

    writes = 0;
    if (mode == 0) {
        // Renew every other granule under lease 1, then advance to epoch 1:
        // the victim keeps lease 0 and expires.
        dcr(VX_DCR_CHECKER_BUF_EPOCH, 1);
        for (uint32_t g = 0; g < num_granules; ++g) {
            if (g == (uint32_t)victim) continue;
            dcr(VX_DCR_CHECKER_BUF_BASE, (uint32_t)(base + g * granule));
            dcr(VX_DCR_CHECKER_BUF_COMMIT, 1);
        }
        dcr(VX_DCR_CHECKER_EPOCH, 1);
    } else if (mode == 1) {
        dcr(VX_DCR_CHECKER_BUF_BASE, (uint32_t)(base + victim * granule));
        dcr(VX_DCR_CHECKER_BUF_SHARED, 0);
        dcr(VX_DCR_CHECKER_BUF_COMMIT, 1);
    }
    CHECK(vx_queue_finish(q[0], VX_TIMEOUT_INFINITE));
    const uint32_t revoke_writes = writes;

    launch(1, false);

    std::vector<uint32_t> p[2];
    for (uint32_t i = 0; i < 2; ++i) {
        p[i].resize(nw);
        CHECK(vx_enqueue_read(q[1], p[i].data(), probe_buf[i], 0, nw * 4, 0, nullptr, nullptr));
    }
    CHECK(vx_queue_finish(q[1], VX_TIMEOUT_INFINITE));

    int errors = 0;
    uint32_t retained = 0;
    for (uint32_t g = 0; g < num_granules; ++g) {
        for (uint32_t w = 0; w < WORDS_PER_GRANULE; ++w) {
            const uint32_t i = g * WORDS_PER_GRANULE + w;
            const uint32_t after = (g == (uint32_t)victim && mode != 2) ? POISON_WORD : SECRET(g, w);
            const char* what = nullptr;
            if (p[0][i] != SECRET(g, w)) what = "before the withdrawal";
            else if (p[1][i] != after) {
                // An epoch advance flushes nothing: a grantee that kept its
                // caches still holds, in its unlabeled L1, what it read.
                if (g == (uint32_t)victim && mode == 0 && keep_caches && p[1][i] == p[0][i]) { ++retained; continue; }
                what = (g == (uint32_t)victim) ? "withdrawn granule (leak!)" : "kept granule";
            }
            if (what) {
                if (errors < 16)
                    std::printf("*** granule %u word %u, %s: before=0x%08x after=0x%08x\n", g, w, what, p[0][i], p[1][i]);
                ++errors;
            }
        }
    }
    std::printf("REVOKEONE granules=%u victim=%d mode=%s keep=%d setup_writes=%u withdraw_writes=%u retained=%u errors=%d\n",
                num_granules, victim, mode == 2 ? "none" : mode ? "narrow" : "epoch", keep_caches, setup_writes, revoke_writes, retained, errors);

    vx_kernel_release(kern);
    vx_module_release(mod);
    for (auto b : probe_buf) vx_buffer_release(b);
    vx_buffer_release(data_buf);
    for (auto x : q) vx_queue_release(x);
    vx_device_release(dev);
    if (errors) {
        std::cout << "Found " << errors << " errors!\nFAILED!" << std::endl;
        return 1;
    }
    std::cout << "PASSED!" << std::endl;
    return 0;
}
