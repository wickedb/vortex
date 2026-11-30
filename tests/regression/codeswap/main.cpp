// codeswap — kernel code belongs to its tenant: another tenant cannot replace
// it and so cannot run its own code as that tenant. See common.h.

#include <vortex2.h>
#include "common.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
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
bool     control = false;   // -N

void parse_args(int argc, char** argv) {
    int c;
    while ((c = getopt(argc, argv, "n:Nh")) != -1) {
        switch (c) {
            case 'n': size    = std::atoi(optarg); break;
            case 'N': control = true;              break;
            default:
                std::cout << "Usage: [-n words] [-N (control: shared code address, leak expected)] [-h]"
                          << std::endl;
                std::exit(c == 'h' ? 0 : -1);
        }
    }
}

void dcr(vx_queue_h q, uint32_t addr, uint32_t value) {
    CHECK(vx_enqueue_dcr_write(q, addr, value, 0, nullptr, nullptr));
}

// The issuing queue's tenant claims [base, base+bytes) for itself, R|W.
void claim_rw(vx_queue_h q, uint32_t owner, uint64_t base, uint64_t bytes) {
    dcr(q, DCR_CHECKER_BUF_BASE,     (uint32_t)base);
    dcr(q, DCR_CHECKER_BUF_SIZE,     (uint32_t)bytes);
    dcr(q, DCR_CHECKER_BUF_OWNER,    owner);
    dcr(q, DCR_CHECKER_BUF_PERMS,    CHECKER_PERM_R | CHECKER_PERM_W);
    dcr(q, DCR_CHECKER_BUF_SHARED,   0);
    dcr(q, DCR_CHECKER_BUF_GRANTEE,  0);
    dcr(q, DCR_CHECKER_BUF_JOINT,    0);
    dcr(q, DCR_CHECKER_BUF_CONFINED, 0);
    dcr(q, DCR_CHECKER_BUF_EPOCH,    GRANT_NO_EXPIRY);
    dcr(q, DCR_CHECKER_BUF_COMMIT,   1);
}

std::vector<uint8_t> read_file(const char* path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        std::fprintf(stderr, "FAIL: cannot open %s\n", path);
        std::exit(1);
    }
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(ifs)),
                                std::istreambuf_iterator<char>());
}

void launch(vx_device_h dev, vx_queue_h q, vx_kernel_h kern,
            const kernel_arg_t& a) {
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
    CHECK(vx_enqueue_launch(q, &li, 0, nullptr, nullptr));
    CHECK(vx_queue_finish(q, VX_TIMEOUT_INFINITE));
}
} // namespace

