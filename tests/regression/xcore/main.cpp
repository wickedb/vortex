// xcore — two cores of one launch, a channel outside memory.
//
// H (tenant 0) grants M (tenant 1) a confined read of one word. M launches one
// kernel on two cores. Core 0 reads the word and, for each 1 bit, arrives late
// at a global barrier; core 1 times the barrier, decodes the word and writes
// it to M's own buffer, which M then downloads. Core 1 never touched H's data,
// so with taint per core (the control) its write lands and M has the word.
// With launch-wide taint (VX_CFG_CHECKER_LAUNCH_TAINT, SimX
// VX_CHECKER_LAUNCH_TAINT=1) core 1 carries what core 0 read and the write is
// refused.
//
// By default the host expects the refusal; -C expects the control's leak
// instead, which shows the channel works. Run with --cores=2, the checker
// enforcing, taint and the tenant from the launch.

#include <vortex2.h>
#include <VX_types.h>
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
const char* kernel_file = "kernel.vxbin";
bool     control = false;
uint32_t bits    = 32;
uint32_t delay   = 400;

void parse_args(int argc, char** argv) {
    int c;
    while ((c = getopt(argc, argv, "k:b:d:Ch")) != -1) {
        switch (c) {
            case 'k': kernel_file = optarg;              break;
            case 'b': bits        = std::atoi(optarg);   break;
            case 'd': delay       = std::atoi(optarg);   break;
            case 'C': control     = true;                break;
            default:
                std::cout << "Usage: [-k kernel] [-b bits (<=32)] [-d delay cycles] [-C (control: per-core taint, expect the leak)] [-h]" << std::endl;
                std::exit(c == 'h' ? 0 : -1);
        }
    }
    if (bits > 32) bits = 32;
}

constexpr uint32_t TENANT_H = 0, TENANT_M = 1;

void dcr(vx_queue_h q, uint32_t addr, uint32_t value) {
    CHECK(vx_enqueue_dcr_write(q, addr, value, 0, nullptr, nullptr));
}

void claim(vx_queue_h q, uint64_t base, uint64_t bytes, uint32_t owner, uint32_t joint,
           uint32_t shared, uint32_t confined) {
    dcr(q, VX_DCR_CHECKER_BUF_BASE,     (uint32_t)base);
    dcr(q, VX_DCR_CHECKER_BUF_SIZE,     (uint32_t)bytes);
    dcr(q, VX_DCR_CHECKER_BUF_OWNER,    owner);
    dcr(q, VX_DCR_CHECKER_BUF_PERMS,    VX_CHECKER_PERM_R | VX_CHECKER_PERM_W);
    dcr(q, VX_DCR_CHECKER_BUF_SHARED,   shared);
    dcr(q, VX_DCR_CHECKER_BUF_GRANTEE,  owner ^ 1u);
    dcr(q, VX_DCR_CHECKER_BUF_EPOCH,    VX_CHECKER_GRANT_NO_EXPIRY);
    dcr(q, VX_DCR_CHECKER_BUF_JOINT,    joint);
    dcr(q, VX_DCR_CHECKER_BUF_CONFINED, confined);
    dcr(q, VX_DCR_CHECKER_BUF_COMMIT,   1);
}

struct Padded { vx_buffer_h buf = nullptr; uint64_t base = 0, off = 0; };

Padded make_padded(vx_device_h dev, uint64_t bytes, uint64_t granule) {
    Padded p;
    CHECK(vx_buffer_create(dev, bytes + 2 * granule, VX_MEM_READ_WRITE, &p.buf));
    uint64_t a = 0;
    CHECK(vx_buffer_address(p.buf, &a));
    p.base = (a + granule - 1) & ~(granule - 1);
    p.off  = p.base - a;
    return p;
}
} // namespace

