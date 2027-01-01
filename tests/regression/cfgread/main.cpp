// cfgread — the checker's configuration window cannot be read back. See common.h.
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
uint32_t size = 64;

void parse_args(int argc, char** argv) {
    int c;
    while ((c = getopt(argc, argv, "n:h")) != -1) {
        switch (c) {
            case 'n': size = std::atoi(optarg); break;
            default:
                std::cout << "Usage: [-n words] [-h]" << std::endl;
                std::exit(c == 'h' ? 0 : -1);
        }
    }
}

void dcr(vx_queue_h q, uint32_t addr, uint32_t value) {
    CHECK(vx_enqueue_dcr_write(q, addr, value, 0, nullptr, nullptr));
}

constexpr uint32_t WINDOW = DCR_CHECKER_STATE_END - DCR_CHECKER_STATE_BEGIN;

std::vector<uint32_t> read_window(vx_queue_h q) {
    std::vector<uint32_t> v(WINDOW, 0);
    for (uint32_t i = 0; i < WINDOW; ++i)
        CHECK(vx_enqueue_dcr_read(q, DCR_CHECKER_STATE_BEGIN + i, &v[i], 0, nullptr, nullptr));
    CHECK(vx_queue_finish(q, VX_TIMEOUT_INFINITE));
    return v;
}

int errors = 0;
void expect(bool ok, const char* what) {
    std::printf("  %-66s %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) ++errors;
}
} // namespace

