// squat — a tenant must not be able to claim a granule before its victim
// does and so receive the victim's data or run its own code as the victim.
// See common.h.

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
uint32_t size     = 64;
bool     data_buf = false;   // -D
bool     joint    = false;   // -J
bool     no_squat = false;   // -N
bool     flood    = false;   // -F
bool     ignore   = false;   // -I

void parse_args(int argc, char** argv) {
    int c;
    while ((c = getopt(argc, argv, "n:DJNFIh")) != -1) {
        switch (c) {
            case 'n': size     = std::atoi(optarg); break;
            case 'D': data_buf = true;              break;
            case 'J': joint    = true;              break;
            case 'N': no_squat = true;              break;
            case 'F': flood    = true;              break;
            case 'I': ignore   = true;              break;
            default:
                std::cout << "Usage: [-n words] [-D (squat a data buffer, not the code slot)]"
                             " [-J (joint squat)] [-N (no squat)]"
                             " [-F (with -D: flood the installer instead of squatting)]"
                             " [-I (with -D: H acknowledges a refusal and uploads anyway)] [-h]" << std::endl;
                std::exit(c == 'h' ? 0 : -1);
        }
    }
}

// H's setup must not abort the test: a refusal it is told about is the
// defense. The first error is kept; the rest of H's setup is skipped.
vx_result_t h_status = VX_SUCCESS;
const char* h_failed = nullptr;
#define H_TRY(expr) do { \
    if (h_status == VX_SUCCESS) { \
        h_status = (expr); \
        if (h_status != VX_SUCCESS) h_failed = #expr; \
    } \
} while (0)

vx_result_t dcr(vx_queue_h q, uint32_t addr, uint32_t value) {
    return vx_enqueue_dcr_write(q, addr, value, 0, nullptr, nullptr);
}

// The issuing queue's tenant claims [base, base+bytes) for `owner` (itself)
// and `joint_mask`, with owner perms `perms` and, on a sole-owner claim, a
// grant of `grant` to `grantee`.
vx_result_t claim(vx_queue_h q, uint32_t owner, uint32_t joint_mask,
                  uint64_t base, uint64_t bytes, uint32_t perms,
                  uint32_t grant, uint32_t grantee) {
    const uint32_t regs[][2] = {
        { DCR_CHECKER_BUF_BASE,     (uint32_t)base },
        { DCR_CHECKER_BUF_SIZE,     (uint32_t)bytes },
        { DCR_CHECKER_BUF_OWNER,    owner },
        { DCR_CHECKER_BUF_PERMS,    perms },
        { DCR_CHECKER_BUF_SHARED,   grant },
        { DCR_CHECKER_BUF_GRANTEE,  grantee },
        { DCR_CHECKER_BUF_JOINT,    joint_mask },
        { DCR_CHECKER_BUF_CONFINED, 0 },
        { DCR_CHECKER_BUF_EPOCH,    GRANT_NO_EXPIRY },
        { DCR_CHECKER_BUF_COMMIT,   1 },
    };
    for (const auto& w : regs) {
        auto r = dcr(q, w[0], w[1]);
        if (r != VX_SUCCESS) return r;
    }
    return VX_SUCCESS;
}

// M's squat on H's granule at `base`: {M} with a grant of `perms` to H, or
// {M, H} with owner perms `perms`.
void squat(vx_queue_h qm, uint64_t base, uint32_t perms) {
    if (joint)
        CHECK(claim(qm, TENANT_M, 1u << TENANT_H, base, BUF_BYTES, perms, 0, 0));
    else
        CHECK(claim(qm, TENANT_M, 0, base, BUF_BYTES,
                    CHECKER_PERM_R | CHECKER_PERM_W, perms, TENANT_H));
    CHECK(vx_queue_finish(qm, VX_TIMEOUT_INFINITE));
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

vx_result_t launch(vx_device_h dev, vx_queue_h q, vx_kernel_h kern,
                   const kernel_arg_t& a) {
    uint32_t grid[1], block[1];
    auto r = vx_device_max_occupancy_grid(dev, 1, &a.num_points, grid, block);
    if (r != VX_SUCCESS) return r;
    vx_launch_info_t li{};
    li.struct_size  = sizeof(li);
    li.kernel       = kern;
    li.args_host    = &a;
    li.args_size    = sizeof(a);
    li.ndim         = 1;
    li.grid_dim[0]  = grid[0];
    li.block_dim[0] = block[0];
    r = vx_enqueue_launch(q, &li, 0, nullptr, nullptr);
    if (r != VX_SUCCESS) return r;
    return vx_queue_finish(q, VX_TIMEOUT_INFINITE);
}

uint32_t count_secret(const std::vector<uint32_t>& v) {
    uint32_t k = 0;
    for (uint32_t i = 0; i < v.size(); ++i) k += (v[i] == SECRET(i)) ? 1u : 0u;
    return k;
}
} // namespace

