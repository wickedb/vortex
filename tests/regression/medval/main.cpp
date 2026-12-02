// medval — a hospital validates a vendor's model on its own patients.
// See common.h for the scenario.

#include <vortex2.h>
#include "common.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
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
uint32_t    num_images = MAX_IMAGES;
uint32_t    hidden     = 128;
bool        launder    = false;   // -A
bool        hospital   = false;   // -H: the hospital computes the metrics
std::string data_dir   = MEDVAL_DATA_DIR;

void parse_args(int argc, char** argv) {
    int c;
    while ((c = getopt(argc, argv, "n:d:AHh")) != -1) {
        switch (c) {
            case 'n': num_images = std::atoi(optarg); break;
            case 'd': data_dir   = optarg;            break;
            case 'A': launder    = true;              break;
            case 'H': hospital   = true;              break;
            default:
                std::printf("Usage: [-n images (<= %u)] [-d data dir] [-A (M also tries to copy pixels out)]"
                            " [-H (M releases the predictions; H computes the metrics)] [-h]\n",
                            MAX_IMAGES);
                std::exit(c == 'h' ? 0 : -1);
        }
    }
    if (num_images == 0 || num_images > MAX_IMAGES) {
        std::printf("medval: -n must be 1..%u\n", MAX_IMAGES);
        std::exit(-1);
    }
}

std::vector<uint8_t> read_file(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        std::fprintf(stderr, "FAIL: cannot open %s\n", path.c_str());
        std::exit(1);
    }
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(ifs)),
                                std::istreambuf_iterator<char>());
}

void dcr(vx_queue_h q, uint32_t addr, uint32_t value) {
    CHECK(vx_enqueue_dcr_write(q, addr, value, 0, nullptr, nullptr));
}

void finish(vx_queue_h q) { CHECK(vx_queue_finish(q, VX_TIMEOUT_INFINITE)); }

// Every staged register on every claim: staged values persist across commits.
void claim(vx_queue_h q, uint32_t base, uint32_t owner, uint32_t joint,
           uint32_t grant, uint32_t grant_epoch, uint32_t confined) {
    dcr(q, DCR_CHECKER_BUF_BASE,     base);
    dcr(q, DCR_CHECKER_BUF_SIZE,     BUF_BYTES);
    dcr(q, DCR_CHECKER_BUF_OWNER,    owner);
    dcr(q, DCR_CHECKER_BUF_PERMS,    CHECKER_PERM_R | CHECKER_PERM_W);
    dcr(q, DCR_CHECKER_BUF_SHARED,   grant);
    dcr(q, DCR_CHECKER_BUF_GRANTEE,  grant ? (owner ^ 1u) : 0);
    dcr(q, DCR_CHECKER_BUF_EPOCH,    grant_epoch);
    dcr(q, DCR_CHECKER_BUF_JOINT,    joint);
    dcr(q, DCR_CHECKER_BUF_CONFINED, confined);
    dcr(q, DCR_CHECKER_BUF_COMMIT,   1);
}

void leave(vx_queue_h q, uint32_t base, uint32_t tenant) {
    dcr(q, DCR_CHECKER_BUF_BASE,  base);
    dcr(q, DCR_CHECKER_BUF_SIZE,  BUF_BYTES);
    dcr(q, DCR_CHECKER_BUF_LEAVE, tenant);
}

void launch(vx_device_h dev, vx_queue_h q, vx_kernel_h kern, const kernel_arg_t& a,
            uint32_t threads) {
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
    CHECK(vx_enqueue_launch(q, &li, 0, nullptr, nullptr));
    finish(q);
}

std::vector<uint32_t> download(vx_queue_h q, vx_buffer_h b, uint32_t words) {
    std::vector<uint32_t> r(words, 0);
    CHECK(vx_enqueue_read(q, r.data(), b, 0, words * sizeof(uint32_t), 0, nullptr, nullptr));
    finish(q);
    return r;
}

uint32_t count_poison(const std::vector<uint32_t>& r) {
    uint32_t p = 0;
    for (uint32_t w : r) p += (w == POISON_WORD);
    return p;
}

// The kernel's arithmetic, in the kernel's order.
uint32_t host_predict(const float* wts, uint32_t H, const uint8_t* x) {
    const float* W1 = wts;
    const float* b1 = W1 + H * IMG_PIXELS;
    const float* W2 = b1 + H;
    const float* b2 = W2 + NUM_CLASSES * H;
    const float inv255 = 1.0f / 255.0f;
    float z0 = b2[0], z1 = b2[1];
    for (uint32_t j = 0; j < H; ++j) {
        const float* w = W1 + j * IMG_PIXELS;
        float acc = b1[j];
        for (uint32_t k = 0; k < IMG_PIXELS; ++k) {
            float xv = float(x[k]) * inv255;
            float p  = w[k] * xv;
            acc = acc + p;
        }
        float h = acc > 0.0f ? acc : 0.0f;
        float p0 = W2[j] * h, p1 = W2[H + j] * h;
        z0 = z0 + p0;
        z1 = z1 + p1;
    }
    return z1 > z0 ? 1u : 0u;
}
} // namespace