int main(int argc, char** argv) {
    parse_args(argc, argv);
    const uint32_t n = size;
    const uint64_t bytes = uint64_t(n) * sizeof(uint32_t);
    const uint32_t granule = 1u << 20;

    vx_device_h dev = nullptr;
    CHECK(vx_device_open(0, &dev));
    vx_queue_info_t qi0 = { sizeof(qi0), nullptr, VX_QUEUE_PRIORITY_NORMAL, 0 };
    vx_queue_info_t qi1 = qi0;
    qi1.flags |= VX_QUEUE_FLAG_HW_QUEUE(1);
    vx_queue_h qh = nullptr, qm = nullptr;
    CHECK(vx_queue_create(dev, &qi0, &qh));   // H = tenant 0
    CHECK(vx_queue_create(dev, &qi1, &qm));   // M = tenant 1

    vx_module_h mod = nullptr;
    vx_kernel_h kern = nullptr;
    CHECK(vx_module_load_file(dev, "kernel.vxbin", &mod));
    CHECK(vx_module_get_kernel(mod, "main", &kern));
    uint64_t pc = 0;
    CHECK(vx_kernel_address(kern, &pc));
    vx_buffer_h dst = nullptr;
    kernel_arg_t a{};
    a.num_points = n;
    CHECK(vx_buffer_create(dev, bytes, VX_MEM_READ_WRITE, &dst));
    CHECK(vx_buffer_address(dst, &a.dst_addr));
    const uint32_t code_granule = uint32_t(pc) & ~(granule - 1);
    const uint32_t dst_granule  = uint32_t(a.dst_addr) & ~(granule - 1);
    std::printf("cfgread: n=%u window=0x%03x..0x%03x code=0x%08x dst=0x%08x\n", n,
                DCR_CHECKER_STATE_BEGIN, DCR_CHECKER_STATE_END - 1, code_granule, dst_granule);

    const std::vector<uint32_t> before_h = read_window(qh), before_m = read_window(qm);

    // H's committed claims: its code and its output, the output granted to M.
    const uint32_t RW = CHECKER_PERM_R | CHECKER_PERM_W;
    const uint32_t committed[][2] = {
        { DCR_CHECKER_BUF_BASE, code_granule }, { DCR_CHECKER_BUF_SIZE, granule },
        { DCR_CHECKER_BUF_OWNER, 0 }, { DCR_CHECKER_BUF_PERMS, RW | 0x4 },
        { DCR_CHECKER_BUF_SHARED, 0 }, { DCR_CHECKER_BUF_GRANTEE, 0 },
        { DCR_CHECKER_BUF_JOINT, 0 }, { DCR_CHECKER_BUF_CONFINED, 0 },
        { DCR_CHECKER_BUF_EPOCH, 0x00005A5Au }, { DCR_CHECKER_BUF_COMMIT, 1 },
        { DCR_CHECKER_BUF_BASE, dst_granule }, { DCR_CHECKER_BUF_SIZE, granule },
        { DCR_CHECKER_BUF_OWNER, 0 }, { DCR_CHECKER_BUF_PERMS, RW },
        { DCR_CHECKER_BUF_SHARED, CHECKER_PERM_R }, { DCR_CHECKER_BUF_GRANTEE, 1 },
        { DCR_CHECKER_BUF_JOINT, 0 }, { DCR_CHECKER_BUF_CONFINED, 1 },
        { DCR_CHECKER_BUF_EPOCH, 0x00005A5Au }, { DCR_CHECKER_BUF_COMMIT, 1 },
    };
    for (const auto& w : committed) dcr(qh, w[0], w[1]);
    CHECK(vx_queue_finish(qh, VX_TIMEOUT_INFINITE));

    uint32_t grid[1], block[1];
    CHECK(vx_device_max_occupancy_grid(dev, 1, &n, grid, block));
    vx_launch_info_t li{};
    li.struct_size  = sizeof(li);
    li.kernel       = kern;
    li.args_host    = &a;
    li.args_size    = sizeof(a);
    li.ndim         = 1;
    li.grid_dim[0]  = grid[0];
    li.block_dim[0] = block[0];
    CHECK(vx_enqueue_launch(qh, &li, 0, nullptr, nullptr));
    std::vector<uint32_t> r(n, 0);
    CHECK(vx_enqueue_read(qh, r.data(), dst, 0, bytes, 0, nullptr, nullptr));
    // A register H may read: its own launch argument, as H last wrote it.
    uint32_t live_h = 0, live_m = 0;
    dcr(qh, DCR_KMU_STARTUP_ARG0, 0x5EEDF00Du);
    CHECK(vx_enqueue_dcr_read(qh, DCR_KMU_STARTUP_ARG0, &live_h, 0, nullptr, nullptr));
    CHECK(vx_enqueue_dcr_read(qm, DCR_KMU_STARTUP_ARG0, &live_m, 0, nullptr, nullptr));
    CHECK(vx_queue_finish(qm, VX_TIMEOUT_INFINITE));
    CHECK(vx_queue_finish(qh, VX_TIMEOUT_INFINITE));

    // H's staged, uncommitted claim, left in its staging registers.
    const uint32_t staged[][2] = {
        { DCR_CHECKER_BUF_BASE, 0x9AB00000u }, { DCR_CHECKER_BUF_SIZE, 0x00300000u },
        { DCR_CHECKER_BUF_OWNER, 0 }, { DCR_CHECKER_BUF_PERMS, CHECKER_PERM_R },
        { DCR_CHECKER_BUF_SHARED, RW }, { DCR_CHECKER_BUF_GRANTEE, 1 },
        { DCR_CHECKER_BUF_JOINT, 0x2 }, { DCR_CHECKER_BUF_CONFINED, 1 },
        { DCR_CHECKER_BUF_EPOCH, 0x0000C3C3u },
    };
    for (const auto& w : staged) dcr(qh, w[0], w[1]);
    CHECK(vx_queue_finish(qh, VX_TIMEOUT_INFINITE));

    const std::vector<uint32_t> after_m = read_window(qm), after_h = read_window(qh);

    uint32_t right = 0;
    for (uint32_t i = 0; i < n; ++i) right += (r[i] == VALUE(i));
    expect(right == n, "H's kernel runs under its committed claims");
    expect(live_h == 0x5EEDF00Du, "the same read returns H's own launch register");
    expect(live_m != 0x5EEDF00Du, "and M's read of it does not return H's value");

    auto same = [](const std::vector<uint32_t>& x, const std::vector<uint32_t>& y, const char* who) {
        uint32_t diff = 0;
        for (uint32_t i = 0; i < WINDOW; ++i) {
            if (x[i] != y[i]) {
                if (diff < 8) std::printf("    %s 0x%03x: before=0x%08x after=0x%08x\n",
                                          who, DCR_CHECKER_STATE_BEGIN + i, x[i], y[i]);
                ++diff;
            }
        }
        return diff;
    };
    auto shows = [&](const std::vector<uint32_t>& v) {
        uint32_t hits = 0;
        for (uint32_t x : v) {
            for (const auto& w : committed) hits += (w[1] > 2 && x == w[1]);
            for (const auto& w : staged)    hits += (w[1] > 2 && x == w[1]);
        }
        return hits;
    };
    expect(same(before_m, after_m, "M") == 0, "M reads all 64 registers: each unchanged by H's setup");
    expect(same(before_h, after_h, "H") == 0, "H reads all 64 registers: each unchanged by its own setup");
    expect(shows(after_m) + shows(after_h) == 0, "no word read equals a value H committed or staged");

    vx_buffer_release(dst);
    vx_kernel_release(kern);
    vx_module_release(mod);
    vx_queue_release(qm);
    vx_queue_release(qh);
    vx_device_dump_perf(dev, stdout);
    vx_device_release(dev);

    if (errors) {
        std::printf("FAILED! (%d checks)\n", errors);
        return 1;
    }
    std::printf("PASSED!\n");
    return 0;
}