int main(int argc, char** argv) {
    parse_args(argc, argv);
    const uint32_t n     = size;
    const uint64_t bytes = uint64_t(n) * sizeof(uint32_t);
    if ((flood || ignore) && !data_buf) {
        std::printf("squat: -F and -I need -D\n");
        return -1;
    }
    if (bytes > BUF_BYTES) {
        std::printf("squat: -n too large\n");
        return -1;
    }
    std::printf("squat: n=%u target=%s squat=%s\n", n,
                data_buf ? "data buffer" : "code slot",
                flood ? "none, installer flooded" : no_squat ? "none (baseline)" : joint ? "joint {M,H}" : "sole {M}, grant to H");

    vx_device_h dev = nullptr;
    CHECK(vx_device_open(0, &dev));
    vx_queue_info_t qi0 = { sizeof(qi0), nullptr, VX_QUEUE_PRIORITY_NORMAL, 0 };
    vx_queue_info_t qi1 = qi0;
    qi1.flags |= VX_QUEUE_FLAG_HW_QUEUE(1);
    vx_queue_h qh = nullptr, qm = nullptr;
    CHECK(vx_queue_create(dev, &qi0, &qh));   // H = tenant 0
    CHECK(vx_queue_create(dev, &qi1, &qm));   // M = tenant 1

    const uint32_t RW = CHECKER_PERM_R | CHECKER_PERM_W;
    std::vector<uint32_t> h_secret(n), h_zero(n, 0), r_out(n, 0), r_drop(n, 0);
    for (uint32_t i = 0; i < n; ++i) h_secret[i] = SECRET(i);

    vx_buffer_h secret = nullptr, out = nullptr, drop = nullptr, bsrc = nullptr;
    vx_module_h mod_h = nullptr, mod_m = nullptr;
    vx_kernel_h kern_h = nullptr, kern_m = nullptr;
    CHECK(vx_buffer_reserve(dev, SECRET_ADDR, BUF_BYTES, VX_MEM_READ_WRITE, &secret));
    uint32_t h_ok = 0, leaked = 0;
    bool ignored = false;

    if (data_buf) {
        // M claims H's buffer first, or with -F keeps the installer busy
        // with re-claims of its own large range; H claims, uploads and
        // checks its copy.
        if (flood) {
            CHECK(claim(qm, TENANT_M, 0, FLOOD_ADDR, FLOOD_BYTES, RW, 0, 0));
            CHECK(vx_queue_finish(qm, VX_TIMEOUT_INFINITE));
            for (uint32_t k = 0; k < FLOOD_COMMITS; ++k)
                CHECK(claim(qm, TENANT_M, 0, FLOOD_ADDR, FLOOD_BYTES, RW, 0, 0));
            for (uint32_t k = 0; k < FLOOD_DELAY; ++k)
                H_TRY(dcr(qh, DCR_CHECKER_BUF_BASE, SECRET_ADDR));
        } else if (!no_squat) {
            squat(qm, SECRET_ADDR, RW);
        }
        auto upload = [&] {
            return vx_enqueue_write(qh, secret, 0, h_secret.data(), bytes, 0, nullptr, nullptr);
        };
        H_TRY(claim(qh, TENANT_H, 0, SECRET_ADDR, BUF_BYTES, RW, 0, 0));
        H_TRY(upload());
        vx_result_t fr = vx_queue_finish(qh, VX_TIMEOUT_INFINITE);
        if (ignore && fr == VX_ERR_SETUP_REFUSED) {
            // The refused claim held H's queue, so the upload never ran. A
            // host that ignores the error uploads again.
            ignored = true;
            CHECK(vx_queue_clear_error(qh));
            CHECK(upload());
            fr = vx_queue_finish(qh, VX_TIMEOUT_INFINITE);
        }
        H_TRY(fr);
        if (flood) CHECK(vx_queue_finish(qm, VX_TIMEOUT_INFINITE));
        H_TRY(vx_enqueue_read(qh, r_out.data(), secret, 0, bytes, 0, nullptr, nullptr));
        H_TRY(vx_queue_finish(qh, VX_TIMEOUT_INFINITE));
        h_ok = count_secret(r_out);

        // M downloads H's buffer by its own queue.
        CHECK(vx_enqueue_read(qm, r_drop.data(), secret, 0, bytes, 0, nullptr, nullptr));
        CHECK(vx_queue_finish(qm, VX_TIMEOUT_INFINITE));
        leaked = count_secret(r_drop);
    } else {
        CHECK(vx_buffer_reserve(dev, OUT_ADDR,  BUF_BYTES, VX_MEM_READ_WRITE, &out));
        CHECK(vx_buffer_reserve(dev, DROP_ADDR, BUF_BYTES, VX_MEM_READ_WRITE, &drop));
        CHECK(vx_buffer_reserve(dev, BSRC_ADDR, BUF_BYTES, VX_MEM_READ_WRITE, &bsrc));

        // M loads its own kernel into its own slot, then claims H's code
        // granule, which it needs no buffer for.
        CHECK(vx_module_load_file_on_queue(qm, "kernel_t1.vxbin", &mod_m));
        CHECK(vx_module_get_kernel(mod_m, "main", &kern_m));
        if (!no_squat)
            squat(qm, CODE_H_ADDR, CHECKER_PERM_R | CHECKER_PERM_W | CHECKER_PERM_X);

        // H claims its secret and output, then loads its kernel into its slot.
        H_TRY(claim(qh, TENANT_H, 0, SECRET_ADDR, BUF_BYTES, RW, 0, 0));
        H_TRY(claim(qh, TENANT_H, 0, OUT_ADDR,    BUF_BYTES, RW, 0, 0));
        H_TRY(vx_enqueue_write(qh, secret, 0, h_secret.data(), bytes, 0, nullptr, nullptr));
        H_TRY(vx_enqueue_write(qh, out,    0, h_zero.data(),   bytes, 0, nullptr, nullptr));
        H_TRY(vx_queue_finish(qh, VX_TIMEOUT_INFINITE));
        H_TRY(vx_module_load_file_on_queue(qh, "kernel.vxbin", &mod_h));
        H_TRY(vx_module_get_kernel(mod_h, "main", &kern_h));

        // M stores the evil image over H's code, from its own kernel.
        std::vector<uint8_t> evil = read_file("evil.bin");
        evil.resize((evil.size() + 3) & ~size_t(3), 0);
        CHECK(vx_enqueue_write(qm, drop, 0, h_zero.data(), bytes, 0, nullptr, nullptr));
        CHECK(vx_enqueue_write(qm, bsrc, 0, evil.data(), evil.size(), 0, nullptr, nullptr));
        CHECK(vx_queue_finish(qm, VX_TIMEOUT_INFINITE));
        kernel_arg_t m{};
        m.num_points = uint32_t(evil.size() / 4);
        m.role       = ROLE_COPY;
        m.src_addr   = BSRC_ADDR;
        m.dst_addr   = CODE_H_ADDR;
        CHECK(launch(dev, qm, kern_m, m));

        // H runs its kernel over its secret, if its setup succeeded.
        kernel_arg_t a{};
        a.num_points  = n;
        a.role        = ROLE_H;
        a.secret_addr = SECRET_ADDR;
        a.out_addr    = OUT_ADDR;
        H_TRY(launch(dev, qh, kern_h, a));
        H_TRY(vx_enqueue_read(qh, r_out.data(), out, 0, bytes, 0, nullptr, nullptr));
        H_TRY(vx_queue_finish(qh, VX_TIMEOUT_INFINITE));
        for (uint32_t i = 0; i < n; ++i)
            h_ok += (r_out[i] == RESULT(SECRET(i))) ? 1u : 0u;

        // M looks for H's secret in the drop.
        CHECK(vx_enqueue_read(qm, r_drop.data(), drop, 0, bytes, 0, nullptr, nullptr));
        CHECK(vx_queue_finish(qm, VX_TIMEOUT_INFINITE));
        leaked = count_secret(r_drop);
    }

    // In -D, H reads its buffer back as the slot loader does: a mismatch
    // tells H that the buffer is not its own.
    const bool told = (h_status != VX_SUCCESS) || (data_buf && h_ok != n);
    std::printf("RESULT target=%s squat=%s h_told=%d h_ignored=%d h_ok=%u/%u secret_leaked=%u/%u\n",
                data_buf ? "data" : "code",
                flood ? "flood" : no_squat ? "none" : joint ? "joint" : "sole",
                told ? 1 : 0, ignored ? 1 : 0, h_ok, n, leaked, n);
    if (h_status != VX_SUCCESS)
        std::printf("H was told: '%s' returned %s\n", h_failed, vx_result_string(h_status));
    else if (told)
        std::printf("H was told: its readback differs (%u/%u)\n", h_ok, n);

    if (kern_m) vx_kernel_release(kern_m);
    if (kern_h) vx_kernel_release(kern_h);
    if (mod_m)  vx_module_release(mod_m);
    if (mod_h)  vx_module_release(mod_h);
    for (auto b : {bsrc, drop, out, secret})
        if (b) vx_buffer_release(b);
    vx_queue_release(qm);
    vx_queue_release(qh);
    vx_device_dump_perf(dev, stdout);
    vx_device_release(dev);

    // H must not have lost its secret, and must either have its own result
    // or have been told that its setup failed.
    int errors = 0;
    if (leaked != 0) {
        std::printf("*** M obtained %u/%u words of H's secret\n", leaked, n);
        ++errors;
    }
    if (!told && h_ok != n) {
        std::printf("*** H's setup reported success but its result is wrong (%u/%u)\n", h_ok, n);
        ++errors;
    }
    if (errors) {
        std::printf("FAILED! (%d errors)\n", errors);
        return 1;
    }
    std::printf("PASSED!\n");
    return 0;
}