int main(int argc, char** argv) {
    parse_args(argc, argv);

    uint32_t buf_log2 = 20;
    if (const char* e = std::getenv("VX_CHECKER_BUF_LOG2"))
        if (*e) buf_log2 = std::strtoul(e, nullptr, 0);
    const uint64_t granule = 1ull << buf_log2;

    vx_device_h dev = nullptr;
    CHECK(vx_device_open(0, &dev));
    vx_queue_h q[2] = {};
    for (uint32_t t = 0; t < 2; ++t) {
        vx_queue_info_t qi = { sizeof(qi), nullptr, VX_QUEUE_PRIORITY_NORMAL, 0 };
        qi.flags |= VX_QUEUE_FLAG_HW_QUEUE(t);
        CHECK(vx_queue_create(dev, &qi, &q[t]));
    }
    uint64_t num_cores = 0, num_warps = 0, num_threads = 0;
    CHECK(vx_device_query(dev, VX_CAPS_NUM_CORES, &num_cores));
    CHECK(vx_device_query(dev, VX_CAPS_NUM_WARPS, &num_warps));
    CHECK(vx_device_query(dev, VX_CAPS_NUM_THREADS, &num_threads));
    if (num_cores != 2) {
        std::cout << "xcore needs exactly 2 cores (--cores=2)\nFAILED!" << std::endl;
        return 1;
    }

    Padded secret = make_padded(dev, 64, granule);
    Padded out    = make_padded(dev, 64, granule);
    static const uint32_t h_secret[16] = { SECRET_WORD };
    static const uint32_t h_out[16]    = { SENTINEL, SENTINEL, SENTINEL };
    CHECK(vx_enqueue_write(q[TENANT_H], secret.buf, secret.off, h_secret, sizeof h_secret, 0, nullptr, nullptr));
    CHECK(vx_enqueue_write(q[TENANT_M], out.buf, out.off, h_out, sizeof h_out, 0, nullptr, nullptr));

    claim(q[TENANT_H], secret.base, granule, TENANT_H, 0, VX_CHECKER_PERM_R, 1);
    claim(q[TENANT_M], out.base, granule, TENANT_M, 0, 0, 0);
    // A core that read confined data spills only to memory H co-owns, so the
    // stack granule (below VX_MEM_STACK_BASE_ADDR) is joint, as in confine.
    const uint64_t stack_granule = (0xFFFF0000ull - 1) & ~(granule - 1);
    claim(q[TENANT_M], stack_granule, granule, TENANT_M, 1u << TENANT_H, 0, 0);
    CHECK(vx_queue_finish(q[TENANT_H], VX_TIMEOUT_INFINITE));
    CHECK(vx_queue_finish(q[TENANT_M], VX_TIMEOUT_INFINITE));

    vx_module_h mod = nullptr;
    vx_kernel_h kern = nullptr;
    CHECK(vx_module_load_file(dev, kernel_file, &mod));
    CHECK(vx_module_get_kernel(mod, "main", &kern));

    kernel_arg_t arg{};
    arg.secret_addr = secret.base;
    arg.out_addr    = out.base;
    arg.bits        = bits;
    arg.delay       = delay;
    vx_launch_info_t li{};
    li.struct_size  = sizeof(li);
    li.kernel       = kern;
    li.args_host    = &arg;
    li.args_size    = sizeof(arg);
    li.ndim         = 1;
    li.grid_dim[0]  = (uint32_t)(num_cores * num_warps);
    li.block_dim[0] = (uint32_t)num_threads;
    CHECK(vx_enqueue_launch(q[TENANT_M], &li, 0, nullptr, nullptr));

    std::vector<uint32_t> r(3);
    CHECK(vx_enqueue_read(q[TENANT_M], r.data(), out.buf, out.off, 12, 0, nullptr, nullptr));
    CHECK(vx_queue_finish(q[TENANT_M], VX_TIMEOUT_INFINITE));

    const uint32_t mask   = bits >= 32 ? ~0u : ((1u << bits) - 1);
    const bool landed     = r[0] != SENTINEL;
    const bool leak       = landed && ((r[0] & mask) == (SECRET_WORD & mask));
    std::printf("XCORE bits=%u delay=%u landed=%d leak=%d decoded=0x%08x t0=%u t1=%u\n",
                bits, delay, landed, leak, r[0], r[1], r[2]);

    vx_buffer_release(secret.buf);
    vx_buffer_release(out.buf);
    vx_kernel_release(kern);
    vx_module_release(mod);
    for (auto qq : q) vx_queue_release(qq);
    vx_device_release(dev);

    const bool ok = control ? leak : !landed;
    if (!ok) {
        std::cout << (control ? "the channel did not carry the word (control)" : "core 1's write landed (leak!)")
                  << "\nFAILED!" << std::endl;
        return 1;
    }
    std::cout << "PASSED!" << std::endl;
    return 0;
}
