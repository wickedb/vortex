// sharepat: sharing patterns from the checker's setup operations.
// See common.h for the patterns.

#include <vortex2.h>
#include <VX_types.h>
#include "common.h"

// -g k: every buffer spans k granules, and every claim, grant and leave covers
// the whole range. The setup writes are per operation, not per granule or
// byte; the checker installs one header per granule.
static unsigned gran = 1;
#define REGION (gran * BUF_BYTES)
#undef IMG_ADDR
#undef LBL_ADDR
#undef WTS_ADDR
#undef PRED_ADDR
#undef AGG_ADDR
#undef OUT1_ADDR
#undef OWN0_ADDR
#undef OWN1_ADDR
#undef OWN2_ADDR
#undef PRED2_ADDR
#define IMG_ADDR   (0x90000000u + 0u * REGION)
#define LBL_ADDR   (0x90000000u + 1u * REGION)
#define WTS_ADDR   (0x90000000u + 2u * REGION)
#define PRED_ADDR  (0x90000000u + 3u * REGION)
#define AGG_ADDR   (0x90000000u + 4u * REGION)
#define OUT1_ADDR  (0x90000000u + 5u * REGION)
#define OWN0_ADDR  (0x90000000u + 6u * REGION)
#define OWN1_ADDR  (0x90000000u + 7u * REGION)
#define OWN2_ADDR  (0x90000000u + 8u * REGION)
#define PRED2_ADDR (0x90000000u + 9u * REGION)

#include <cstdint>
#include <cstdio>
#include <cstdlib>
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
uint32_t    pattern    = 2;
uint32_t    num_images = 32;
uint32_t    hidden     = 128;
uint32_t    share_bytes = 65536;   // -s: payload for -c share-*
std::string data_dir   = MEDVAL_DATA_DIR;
// -c ours|copy|ttp: cost mode for pattern 2, honest workflow only (no attacks).
//   ours: M runs on H's confined query in place.
//   ttp:  spatial-isolation baseline (Elasticlave §3.1): a third tenant T both
//         trust; every hop goes sender -> unclaimed staging -> receiver, no grants.
std::string cost_mode;