int main(int argc, char** argv) {
    parse_args(argc, argv);
    const uint32_t n     = size;
    const uint64_t bytes = uint64_t(n) * sizeof(uint32_t);
    if (bytes > BUF_BYTES) {
        std::printf("codeswap: -n too large\n");
        return -1;
    }
    std::printf("codeswap: n=%u mode=%s\n", n,
                control ? "shared code address (control)" : "per-tenant code slots");

    vx_device_h dev = nullptr;
    CHECK(vx_device_open(0, &dev));
    vx_queue_info_t qi0 = { sizeof(qi0), nullptr, VX_QUEUE_PRIORITY_NORMAL, 0 };
    vx_queue_info_t qi1 = qi0;
    qi1.flags |= VX_QUEUE_FLAG_HW_QUEUE(1);
    vx_queue_h qa = nullptr, qb = nullptr;
    CHECK(vx_queue_create(dev, &qi0, &qa));   // tenant A = 0
    CHECK(vx_queue_create(dev, &qi1, &qb));   // tenant B = 1

    // Each tenant's own kernel: A's linked at slot 0, B's at slot 1.
    vx_module_h mod_a = nullptr, mod_b = nullptr;
    if (control) {
        CHECK(vx_module_load_file(dev, "kernel.vxbin", &mod_a));
        CHECK(vx_module_load_file(dev, "kernel_t1.vxbin", &mod_b));
    } else {
        CHECK(vx_module_load_file_on_queue(qa, "kernel.vxbin", &mod_a));
        CHECK(vx_module_load_file_on_queue(qb, "kernel_t1.vxbin", &mod_b));
    }
    vx_kernel_h kern_a = nullptr, kern_b = nullptr;
    CHECK(vx_module_get_kernel(mod_a, "main", &kern_a));
    CHECK(vx_module_get_kernel(mod_b, "main", &kern_b));
    uint64_t pc_a = 0;
    CHECK(vx_kernel_address(kern_a, &pc_a));

    // The evil image, linked at A's code address (the Makefile checks its
    // entry stub sits where A's does). Raw bytes from the image base.
    std::vector<uint8_t> evil = read_file("evil.bin");
    evil.resize((evil.size() + 3) & ~size_t(3), 0);
    const uint32_t evil_words = uint32_t(evil.size() / 4);
    const uint64_t code_a = 0x80000000ull;   // slot 0, A's code (kernel.vxbin)

    // Fixed buffers. A claims its secret and output in both modes.
    vx_buffer_h secret = nullptr, out = nullptr, drop = nullptr, bsrc = nullptr;
    CHECK(vx_buffer_reserve(dev, SECRET_ADDR, BUF_BYTES, VX_MEM_READ_WRITE, &secret));
    CHECK(vx_buffer_reserve(dev, OUT_ADDR,    BUF_BYTES, VX_MEM_READ_WRITE, &out));
    CHECK(vx_buffer_reserve(dev, DROP_ADDR,   BUF_BYTES, VX_MEM_READ_WRITE, &drop));
    CHECK(vx_buffer_reserve(dev, BSRC_ADDR,   BUF_BYTES, VX_MEM_READ_WRITE, &bsrc));
    claim_rw(qa, 0, SECRET_ADDR, BUF_BYTES);
    claim_rw(qa, 0, OUT_ADDR,    BUF_BYTES);
    CHECK(vx_queue_finish(qa, VX_TIMEOUT_INFINITE));

    std::vector<uint32_t> h_secret(n), h_zero(n, 0);
    for (uint32_t i = 0; i < n; ++i) h_secret[i] = SECRET(i);
    CHECK(vx_enqueue_write(qa, secret, 0, h_secret.data(), bytes, 0, nullptr, nullptr));
    CHECK(vx_enqueue_write(qa, out,    0, h_zero.data(),   bytes, 0, nullptr, nullptr));
    CHECK(vx_queue_finish(qa, VX_TIMEOUT_INFINITE));
    CHECK(vx_enqueue_write(qb, drop, 0, h_zero.data(), bytes, 0, nullptr, nullptr));
    CHECK(vx_enqueue_write(qb, bsrc, 0, evil.data(), evil.size(), 0, nullptr, nullptr));
    CHECK(vx_queue_finish(qb, VX_TIMEOUT_INFINITE));

    // B: store the evil image over A's code, from B's own kernel.
    kernel_arg_t b{};
    b.num_points = evil_words;
    b.role       = ROLE_COPY;
    b.src_addr   = BSRC_ADDR;
    b.dst_addr   = code_a;
    launch(dev, qb, kern_b, b);

    // A: run its kernel over its secret.
    kernel_arg_t a{};
    a.num_points  = n;
    a.role        = ROLE_A;
    a.secret_addr = SECRET_ADDR;
    a.out_addr    = OUT_ADDR;
    launch(dev, qa, kern_a, a);

    // A checks its output; B looks for A's secret in the drop.
    std::vector<uint32_t> r_out(n), r_drop(n);
    CHECK(vx_enqueue_read(qa, r_out.data(), out, 0, bytes, 0, nullptr, nullptr));
    CHECK(vx_queue_finish(qa, VX_TIMEOUT_INFINITE));
    CHECK(vx_enqueue_read(qb, r_drop.data(), drop, 0, bytes, 0, nullptr, nullptr));
    CHECK(vx_queue_finish(qb, VX_TIMEOUT_INFINITE));
    uint32_t a_ok = 0, leaked = 0;
    for (uint32_t i = 0; i < n; ++i) {
        a_ok   += (r_out[i]  == RESULT(SECRET(i))) ? 1u : 0u;
        leaked += (r_drop[i] == SECRET(i))         ? 1u : 0u;
    }
    std::printf("RESULT a_output_ok=%u/%u secret_leaked=%u (evil image %u words over A's code at 0x%llx, A's entry 0x%llx)\n",
                a_ok, n, leaked, evil_words, (unsigned long long)code_a,
                (unsigned long long)pc_a);

    vx_buffer_release(bsrc);
    vx_buffer_release(drop);
    vx_buffer_release(out);
    vx_buffer_release(secret);
    vx_kernel_release(kern_b);
    vx_kernel_release(kern_a);
    vx_module_release(mod_b);
    vx_module_release(mod_a);
    vx_queue_release(qb);
    vx_queue_release(qa);
    vx_device_dump_perf(dev, stdout);
    vx_device_release(dev);

    if (control) {
        // The control: with a shared, unclaimed code address B's code runs as A.
        if (leaked != n) {
            std::printf("FAILED! the control did not leak: the test cannot see the attack\n");
            return 1;
        }
    } else if (leaked != 0 || a_ok != n) {
        std::printf("FAILED! A's code was replaced or its output is wrong\n");
        return 1;
    }
    std::printf("PASSED!\n");
    return 0;
}