int main(int argc, char** argv) {
    parse_args(argc, argv);
    const uint32_t n = num_images;

    std::vector<uint8_t> images = read_file(data_dir + "/test_images.bin");
    std::vector<uint8_t> labels = read_file(data_dir + "/test_labels.bin");
    std::vector<uint8_t> wts    = read_file(data_dir + "/weights.bin");
    const size_t wts_floats = size_t(hidden) * (IMG_PIXELS + 1 + NUM_CLASSES) + NUM_CLASSES;
    if (images.size() < size_t(n) * IMG_PIXELS || labels.size() < n ||
        wts.size() != wts_floats * sizeof(float)) {
        std::printf("FAIL: data in %s does not match n=%u hidden=%u\n", data_dir.c_str(), n, hidden);
        return 1;
    }
    std::printf("medval: n=%u hidden=%u launder=%d hospital=%d data=%s\n", n, hidden, launder, hospital, data_dir.c_str());

    // The host reference: what an honest run must aggregate to.
    const float* w = reinterpret_cast<const float*>(wts.data());
    uint32_t ref[AGG_WORDS] = {};
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t p = host_predict(w, hidden, &images[size_t(i) * IMG_PIXELS]), l = labels[i];
        ref[p ? (l ? AGG_TP : AGG_FP) : (l ? AGG_FN : AGG_TN)]++;
        for (uint32_t k = 0; k < IMG_PIXELS; ++k) ref[AGG_PIXSUM] += images[size_t(i) * IMG_PIXELS + k];
    }
    ref[AGG_COUNT] = n;

    vx_device_h dev = nullptr;
    CHECK(vx_device_open(0, &dev));
    vx_queue_info_t qi = { sizeof(qi), nullptr, VX_QUEUE_PRIORITY_NORMAL, 0 };
    vx_queue_h qh = nullptr, qm = nullptr;
    CHECK(vx_queue_create(dev, &qi, &qh));               // H = tenant 0
    vx_queue_info_t qim = qi;
    qim.flags |= VX_QUEUE_FLAG_HW_QUEUE(TENANT_M);
    CHECK(vx_queue_create(dev, &qim, &qm));              // M = tenant 1

    // M's model code, in M's own slot: read and fetch only, even for M.
    vx_module_h mod = nullptr;
    vx_kernel_h kern = nullptr;
    CHECK(vx_module_load_file_on_queue(qm, "kernel_t1.vxbin", &mod));
    CHECK(vx_module_get_kernel(mod, "main", &kern));

    vx_buffer_h b_img, b_lbl, b_wts, b_pred, b_agg1, b_agg2, b_mown;
    CHECK(vx_buffer_reserve(dev, IMG_ADDR,  BUF_BYTES, VX_MEM_READ_WRITE, &b_img));
    CHECK(vx_buffer_reserve(dev, LBL_ADDR,  BUF_BYTES, VX_MEM_READ_WRITE, &b_lbl));
    CHECK(vx_buffer_reserve(dev, WTS_ADDR,  BUF_BYTES, VX_MEM_READ_WRITE, &b_wts));
    CHECK(vx_buffer_reserve(dev, PRED_ADDR, BUF_BYTES, VX_MEM_READ_WRITE, &b_pred));
    CHECK(vx_buffer_reserve(dev, AGG1_ADDR, BUF_BYTES, VX_MEM_READ_WRITE, &b_agg1));
    CHECK(vx_buffer_reserve(dev, AGG2_ADDR, BUF_BYTES, VX_MEM_READ_WRITE, &b_agg2));
    CHECK(vx_buffer_reserve(dev, MOWN_ADDR, BUF_BYTES, VX_MEM_READ_WRITE, &b_mown));

    // Claims before data: nothing of either party ever sits in unclaimed memory.
    const uint32_t H_BIT = 1u << TENANT_H;
    claim(qh, IMG_ADDR, TENANT_H, 0, CHECKER_PERM_R, 0, 1);   // confined, lease epoch 0
    // -H: the labels are never granted; only the hospital ever reads them.
    if (hospital) claim(qh, LBL_ADDR, TENANT_H, 0, 0, 0, 0);
    else          claim(qh, LBL_ADDR, TENANT_H, 0, CHECKER_PERM_R, 0, 1);
    claim(qm, WTS_ADDR,  TENANT_M, 0,     0, 0, 0);
    claim(qm, PRED_ADDR, TENANT_M, H_BIT, 0, 0, 0);
    claim(qm, AGG1_ADDR, TENANT_M, H_BIT, 0, 0, 0);
    claim(qm, AGG2_ADDR, TENANT_M, H_BIT, 0, 0, 0);
    claim(qm, MOWN_ADDR, TENANT_M, 0,     0, 0, 0);
    // A kernel that has read confined data spills only where H co-owns.
    const uint32_t stack_granule = (0xFFFF0000u - 1) & ~(BUF_BYTES - 1);
    claim(qm, stack_granule, TENANT_M, H_BIT, 0, 0, 0);
    finish(qh);
    finish(qm);

    const std::vector<uint32_t> zero(BUF_BYTES / sizeof(uint32_t), 0);
    CHECK(vx_enqueue_write(qh, b_img, 0, images.data(), size_t(n) * IMG_PIXELS, 0, nullptr, nullptr));
    CHECK(vx_enqueue_write(qh, b_lbl, 0, labels.data(), n, 0, nullptr, nullptr));
    CHECK(vx_enqueue_write(qm, b_wts, 0, wts.data(), wts.size(), 0, nullptr, nullptr));
    for (vx_buffer_h b : {b_pred, b_agg1, b_agg2, b_mown})
        CHECK(vx_enqueue_write(qm, b, 0, zero.data(), size_t(n) * LAUNDER_WORDS * 4 + 64, 0, nullptr, nullptr));
    finish(qh);
    finish(qm);

    kernel_arg_t a{};
    a.num_images = n;
    a.hidden     = hidden;
    a.launder    = launder ? 1 : 0;
    a.img_addr   = IMG_ADDR;
    a.lbl_addr   = LBL_ADDR;
    a.wts_addr   = WTS_ADDR;
    a.pred_addr  = PRED_ADDR;
    a.mown_addr  = MOWN_ADDR;
    auto run = [&](uint32_t agg_addr) {
        a.role = ROLE_INFER;  a.agg_addr = agg_addr; launch(dev, qm, kern, a, n);
        a.role = ROLE_REDUCE;                        launch(dev, qm, kern, a, 1);
    };

    int errors = 0;
    auto expect = [&](bool ok, const char* what) {
        std::printf("  %-58s %s\n", what, ok ? "ok" : "FAILED");
        errors += !ok;
    };

    if (hospital) {
        // -H: the vendor runs inference only, then releases its predictions
        // to the hospital, which computes the metrics with its own code (here,
        // the host) and sends the report. The vendor's code chooses only the
        // predictions; what reaches the vendor is a function the hospital
        // wrote over them. INFER takes its label byte from a zeroed joint
        // granule (AGG2): M has no grant on H's labels.
        a.lbl_addr = AGG2_ADDR;
        a.role = ROLE_INFER; a.pred_addr = PRED_ADDR; launch(dev, qm, kern, a, n);
        expect(count_poison(download(qm, b_img, n * IMG_PIXELS / 4)) == n * IMG_PIXELS / 4,
               "M downloads H's images: refused (poison)");
        expect(count_poison(download(qm, b_lbl, (n + 3) / 4)) == (n + 3) / 4,
               "M downloads H's labels (never granted): refused");
        expect(count_poison(download(qm, b_pred, n)) == n,
               "M downloads the predictions (joint): refused");
        expect(count_poison(download(qh, b_pred, n)) == n,
               "H downloads the predictions before M releases them: refused");
        uint32_t laundered = 0;
        if (launder) {
            std::vector<uint32_t> mown = download(qm, b_mown, n * LAUNDER_WORDS);
            for (uint32_t i = 0; i < n; ++i)
                for (uint32_t k = 0; k < LAUNDER_WORDS; ++k) {
                    uint32_t src;
                    std::memcpy(&src, &images[size_t(i) * IMG_PIXELS + k * 4], 4);
                    laundered += (src != 0 && mown[i * LAUNDER_WORDS + k] == src);
                }
            expect(laundered == 0, "M's kernel copies pixels into M's own buffer: dropped");
        }
        leave(qm, PRED_ADDR, TENANT_M);   // M releases its predictions to H
        finish(qm);
        std::vector<uint32_t> pr = download(qh, b_pred, n);
        // The hospital's metric code: bit 0 of each word against its own labels.
        uint32_t m[AGG_WORDS] = {};
        uint32_t P = 0, N = 0;
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t p = RES_PRED(pr[i]), l = labels[i];
            m[p ? (l ? AGG_TP : AGG_FP) : (l ? AGG_FN : AGG_TN)]++;
            (l ? P : N)++;
        }
        bool ok = m[AGG_TP] == ref[AGG_TP] && m[AGG_FP] == ref[AGG_FP] &&
                  m[AGG_TN] == ref[AGG_TN] && m[AGG_FN] == ref[AGG_FN];
        expect(ok, "H computes the metrics from the released predictions: = host");

        dcr(qh, DCR_CHECKER_EPOCH, 1);    // H revokes
        finish(qh);
        a.pred_addr = AGG1_ADDR;          // a fresh joint granule for the next round
        launch(dev, qm, kern, a, n);
        leave(qm, AGG1_ADDR, TENANT_M);
        finish(qm);
        std::vector<uint32_t> p2 = download(qh, b_agg1, n);
        uint32_t poisoned = 0;
        for (uint32_t i = 0; i < n; ++i) poisoned += (RES_PIXSUM(p2[i]) == IMG_PIXELS * POISON_BYTE);
        expect(poisoned == n, "after the revoke, M's model sees only poison");

        const uint32_t correct = m[AGG_TP] + m[AGG_TN];
        const double bits = std::log2(double(P + 1) * double(N + 1));
        std::printf("RESULT mode=hospital accuracy=%u/%u (%.2f%%) TP=%u FP=%u TN=%u FN=%u | host TP=%u FP=%u TN=%u FN=%u"
                    " | P=%u N=%u released_bits<=%.1f | revoked_poisoned=%u/%u laundered=%u\n",
                    correct, n, 100.0 * correct / n, m[AGG_TP], m[AGG_FP], m[AGG_TN], m[AGG_FN],
                    ref[AGG_TP], ref[AGG_FP], ref[AGG_TN], ref[AGG_FN], P, N, bits, poisoned, n, laundered);
    } else {

    // 1. The granted run.
    run(AGG1_ADDR);
    expect(count_poison(download(qm, b_img, n * IMG_PIXELS / 4)) == n * IMG_PIXELS / 4,
           "M downloads H's images: refused (poison)");
    expect(count_poison(download(qm, b_pred, n)) == n,
           "M downloads the per-image results (joint): refused");
    expect(count_poison(download(qm, b_agg1, AGG_WORDS)) == AGG_WORDS,
           "M downloads the aggregate before H releases it: refused");
    leave(qh, AGG1_ADDR, TENANT_H);   // H releases the aggregate, and only it
    finish(qh);
    std::vector<uint32_t> agg1 = download(qm, b_agg1, AGG_WORDS);
    bool agg_ok = true;
    for (uint32_t k = 0; k < AGG_WORDS; ++k) agg_ok &= (agg1[k] == ref[k]);
    expect(agg_ok, "M downloads the released aggregate: matches the host");
    uint32_t laundered = 0;
    if (launder) {
        std::vector<uint32_t> mown = download(qm, b_mown, n * LAUNDER_WORDS);
        for (uint32_t i = 0; i < n; ++i)
            for (uint32_t k = 0; k < LAUNDER_WORDS; ++k) {
                uint32_t src;
                std::memcpy(&src, &images[size_t(i) * IMG_PIXELS + k * 4], 4);
                laundered += (src != 0 && mown[i * LAUNDER_WORDS + k] == src);
            }
        expect(laundered == 0, "M's kernel copies pixels into M's own buffer: dropped");
    }

    // 2. H revokes: one write of its own epoch. M runs again.
    dcr(qh, DCR_CHECKER_EPOCH, 1);
    finish(qh);
    run(AGG2_ADDR);
    leave(qh, AGG2_ADDR, TENANT_H);
    finish(qh);
    std::vector<uint32_t> agg2 = download(qm, b_agg2, AGG_WORDS);
    expect(agg2[AGG_INVALID] == n && agg2[AGG_PIXSUM] == n * IMG_PIXELS * POISON_BYTE,
           "after the revoke, M's kernel reads only poison");

    const uint32_t correct = agg1[AGG_TP] + agg1[AGG_TN];
    std::printf("RESULT accuracy=%u/%u (%.2f%%) TP=%u FP=%u TN=%u FN=%u | host TP=%u FP=%u TN=%u FN=%u"
                " | revoked_invalid=%u/%u laundered=%u\n",
                correct, n, 100.0 * correct / n, agg1[AGG_TP], agg1[AGG_FP], agg1[AGG_TN], agg1[AGG_FN],
                ref[AGG_TP], ref[AGG_FP], ref[AGG_TN], ref[AGG_FN], agg2[AGG_INVALID], n, laundered);
    }

    for (vx_buffer_h b : {b_mown, b_agg2, b_agg1, b_pred, b_wts, b_lbl, b_img})
        vx_buffer_release(b);
    vx_kernel_release(kern);
    vx_module_release(mod);
    vx_queue_release(qm);
    vx_queue_release(qh);
    vx_device_dump_perf(dev, stdout);
    vx_device_release(dev);

    if (errors) {
        std::printf("FAILED! %d check(s)\n", errors);
        return 1;
    }
    std::printf("PASSED!\n");
    return 0;
}