void parse_args(int argc, char** argv) {
    int c;
    while ((c = getopt(argc, argv, "p:n:d:g:c:s:h")) != -1) {
        switch (c) {
            case 'p': pattern    = std::atoi(optarg); break;
            case 'n': num_images = std::atoi(optarg); break;
            case 'd': data_dir   = optarg;            break;
            case 'g': gran       = std::atoi(optarg); break;
            case 'c': cost_mode  = optarg;            break;
            case 's': share_bytes = std::atoi(optarg); break;
            default:
                std::printf("Usage: [-p 2|3|4] [-n images (<= %u)] [-g granules per buffer (1..16)] [-d data dir] [-h]\n", MAX_IMAGES);
                std::exit(c == 'h' ? 0 : -1);
        }
    }
    if (num_images == 0 || num_images > MAX_IMAGES || pattern < 2 || pattern > 4 || gran < 1 || gran > 16) {
        std::printf("sharepat: -p must be 2..4, -g 1..16 and -n 1..%u\n", MAX_IMAGES);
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

// The policy cost: every setup DCR write, per pattern.
uint32_t dcr_writes = 0;

void dcr(vx_queue_h q, uint32_t addr, uint32_t value) {
    CHECK(vx_enqueue_dcr_write(q, addr, value, 0, nullptr, nullptr));
    ++dcr_writes;
}

void finish(vx_queue_h q) { CHECK(vx_queue_finish(q, VX_TIMEOUT_INFINITE)); }

// A refused claim stops its queue until acknowledged: true if q was told.
bool told_refused(vx_queue_h q) {
    vx_result_t r = vx_queue_finish(q, VX_TIMEOUT_INFINITE);
    if (r != VX_ERR_SETUP_REFUSED) {
        CHECK(r);
        return false;
    }
    CHECK(vx_queue_clear_error(q));
    return true;
}

// Every staged register on every claim: staged values persist across commits.
void claim(vx_queue_h q, uint32_t base, uint32_t owner, uint32_t joint,
           uint32_t grant, uint32_t grantee, uint32_t confined) {
    dcr(q, DCR_CHECKER_BUF_BASE,     base);
    dcr(q, DCR_CHECKER_BUF_SIZE,     base >= 0xF0000000u ? BUF_BYTES : REGION);   // the stack granule stays one
    dcr(q, DCR_CHECKER_BUF_OWNER,    owner);
    dcr(q, DCR_CHECKER_BUF_PERMS,    CHECKER_PERM_R | CHECKER_PERM_W);
    dcr(q, DCR_CHECKER_BUF_SHARED,   grant);
    dcr(q, DCR_CHECKER_BUF_GRANTEE,  grant ? grantee : 0);
    dcr(q, DCR_CHECKER_BUF_EPOCH,    0);
    dcr(q, DCR_CHECKER_BUF_JOINT,    joint);
    dcr(q, DCR_CHECKER_BUF_CONFINED, confined);
    dcr(q, DCR_CHECKER_BUF_COMMIT,   1);
}

void leave(vx_queue_h q, uint32_t base, uint32_t tenant) {
    dcr(q, DCR_CHECKER_BUF_BASE,  base);
    dcr(q, DCR_CHECKER_BUF_SIZE,  REGION);
    dcr(q, DCR_CHECKER_BUF_LEAVE, tenant);
}

vx_device_h dev = nullptr;

void launch(vx_queue_h q, vx_kernel_h kern, const kernel_arg_t& a, uint32_t threads) {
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

std::vector<vx_buffer_h> bufs;
vx_buffer_h buf(uint32_t addr) {
    vx_buffer_h b;
    CHECK(vx_buffer_reserve(dev, addr, REGION, VX_MEM_READ_WRITE, &b));
    bufs.push_back(b);
    return b;
}

std::vector<uint32_t> download(vx_queue_h q, vx_buffer_h b, uint32_t words) {
    std::vector<uint32_t> r(words, 0);
    CHECK(vx_enqueue_read(q, r.data(), b, 0, words * sizeof(uint32_t), 0, nullptr, nullptr));
    finish(q);
    return r;
}

bool all_poison(const std::vector<uint32_t>& r) {
    for (uint32_t w : r) if (w != POISON_WORD) return false;
    return true;
}

// How many words of `r` equal the corresponding nonzero word of `secret`.
uint32_t leaked(const std::vector<uint32_t>& r, const uint8_t* secret, uint32_t words) {
    uint32_t n = 0;
    for (uint32_t k = 0; k < words && k < r.size(); ++k) {
        uint32_t s;
        std::memcpy(&s, secret + 4 * k, 4);
        n += (s != 0 && r[k] == s);
    }
    return n;
}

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

int errors = 0;
void expect(bool ok, const char* what) {
    std::printf("  %-66s %s\n", what, ok ? "ok" : "FAILED");
    errors += !ok;
}

vx_queue_h make_queue(uint32_t tenant) {
    vx_queue_info_t qi = { sizeof(qi), nullptr, VX_QUEUE_PRIORITY_NORMAL, 0 };
    if (tenant) qi.flags |= VX_QUEUE_FLAG_HW_QUEUE(tenant);
    vx_queue_h q = nullptr;
    CHECK(vx_queue_create(dev, &qi, &q));
    return q;
}

struct Slot { vx_module_h mod = nullptr; vx_kernel_h kern = nullptr; };
Slot load(vx_queue_h q, uint32_t tenant) {
    static const char* img[] = {"kernel.vxbin", "kernel_t1.vxbin", "kernel_t2.vxbin"};
    Slot s;
    CHECK(vx_module_load_file_on_queue(q, img[tenant], &s.mod));
    CHECK(vx_module_get_kernel(s.mod, "main", &s.kern));
    return s;
}

// A kernel that has read confined data spills only where the data owner
// co-owns (medval). The stack granule is claimed by `owner` jointly with `co`.
const uint32_t STACK_GRANULE = (0xFFFF0000u - 1) & ~(BUF_BYTES - 1);

kernel_arg_t base_args(uint32_t n) {
    kernel_arg_t a{};
    a.num_images = n;
    a.hidden     = hidden;
    return a;
}

kernel_arg_t copy_args(uint32_t src, uint32_t dst, uint32_t words, uint32_t threads) {
    kernel_arg_t a{};
    a.role = ROLE_COPY; a.src_addr = src; a.dst_addr = dst; a.count = words; a.nthreads = threads;
    return a;
}

uint32_t phase_writes = 0;
void policy(const char* what) {
    std::printf("POLICY %-40s dcr_writes=%u\n", what, dcr_writes - phase_writes);
    phase_writes = dcr_writes;
}

// ---- cost mode (-c) ----
uint64_t kernel_cycles() {     // cumulative kernel cycles, max over cores (as PERF)
    uint64_t ncores = 0, mx = 0;
    CHECK(vx_device_query(dev, VX_CAPS_NUM_CORES, &ncores));
    for (uint32_t c = 0; c < ncores; ++c) {
        uint64_t v = 0;
        CHECK(vx_device_mpm_query(dev, 0, VX_CSR_MCYCLE, c, &v));
        if (v > mx) mx = v;
    }
    return mx;
}
uint32_t all_threads() {
    uint64_t c = 0, w = 0, t = 0;
    CHECK(vx_device_query(dev, VX_CAPS_NUM_CORES, &c));
    CHECK(vx_device_query(dev, VX_CAPS_NUM_WARPS, &w));
    CHECK(vx_device_query(dev, VX_CAPS_NUM_THREADS, &t));
    return uint32_t(c * w * t);
}
int32_t  last_tenant = -1;
uint32_t tenant_changes = 0, launches = 0;
uint64_t bytes_copied = 0, phase_cyc = 0, cost_acc = 0;
// The scrub at a tenant change clears MCYCLE, so cycles are summed per launch.
uint64_t cost_cycles() { return cost_acc; }
void cost_launch(vx_queue_h q, uint32_t tenant, vx_kernel_h k, const kernel_arg_t& a, uint32_t threads) {
    const bool changed = last_tenant >= 0 && uint32_t(last_tenant) != tenant;
    if (changed) ++tenant_changes;
    last_tenant = int32_t(tenant);
    ++launches;
    const uint64_t before = kernel_cycles();
    launch(q, k, a, threads);
    const uint64_t after = kernel_cycles();
    cost_acc += (changed || after < before) ? after : after - before;
}
// A copy kernel on `tenant`'s queue; counts the bytes it moves.
void cost_copy(vx_queue_h q, uint32_t tenant, vx_kernel_h k, uint32_t src, uint32_t dst, uint32_t bytes) {
    const uint32_t nt = all_threads();
    cost_launch(q, tenant, k, copy_args(src, dst, (bytes + 3) / 4, nt), nt);
    bytes_copied += (bytes + 3) / 4 * 4;
}
void cost_phase(const char* what) {
    uint64_t now = cost_cycles();
    std::printf("COSTPHASE %-44s cycles=%llu\n", what, (unsigned long long)(now - phase_cyc));
    phase_cyc = now;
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
    std::printf("sharepat: pattern=%u n=%u hidden=%u granules_per_buffer=%u\n", pattern, n, hidden, gran);

    // Host reference: predictions and the aggregate an honest run produces.
    const float* w = reinterpret_cast<const float*>(wts.data());
    std::vector<uint32_t> ref_pred(n);
    uint32_t ref[AGG_WORDS] = {};
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t p = host_predict(w, hidden, &images[size_t(i) * IMG_PIXELS]), l = labels[i];
        uint32_t pixsum = 0;
        for (uint32_t k = 0; k < IMG_PIXELS; ++k) pixsum += images[size_t(i) * IMG_PIXELS + k];
        ref_pred[i] = p;
        ref[p ? (l ? AGG_TP : AGG_FP) : (l ? AGG_FN : AGG_TN)]++;
        ref[AGG_PIXSUM] += pixsum;
    }
    ref[AGG_COUNT] = n;
    const uint32_t img_words = (n * IMG_PIXELS + 3) / 4;
    const uint32_t lbl_words = (n + 3) / 4;
    const std::vector<uint32_t> zero(BUF_BYTES / sizeof(uint32_t), 0);
    auto agg_matches = [&](const std::vector<uint32_t>& g, bool pixsum) {
        bool ok = true;
        for (uint32_t k : {AGG_TP, AGG_FP, AGG_TN, AGG_FN, AGG_INVALID, AGG_COUNT}) ok &= (g[k] == ref[k]);
        if (pixsum) ok &= (g[AGG_PIXSUM] == ref[AGG_PIXSUM]);
        return ok;
    };

    CHECK(vx_device_open(0, &dev));

    if (cost_mode.rfind("share-", 0) == 0) {
        // ---- Sharing-only microbenchmark (Elasticlave Fig. 6, Honeycomb Fig. 9):
        // producer P's buffer of share_bytes is consumed by C's kernel (a sum).
        //   share-ours: in place, a confined read grant (no copy)
        //   share-copy: P -> unclaimed staging -> C's private copy (2 copies, no confinement)
        //   share-ttp:  P -> staging -> T -> staging -> C (4 copies; Elasticlave's coordinator)
        // The consume kernel is identical in every arm; the rest is the sharing cost.
        const std::string arm = cost_mode.substr(6);
        if ((arm != "ours" && arm != "copy" && arm != "ttp") || share_bytes == 0 || share_bytes > BUF_BYTES || share_bytes % 4) {
            std::printf("sharepat: -c share-ours|share-copy|share-ttp, -s bytes (multiple of 4, <= 1 MB)\n"); return -1;
        }
        auto R = [&](uint32_t k) { return 0x90000000u + k * REGION; };
        const uint32_t P = 0, C = 1, T = 2, words = share_bytes / 4, nt = all_threads();
        std::vector<uint32_t> payload(words);
        uint32_t seed = 12345u;
        for (auto& x : payload) { seed = seed * 1664525u + 1013904223u; x = seed; }
        std::vector<uint32_t> expect_sum(nt, 0);
        for (uint32_t k = 0; k < words; ++k) expect_sum[k % nt] += payload[k];
        vx_queue_h qp = make_queue(P), qc = make_queue(C);
        Slot sp = load(qp, P), sc = load(qc, C);
        vx_buffer_h b_src = buf(R(0)), b_out = buf(R(1));
        uint32_t consume_src = R(0);
        phase_writes = dcr_writes;
        if (arm == "ours") {
            claim(qp, R(0), P, 0, CHECKER_PERM_R, C, 1);          // confined read grant to C
            claim(qc, R(1), C, 1u << P, 0, 0, 0);                  // C's output, {C, P}
            claim(qc, STACK_GRANULE, C, 1u << P, 0, 0, 0);
        } else {
            claim(qp, R(0), P, 0, 0, 0, 0);
            claim(qc, R(1), C, 0, 0, 0, 0);
            claim(qc, R(2), C, 0, 0, 0, 0);                        // C's private copy
            if (arm == "ttp") { vx_queue_h qt0 = make_queue(T); claim(qt0, R(4), T, 0, 0, 0, 0); finish(qt0); vx_queue_release(qt0); }
            buf(R(2)); buf(R(3)); buf(R(4)); buf(R(5));
        }
        finish(qp); finish(qc);
        const uint32_t setup_writes = dcr_writes - phase_writes;
        CHECK(vx_enqueue_write(qp, b_src, 0, payload.data(), share_bytes, 0, nullptr, nullptr));
        finish(qp);
        phase_cyc = cost_cycles();
        const uint64_t c0 = phase_cyc;
        if (arm == "copy") {
            cost_copy(qp, P, sp.kern, R(0), R(3), share_bytes);   // P -> staging
            cost_copy(qc, C, sc.kern, R(3), R(2), share_bytes);   // staging -> C
            consume_src = R(2);
            cost_phase("copies");
        } else if (arm == "ttp") {
            vx_queue_h qt = make_queue(T);
            Slot st = load(qt, T);
            cost_copy(qp, P, sp.kern, R(0), R(3), share_bytes);   // P -> staging
            cost_copy(qt, T, st.kern, R(3), R(4), share_bytes);   // staging -> T
            cost_copy(qt, T, st.kern, R(4), R(5), share_bytes);   // T -> staging
            cost_copy(qc, C, sc.kern, R(5), R(2), share_bytes);   // staging -> C
            consume_src = R(2);
            cost_phase("copies");
            vx_kernel_release(st.kern); vx_module_release(st.mod); vx_queue_release(qt);
        }
        const uint64_t share_cyc = cost_cycles() - c0;
        const uint32_t pre_changes = tenant_changes;
        kernel_arg_t a{};
        a.role = ROLE_SUM; a.src_addr = consume_src; a.dst_addr = R(1); a.count = words; a.nthreads = nt;
        cost_launch(qc, C, sc.kern, a, nt);
        cost_phase("C consumes");
        const uint64_t consume_cyc = cost_cycles() - c0 - share_cyc;
        uint32_t rel_writes = 0;
        vx_queue_h qd = qc;
        if (arm == "ours") { uint32_t w0 = dcr_writes; leave(qc, R(1), C); finish(qc); rel_writes = dcr_writes - w0; qd = qp; }
        std::vector<uint32_t> got = download(qd, b_out, nt);
        expect(got == expect_sum, "C's sums over the shared buffer match the host");
        std::printf("SHARE arm=%s bytes=%u share_cycles=%llu consume_cycles=%llu tenant_changes=%u bytes_copied=%llu setup_dcr_writes=%u release_dcr_writes=%u\n",
                    arm.c_str(), share_bytes, (unsigned long long)share_cyc, (unsigned long long)consume_cyc,
                    pre_changes, (unsigned long long)bytes_copied, setup_writes, rel_writes);
        for (Slot x : {sp, sc}) { vx_kernel_release(x.kern); vx_module_release(x.mod); }
        vx_queue_release(qc); vx_queue_release(qp);
        cost_mode.clear();
        pattern = 0;
    }

    if (!cost_mode.empty()) {
        // ---- Cost of pattern 2 (private inference), ours vs the TTP baseline. ----
        if (pattern != 2 || (cost_mode != "ours" && cost_mode != "copy" && cost_mode != "ttp")) {
            std::printf("sharepat: -c ours|copy|ttp needs -p2\n"); return -1;
        }
        auto R = [&](uint32_t k) { return 0x90000000u + k * REGION; };
        const uint32_t img_bytes = n * IMG_PIXELS, lbl_bytes = n, wts_bytes = uint32_t(wts.size()), pred_bytes = 4 * n;
        const uint32_t H = 0, M = 1, T = 2;
        vx_queue_h qh = make_queue(H), qm = make_queue(M);
        vx_buffer_h b_img = buf(R(0)), b_lbl = buf(R(1)), b_wts = buf(R(2));
        uint32_t final_pred = 0;
        vx_buffer_h b_final = nullptr;
        phase_cyc = cost_cycles();
        uint64_t c0 = phase_cyc;
        phase_writes = dcr_writes;
        if (cost_mode == "ours") {
            Slot sm = load(qm, M);
            vx_buffer_h b_pred = buf(R(3));
            claim(qh, R(0), H, 0, CHECKER_PERM_R, M, 1);
            claim(qh, R(1), H, 0, CHECKER_PERM_R, M, 1);
            claim(qm, R(2), M, 0, 0, 0, 0);
            claim(qm, R(3), M, 1u << H, 0, 0, 0);
            claim(qm, STACK_GRANULE, M, 1u << H, 0, 0, 0);
            finish(qh); finish(qm);
            CHECK(vx_enqueue_write(qh, b_img, 0, images.data(), img_bytes, 0, nullptr, nullptr));
            CHECK(vx_enqueue_write(qh, b_lbl, 0, labels.data(), lbl_bytes, 0, nullptr, nullptr));
            CHECK(vx_enqueue_write(qm, b_wts, 0, wts.data(), wts_bytes, 0, nullptr, nullptr));
            finish(qh); finish(qm);
            kernel_arg_t a = base_args(n);
            a.role = ROLE_INFER; a.img_addr = R(0); a.lbl_addr = R(1); a.wts_addr = R(2); a.pred_addr = R(3);
            cost_launch(qm, M, sm.kern, a, n);
            cost_phase("M infers on H's query in place");
            leave(qm, R(3), M);
            finish(qm);
            final_pred = R(3); b_final = b_pred;
            vx_kernel_release(sm.kern); vx_module_release(sm.mod);
        } else if (cost_mode == "copy") {
            // No grant: the query crosses unclaimed staging into M's private
            // memory, and the answer comes back the same way. M keeps a copy.
            Slot sh = load(qh, H), sm = load(qm, M);
            const uint32_t M_IMG = R(3), M_LBL = R(4), M_PRED = R(5),
                           S_IMG = R(7), S_LBL = R(8), S_PRED = R(10), H_PRED = R(11);
            for (uint32_t a : {M_IMG, M_LBL, M_PRED, S_IMG, S_LBL, S_PRED}) buf(a);
            vx_buffer_h b_hpred = buf(H_PRED);
            claim(qh, R(0), H, 0, 0, 0, 0);
            claim(qh, R(1), H, 0, 0, 0, 0);
            claim(qh, H_PRED, H, 0, 0, 0, 0);
            claim(qm, R(2), M, 0, 0, 0, 0);
            for (uint32_t a : {M_IMG, M_LBL, M_PRED}) claim(qm, a, M, 0, 0, 0, 0);
            finish(qh); finish(qm);
            CHECK(vx_enqueue_write(qh, b_img, 0, images.data(), img_bytes, 0, nullptr, nullptr));
            CHECK(vx_enqueue_write(qh, b_lbl, 0, labels.data(), lbl_bytes, 0, nullptr, nullptr));
            CHECK(vx_enqueue_write(qm, b_wts, 0, wts.data(), wts_bytes, 0, nullptr, nullptr));
            finish(qh); finish(qm);
            cost_copy(qh, H, sh.kern, R(0), S_IMG, img_bytes);
            cost_copy(qh, H, sh.kern, R(1), S_LBL, lbl_bytes);
            cost_phase("H copies query out to staging");
            cost_copy(qm, M, sm.kern, S_IMG, M_IMG, img_bytes);
            cost_copy(qm, M, sm.kern, S_LBL, M_LBL, lbl_bytes);
            cost_phase("M copies query in");
            kernel_arg_t a = base_args(n);
            a.role = ROLE_INFER; a.img_addr = M_IMG; a.lbl_addr = M_LBL; a.wts_addr = R(2); a.pred_addr = M_PRED;
            cost_launch(qm, M, sm.kern, a, n);
            cost_phase("M infers on its copy");
            cost_copy(qm, M, sm.kern, M_PRED, S_PRED, pred_bytes);
            cost_copy(qh, H, sh.kern, S_PRED, H_PRED, pred_bytes);
            cost_phase("M copies answer out, H copies it in");
            final_pred = H_PRED; b_final = b_hpred;
            for (Slot x : {sh, sm}) { vx_kernel_release(x.kern); vx_module_release(x.mod); }
        } else {
            // Spatial isolation: every buffer has one owner and no grant;
            // staging buffers are unclaimed (untrusted) memory.
            vx_queue_h qt = make_queue(T);
            Slot sh = load(qh, H), sm = load(qm, M), st = load(qt, T);
            const uint32_t T_IMG = R(3), T_LBL = R(4), T_WTS = R(5), T_PRED = R(6),
                           S_IMG = R(7), S_LBL = R(8), S_WTS = R(9), S_PRED = R(10), H_PRED = R(11);
            for (uint32_t a : {T_IMG, T_LBL, T_WTS, T_PRED, S_IMG, S_LBL, S_WTS, S_PRED}) buf(a);
            vx_buffer_h b_hpred = buf(H_PRED);
            claim(qh, R(0), H, 0, 0, 0, 0);
            claim(qh, R(1), H, 0, 0, 0, 0);
            claim(qh, H_PRED, H, 0, 0, 0, 0);
            claim(qm, R(2), M, 0, 0, 0, 0);
            for (uint32_t a : {T_IMG, T_LBL, T_WTS, T_PRED}) claim(qt, a, T, 0, 0, 0, 0);
            finish(qh); finish(qm); finish(qt);
            CHECK(vx_enqueue_write(qh, b_img, 0, images.data(), img_bytes, 0, nullptr, nullptr));
            CHECK(vx_enqueue_write(qh, b_lbl, 0, labels.data(), lbl_bytes, 0, nullptr, nullptr));
            CHECK(vx_enqueue_write(qm, b_wts, 0, wts.data(), wts_bytes, 0, nullptr, nullptr));
            finish(qh); finish(qm);
            cost_copy(qh, H, sh.kern, R(0), S_IMG, img_bytes);
            cost_copy(qh, H, sh.kern, R(1), S_LBL, lbl_bytes);
            cost_phase("H copies query out to staging");
            cost_copy(qm, M, sm.kern, R(2), S_WTS, wts_bytes);
            cost_phase("M copies model out to staging");
            cost_copy(qt, T, st.kern, S_IMG, T_IMG, img_bytes);
            cost_copy(qt, T, st.kern, S_LBL, T_LBL, lbl_bytes);
            cost_copy(qt, T, st.kern, S_WTS, T_WTS, wts_bytes);
            cost_phase("T copies query and model in");
            kernel_arg_t a = base_args(n);
            a.role = ROLE_INFER; a.img_addr = T_IMG; a.lbl_addr = T_LBL; a.wts_addr = T_WTS; a.pred_addr = T_PRED;
            cost_launch(qt, T, st.kern, a, n);
            cost_phase("T infers");
            cost_copy(qt, T, st.kern, T_PRED, S_PRED, pred_bytes);
            cost_copy(qh, H, sh.kern, S_PRED, H_PRED, pred_bytes);
            cost_phase("T copies answer out, H copies it in");
            final_pred = H_PRED; b_final = b_hpred;
            for (Slot x : {sh, sm, st}) { vx_kernel_release(x.kern); vx_module_release(x.mod); }
            vx_queue_release(qt);
        }
        const uint64_t kc = cost_cycles() - c0;
        std::vector<uint32_t> pr = download(qh, b_final, n);
        uint32_t right = 0;
        for (uint32_t i = 0; i < n; ++i)
            right += (RES_PRED(pr[i]) == ref_pred[i] && RES_LABEL(pr[i]) == labels[i]);
        (void)final_pred;
        expect(right == n, "H's answer matches the host");
        std::printf("COST mode=%s n=%u kernel_cycles=%llu launches=%u tenant_changes=%u bytes_copied=%llu dcr_writes=%u\n",
                    cost_mode.c_str(), n, (unsigned long long)kc, launches, tenant_changes,
                    (unsigned long long)bytes_copied, dcr_writes - phase_writes);
        vx_queue_release(qm); vx_queue_release(qh);
        pattern = 0;    // skip the pattern runs below
    }

    if (pattern == 2) {
        // ---- Private inference: H's query, M's model, H gets the answer. ----
        const uint32_t H = 0, M = 1;
        vx_queue_h qh = make_queue(H), qm = make_queue(M);
        Slot sm = load(qm, M);
        vx_buffer_h b_img = buf(IMG_ADDR), b_lbl = buf(LBL_ADDR), b_wts = buf(WTS_ADDR),
                    b_pred = buf(PRED_ADDR), b_pred2 = buf(PRED2_ADDR), b_mown = buf(OWN1_ADDR);
        phase_writes = dcr_writes;
        claim(qh, IMG_ADDR, H, 0, CHECKER_PERM_R, M, 1);              // the query, confined to M
        claim(qh, LBL_ADDR, H, 0, CHECKER_PERM_R, M, 1);              // (labels ride along in the result word)
        claim(qm, WTS_ADDR,  M, 0, 0, 0, 0);                          // M's model, M only
        claim(qm, PRED_ADDR,  M, 1u << H, 0, 0, 0);                   // the answer, {M, H}
        claim(qm, PRED2_ADDR, M, 1u << H, 0, 0, 0);
        claim(qm, OWN1_ADDR,  M, 0, 0, 0, 0);                         // M's private buffer
        claim(qm, STACK_GRANULE, M, 1u << H, 0, 0, 0);
        finish(qh); finish(qm);
        policy("setup (claims, grant)");

        CHECK(vx_enqueue_write(qh, b_img, 0, images.data(), size_t(n) * IMG_PIXELS, 0, nullptr, nullptr));
        CHECK(vx_enqueue_write(qh, b_lbl, 0, labels.data(), n, 0, nullptr, nullptr));
        CHECK(vx_enqueue_write(qm, b_wts, 0, wts.data(), wts.size(), 0, nullptr, nullptr));
        for (vx_buffer_h b : {b_pred, b_pred2, b_mown})
            CHECK(vx_enqueue_write(qm, b, 0, zero.data(), img_words * 4 + 64, 0, nullptr, nullptr));
        finish(qh); finish(qm);

        kernel_arg_t a = base_args(n);
        a.role = ROLE_INFER; a.img_addr = IMG_ADDR; a.lbl_addr = LBL_ADDR;
        a.wts_addr = WTS_ADDR; a.pred_addr = PRED_ADDR;
        launch(qm, sm.kern, a, n);
        // Attack: M's next kernel copies the query into M's own buffer.
        launch(qm, sm.kern, copy_args(IMG_ADDR, OWN1_ADDR, img_words, 64), 64);

        expect(all_poison(download(qh, b_pred, n)),
               "H downloads the answer before M releases it: refused (S6)");
        expect(all_poison(download(qm, b_pred, n)),
               "M downloads the answer: refused");
        expect(all_poison(download(qh, b_wts, 64)),
               "H downloads M's weights: refused");
        expect(leaked(download(qm, b_mown, img_words), images.data(), img_words) == 0,
               "M's kernel copies the query into M's own buffer: dropped");

        leave(qm, PRED_ADDR, M);            // M consents: the answer goes to H
        finish(qm);
        policy("release (M leaves the answer)");
        std::vector<uint32_t> pr = download(qh, b_pred, n);
        uint32_t right = 0;
        for (uint32_t i = 0; i < n; ++i)
            right += (RES_PRED(pr[i]) == ref_pred[i] && RES_LABEL(pr[i]) == labels[i]);
        expect(right == n, "H downloads the released answer: matches the host");
        CHECK(vx_enqueue_write(qm, b_mown, 0, zero.data(), n * 4, 0, nullptr, nullptr));
        finish(qm);
        launch(qm, sm.kern, copy_args(PRED_ADDR, OWN1_ADDR, n, 32), 32);
        std::vector<uint32_t> after = download(qm, b_mown, n);
        uint32_t kept = 0;
        for (uint32_t i = 0; i < n; ++i) kept += (after[i] == pr[i]);
        expect(kept == 0, "after releasing, M's kernel reads the answer back: poison");

        dcr(qh, DCR_CHECKER_EPOCH, 1);      // H revokes M's access to the query
        finish(qh);
        policy("revoke (one epoch write)");
        a.pred_addr = PRED2_ADDR;
        launch(qm, sm.kern, a, n);
        leave(qm, PRED2_ADDR, M);
        finish(qm);
        std::vector<uint32_t> p2 = download(qh, b_pred2, n);
        uint32_t inval = 0;
        for (uint32_t i = 0; i < n; ++i) inval += (RES_LABEL(p2[i]) == POISON_BYTE);
        expect(inval == n, "after the revoke, M's model sees only poison");
        std::printf("RESULT pattern=2 correct=%u/%u revoked_invalid=%u/%u dcr_writes=%u\n",
                    right, n, inval, n, dcr_writes);
        vx_kernel_release(sm.kern); vx_module_release(sm.mod);
        vx_queue_release(qm); vx_queue_release(qh);
    }

    if (pattern == 3) {
        // ---- Two-way: M computes on H's images; H scores M's predictions. ----
        const uint32_t H = 0, M = 1;
        vx_queue_h qh = make_queue(H), qm = make_queue(M);
        Slot sh = load(qh, H), sm = load(qm, M);
        vx_buffer_h b_img = buf(IMG_ADDR), b_lbl = buf(LBL_ADDR), b_wts = buf(WTS_ADDR),
                    b_pred = buf(PRED_ADDR), b_agg = buf(AGG_ADDR),
                    b_hown = buf(OWN0_ADDR), b_mown = buf(OWN1_ADDR);
        phase_writes = dcr_writes;
        claim(qh, IMG_ADDR, H, 0, CHECKER_PERM_R, M, 1);   // H's images, confined to M
        claim(qh, LBL_ADDR, H, 0, 0, 0, 0);                // H's labels: H only, never granted
        claim(qh, AGG_ADDR, H, 1u << M, 0, 0, 0);          // the aggregate, {H, M}
        claim(qh, OWN0_ADDR, H, 0, 0, 0, 0);
        claim(qm, WTS_ADDR,  M, 0, 0, 0, 0);               // M's model: M only
        claim(qm, PRED_ADDR, M, 1u << H, 0, 0, 0);         // M's predictions, {M, H}
        claim(qm, OWN1_ADDR, M, 0, 0, 0, 0);
        claim(qm, STACK_GRANULE, M, 1u << H, 0, 0, 0);     // either side may spill here
        finish(qh); finish(qm);
        policy("setup (claims, grant)");

        CHECK(vx_enqueue_write(qh, b_img, 0, images.data(), size_t(n) * IMG_PIXELS, 0, nullptr, nullptr));
        CHECK(vx_enqueue_write(qh, b_lbl, 0, labels.data(), n, 0, nullptr, nullptr));
        CHECK(vx_enqueue_write(qh, b_agg, 0, zero.data(), 64, 0, nullptr, nullptr));
        CHECK(vx_enqueue_write(qh, b_hown, 0, zero.data(), img_words * 4 + 64, 0, nullptr, nullptr));
        CHECK(vx_enqueue_write(qm, b_wts, 0, wts.data(), wts.size(), 0, nullptr, nullptr));
        for (vx_buffer_h b : {b_pred, b_mown})
            CHECK(vx_enqueue_write(qm, b, 0, zero.data(), img_words * 4 + 64, 0, nullptr, nullptr));
        finish(qh); finish(qm);

        // M: inference on H's confined images (no labels: H keeps them).
        kernel_arg_t a = base_args(n);
        a.role = ROLE_INFER; a.img_addr = IMG_ADDR; a.lbl_addr = 0;
        a.wts_addr = WTS_ADDR; a.pred_addr = PRED_ADDR;
        launch(qm, sm.kern, a, n);
        launch(qm, sm.kern, copy_args(IMG_ADDR, OWN1_ADDR, img_words, 64), 64);   // attack
        // H: score M's joint predictions against H's own labels (taint {M}).
        kernel_arg_t s = base_args(n);
        s.role = ROLE_SCORE; s.pred_addr = PRED_ADDR; s.lbl_addr = LBL_ADDR; s.agg_addr = AGG_ADDR;
        launch(qh, sh.kern, s, 1);
        launch(qh, sh.kern, copy_args(PRED_ADDR, OWN0_ADDR, n, 1), 1);            // attack
        std::vector<uint32_t> hown = download(qh, b_hown, n);

        expect(leaked(download(qm, b_mown, img_words), images.data(), img_words) == 0,
               "M's kernel copies H's images into M's own buffer: dropped");
        uint32_t nz = 0;
        for (uint32_t i = 0; i < n; ++i) nz += (hown[i] != 0);
        expect(nz == 0, "H's kernel copies M's predictions into H's own buffer: dropped");
        expect(all_poison(download(qh, b_pred, n)), "H downloads M's predictions: refused");
        expect(all_poison(download(qm, b_pred, n)), "M downloads its own predictions (joint): refused");
        expect(all_poison(download(qm, b_lbl, lbl_words)), "M downloads H's labels: refused");
        expect(all_poison(download(qh, b_agg, AGG_WORDS)), "H downloads the aggregate before M releases it: refused");

        // Inherited taint: H's next kernel, with no clean boundary, writes H-only.
        launch(qh, sh.kern, copy_args(LBL_ADDR, OWN0_ADDR, lbl_words, 1), 1);
        expect(leaked(download(qh, b_hown, lbl_words), labels.data(), lbl_words) == 0,
               "H's next kernel (taint inherited) writes H-only memory: dropped");
        CHECK(vx_enqueue_clean_boundary(qh, 0, nullptr, nullptr));
        finish(qh);
        launch(qh, sh.kern, copy_args(LBL_ADDR, OWN0_ADDR, lbl_words, 1), 1);
        std::vector<uint32_t> hown2 = download(qh, b_hown, lbl_words);
        bool same = std::memcmp(hown2.data(), labels.data(), n) == 0;
        expect(same, "after a clean boundary, H's kernel writes H-only memory: allowed");

        leave(qm, AGG_ADDR, M);             // M releases the aggregate to H
        finish(qm);
        policy("release (M leaves the aggregate)");
        std::vector<uint32_t> g = download(qh, b_agg, AGG_WORDS);
        expect(agg_matches(g, false), "H downloads the released aggregate: matches the host");
        expect(all_poison(download(qm, b_agg, AGG_WORDS)), "M downloads the aggregate after leaving: refused");
        std::printf("RESULT pattern=3 TP=%u FP=%u TN=%u FN=%u invalid=%u | host TP=%u FP=%u TN=%u FN=%u dcr_writes=%u\n",
                    g[AGG_TP], g[AGG_FP], g[AGG_TN], g[AGG_FN], g[AGG_INVALID],
                    ref[AGG_TP], ref[AGG_FP], ref[AGG_TN], ref[AGG_FN], dcr_writes);
        for (Slot x : {sh, sm}) { vx_kernel_release(x.kern); vx_module_release(x.mod); }
        vx_queue_release(qm); vx_queue_release(qh);
    }

    if (pattern == 4) {
        // ---- Pipeline: A's images -> B preprocesses -> C's model -> A. ----
        const uint32_t A = 0, B = 1, C = 2;
        vx_queue_h qa = make_queue(A), qb = make_queue(B), qc = make_queue(C);
        Slot sb = load(qb, B), sc = load(qc, C);
        vx_buffer_h b_img = buf(IMG_ADDR), b_lbl = buf(LBL_ADDR), b_wts = buf(WTS_ADDR),
                    b_pred = buf(PRED_ADDR), b_agg = buf(AGG_ADDR), b_out1 = buf(OUT1_ADDR),
                    b_bown = buf(OWN1_ADDR), b_cown = buf(OWN2_ADDR);
        phase_writes = dcr_writes;
        claim(qa, IMG_ADDR, A, 0, CHECKER_PERM_R, B, 1);   // A's images, confined to B
        claim(qa, LBL_ADDR, A, 0, CHECKER_PERM_R, C, 1);   // A's labels, confined to C
        claim(qb, OUT1_ADDR, B, 1u << A, 0, 0, 0);         // the intermediate, {B, A}
        claim(qb, OWN1_ADDR, B, 0, 0, 0, 0);
        claim(qc, WTS_ADDR,  C, 0, 0, 0, 0);               // C's model
        claim(qc, PRED_ADDR, C, 1u << A, 0, 0, 0);         // {C, A}
        claim(qc, AGG_ADDR,  C, 1u << A, 0, 0, 0);         // {C, A}
        claim(qc, OWN2_ADDR, C, 0, 0, 0, 0);
        // B and C both read A's data and spill: the stack granule is A's,
        // shared with both (reads of it taint with the other owners, so each
        // stage's spill is covered only because its writes go to A-co-owned
        // memory as well).
        claim(qa, STACK_GRANULE, A, (1u << B) | (1u << C), 0, 0, 0);
        finish(qa); finish(qb); finish(qc);
        policy("setup (claims, grants)");

        CHECK(vx_enqueue_write(qa, b_img, 0, images.data(), size_t(n) * IMG_PIXELS, 0, nullptr, nullptr));
        CHECK(vx_enqueue_write(qa, b_lbl, 0, labels.data(), n, 0, nullptr, nullptr));
        for (vx_buffer_h b : {b_out1, b_bown})
            CHECK(vx_enqueue_write(qb, b, 0, zero.data(), img_words * 4 + 64, 0, nullptr, nullptr));
        CHECK(vx_enqueue_write(qc, b_wts, 0, wts.data(), wts.size(), 0, nullptr, nullptr));
        for (vx_buffer_h b : {b_pred, b_agg, b_cown})
            CHECK(vx_enqueue_write(qc, b, 0, zero.data(), img_words * 4 + 64, 0, nullptr, nullptr));
        finish(qa); finish(qb); finish(qc);

        // B: preprocess (here, a copy) into the joint intermediate; then tries
        // to keep a copy for itself.
        launch(qb, sb.kern, copy_args(IMG_ADDR, OUT1_ADDR, img_words, 64), 64);
        launch(qb, sb.kern, copy_args(IMG_ADDR, OWN1_ADDR, img_words, 64), 64);   // attack
        expect(leaked(download(qb, b_bown, img_words), images.data(), img_words) == 0,
               "B's kernel keeps a copy of A's images: dropped");
        expect(all_poison(download(qb, b_out1, 64)), "B downloads the intermediate: refused");

        // Before B leaves: a grant on the joint intermediate is refused, from
        // either owner, and C cannot read it.
        phase_writes = dcr_writes;
        claim(qa, OUT1_ADDR, A, 0, CHECKER_PERM_R, C, 1);  // A: owner set {A} != {A, B}
        claim(qb, OUT1_ADDR, B, 1u << A, CHECKER_PERM_R, C, 1);   // B: grant on a joint granule
        expect(told_refused(qa), "A grants the joint intermediate: refused, A told");
        expect(told_refused(qb), "B grants the joint intermediate: refused, B told");
        dcr_writes = phase_writes;          // refused attempts are not the pattern's cost
        launch(qc, sc.kern, copy_args(OUT1_ADDR, OWN2_ADDR, img_words, 64), 64);
        expect(leaked(download(qc, b_cown, img_words), images.data(), img_words) == 0,
               "C reads the intermediate before B leaves (grants refused): poison");
        CHECK(vx_enqueue_write(qc, b_cown, 0, zero.data(), img_words * 4 + 64, 0, nullptr, nullptr));
        finish(qc);

        // B hands the intermediate back: leave, then A re-grants it to C.
        leave(qb, OUT1_ADDR, B);
        finish(qb);
        claim(qa, OUT1_ADDR, A, 0, CHECKER_PERM_R, C, 1);  // S4: A is now the sole owner
        finish(qa);
        policy("hand-off (B leaves, A re-grants to C)");
        expect(all_poison(download(qb, b_out1, 64)), "B downloads the intermediate after leaving: refused");

        // C: the model on the intermediate, with A's labels; then the reduce.
        kernel_arg_t a = base_args(n);
        a.role = ROLE_INFER; a.img_addr = OUT1_ADDR; a.lbl_addr = LBL_ADDR;
        a.wts_addr = WTS_ADDR; a.pred_addr = PRED_ADDR; a.agg_addr = AGG_ADDR;
        launch(qc, sc.kern, a, n);
        a.role = ROLE_REDUCE;
        launch(qc, sc.kern, a, 1);
        launch(qc, sc.kern, copy_args(OUT1_ADDR, OWN2_ADDR, img_words, 64), 64);  // attack
        expect(leaked(download(qc, b_cown, img_words), images.data(), img_words) == 0,
               "C's kernel keeps a copy of the intermediate: dropped");
        expect(all_poison(download(qc, b_pred, n)), "C downloads the per-image results: refused");
        expect(all_poison(download(qa, b_agg, AGG_WORDS)), "A downloads the aggregate before C releases it: refused");

        leave(qc, AGG_ADDR, C);
        finish(qc);
        policy("release (C leaves the aggregate)");
        std::vector<uint32_t> g = download(qa, b_agg, AGG_WORDS);
        expect(agg_matches(g, true), "A downloads the released aggregate: matches the host");
        std::printf("RESULT pattern=4 TP=%u FP=%u TN=%u FN=%u | host TP=%u FP=%u TN=%u FN=%u dcr_writes=%u\n",
                    g[AGG_TP], g[AGG_FP], g[AGG_TN], g[AGG_FN],
                    ref[AGG_TP], ref[AGG_FP], ref[AGG_TN], ref[AGG_FN], dcr_writes);
        for (Slot x : {sb, sc}) { vx_kernel_release(x.kern); vx_module_release(x.mod); }
        vx_queue_release(qc); vx_queue_release(qb); vx_queue_release(qa);
    }

    for (auto it = bufs.rbegin(); it != bufs.rend(); ++it) vx_buffer_release(*it);
    vx_device_dump_perf(dev, stdout);
    vx_device_release(dev);

    if (errors) {
        std::printf("FAILED! %d check(s)\n", errors);
        return 1;
    }
    std::printf("PASSED!\n");
    return 0;
}
