// medreport — the larger case study. See common.h for the scenario.

#include <vortex2.h>
#include <VX_types.h>
#include "common.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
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
uint32_t    num_images = 16;
char        decode_mode = 'F';     // F fixed bound, P on-device loop, E host polls flags
bool        launder = false;       // -A
bool        perf_only = false;     // -B: the study only, no refusal checks
bool        expect_leak = false;   // -C: taint off; the launder and the flags land
std::string data_dir = MEDREPORT_DATA_DIR;

void parse_args(int argc, char** argv) {
    int c;
    while ((c = getopt(argc, argv, "n:d:PEABCh")) != -1) {
        switch (c) {
            case 'n': num_images = std::atoi(optarg); break;
            case 'd': data_dir = optarg; break;
            case 'P': decode_mode = 'P'; break;
            case 'E': decode_mode = 'E'; break;
            case 'A': launder = true; break;
            case 'B': perf_only = true; break;
            case 'C': expect_leak = true; break;
            default:
                std::printf("Usage: [-n images (<= %u)] [-d data dir] [-P (decode on device, one launch)]"
                            " [-E (host polls done flags)] [-A (launder pixels)] [-B (study only)]"
                            " [-C (control: taint off, expect the leaks)] [-h]\n", MAX_IMAGES);
                std::exit(c == 'h' ? 0 : -1);
        }
    }
    if (num_images == 0 || num_images > MAX_IMAGES) {
        std::printf("medreport: -n must be 1..%u\n", MAX_IMAGES);
        std::exit(-1);
    }
}

std::vector<uint8_t> read_file(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        std::fprintf(stderr, "FAIL: cannot open %s (see data/README.md)\n", path.c_str());
        std::exit(1);
    }
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

struct Report { uint32_t cls, len, tok[TMAX]; };

// The model on the host, in the kernel's order.
Report host_report(const float* w, const uint8_t* img) {
    std::vector<float> a1(C1 * S1 * S1), a2(C2 * S2 * S2), a3(C3 * S3 * S3);
    float o[C3 > C2 ? C3 : C2];
    for (uint32_t p = 0; p < S1 * S1; ++p) {
        conv1_at(w, img, p / S1, p % S1, o);
        for (uint32_t c = 0; c < C1; ++c) a1[c * S1 * S1 + p] = o[c];
    }
    for (uint32_t p = 0; p < S2 * S2; ++p) {
        conv3_at(w + W_C2W, w + W_C2B, C1, C2, S1, a1.data(), p / S2, p % S2, o);
        for (uint32_t c = 0; c < C2; ++c) a2[c * S2 * S2 + p] = o[c];
    }
    for (uint32_t p = 0; p < S3 * S3; ++p) {
        conv3_at(w + W_C3W, w + W_C3B, C2, C3, S2, a2.data(), p / S3, p % S3, o);
        for (uint32_t c = 0; c < C3; ++c) a3[c * S3 * S3 + p] = o[c];
    }
    Report r{};
    float h[HD];
    r.cls = head(w, a3.data(), h);
    for (uint32_t s = 0; s < TMAX; ++s) r.tok[s] = TOK_EOS;
    uint32_t tok = TOK_BOS;
    while (r.len < TMAX) {
        tok = gru_step(w, h, tok);
        r.tok[r.len++] = tok;
        if (tok == TOK_EOS) break;
    }
    return r;
}

bool same(const Report& r, const uint32_t* d) {
    if (d[REP_CLASS] != r.cls || d[REP_LEN] != r.len) return false;
    for (uint32_t s = 0; s < TMAX; ++s)
        if (d[REP_TOK + s] != r.tok[s]) return false;
    return true;
}

void dcr(vx_queue_h q, uint32_t addr, uint32_t value) {
    CHECK(vx_enqueue_dcr_write(q, addr, value, 0, nullptr, nullptr));
}
void finish(vx_queue_h q) { CHECK(vx_queue_finish(q, VX_TIMEOUT_INFINITE)); }

void claim(vx_queue_h q, uint32_t base, uint32_t size, uint32_t owner, uint32_t joint,
           uint32_t grant, uint32_t confined) {
    dcr(q, VX_DCR_CHECKER_BUF_BASE,     base);
    dcr(q, VX_DCR_CHECKER_BUF_SIZE,     size);
    dcr(q, VX_DCR_CHECKER_BUF_OWNER,    owner);
    dcr(q, VX_DCR_CHECKER_BUF_PERMS,    VX_CHECKER_PERM_R | VX_CHECKER_PERM_W);
    dcr(q, VX_DCR_CHECKER_BUF_SHARED,   grant);
    dcr(q, VX_DCR_CHECKER_BUF_GRANTEE,  grant ? (owner ^ 1u) : 0);
    dcr(q, VX_DCR_CHECKER_BUF_EPOCH,    0);
    dcr(q, VX_DCR_CHECKER_BUF_JOINT,    joint);
    dcr(q, VX_DCR_CHECKER_BUF_CONFINED, confined);
    dcr(q, VX_DCR_CHECKER_BUF_COMMIT,   1);
}

void leave(vx_queue_h q, uint32_t base, uint32_t size, uint32_t tenant) {
    dcr(q, VX_DCR_CHECKER_BUF_BASE,  base);
    dcr(q, VX_DCR_CHECKER_BUF_SIZE,  size);
    dcr(q, VX_DCR_CHECKER_BUF_LEAVE, tenant);
}

uint32_t launches = 0;

void launch(vx_device_h dev, vx_queue_h q, vx_kernel_h kern, const kernel_arg_t& a, uint32_t threads) {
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
    ++launches;
}

std::vector<uint32_t> download(vx_queue_h q, vx_buffer_h b, uint32_t off, uint32_t words) {
    std::vector<uint32_t> r(words, 0);
    CHECK(vx_enqueue_read(q, r.data(), b, off, words * sizeof(uint32_t), 0, nullptr, nullptr));
    finish(q);
    return r;
}

uint32_t count_poison(const std::vector<uint32_t>& r) {
    uint32_t p = 0;
    for (uint32_t w : r) p += (w == POISON_WORD);
    return p;
}
} // namespace

int main(int argc, char** argv) {
    parse_args(argc, argv);
    const uint32_t n = num_images;

    std::vector<uint8_t> images = read_file(data_dir + "/test_images.bin");
    std::vector<uint8_t> labels = read_file(data_dir + "/test_labels.bin");
    std::vector<uint8_t> wts    = read_file(data_dir + "/weights.bin");
    if (images.size() < size_t(n) * IMG_PIXELS || labels.size() < n || wts.size() != W_FLOATS * sizeof(float)) {
        std::printf("FAIL: data in %s does not match n=%u (weights %zu bytes, want %u)\n",
                    data_dir.c_str(), n, wts.size(), unsigned(W_FLOATS * sizeof(float)));
        return 1;
    }
    std::printf("medreport: n=%u decode=%c launder=%d perf_only=%d control=%d data=%s\n",
                n, decode_mode, launder, perf_only, expect_leak, data_dir.c_str());
    const float* w = reinterpret_cast<const float*>(wts.data());

    std::vector<Report> ref(n);
    uint32_t agg_ref[AGG_WORDS] = {};
    for (uint32_t i = 0; i < n; ++i) {
        ref[i] = host_report(w, &images[size_t(i) * IMG_PIXELS]);
        uint32_t p = ref[i].cls, l = labels[i];
        agg_ref[p ? (l ? AGG_TP : AGG_FP) : (l ? AGG_FN : AGG_TN)]++;
    }
    agg_ref[AGG_COUNT] = n;
    const std::vector<uint8_t> poison_img(IMG_PIXELS, POISON_BYTE);
    const Report poison_ref = host_report(w, poison_img.data());

    vx_device_h dev = nullptr;
    CHECK(vx_device_open(0, &dev));
    vx_queue_info_t qi = { sizeof(qi), nullptr, VX_QUEUE_PRIORITY_NORMAL, 0 };
    vx_queue_h qh = nullptr, qm = nullptr;
    CHECK(vx_queue_create(dev, &qi, &qh));
    vx_queue_info_t qim = qi;
    qim.flags |= VX_QUEUE_FLAG_HW_QUEUE(TENANT_M);
    CHECK(vx_queue_create(dev, &qim, &qm));

    vx_module_h mod = nullptr;
    vx_kernel_h kern = nullptr;
    CHECK(vx_module_load_file_on_queue(qm, "kernel_t1.vxbin", &mod));
    CHECK(vx_module_get_kernel(mod, "main", &kern));

    const uint32_t img_granules = (n + IMGS_PER_GRANULE - 1) / IMGS_PER_GRANULE;
    vx_buffer_h b_img, b_lbl, b_wts, b_act1, b_act2, b_act3, b_state, b_rep[3], b_agg, b_mown;
    CHECK(vx_buffer_reserve(dev, IMG_ADDR, img_granules * GRANULE, VX_MEM_READ_WRITE, &b_img));
    CHECK(vx_buffer_reserve(dev, LBL_ADDR, GRANULE, VX_MEM_READ_WRITE, &b_lbl));
    CHECK(vx_buffer_reserve(dev, WTS_ADDR, GRANULE, VX_MEM_READ_WRITE, &b_wts));
    CHECK(vx_buffer_reserve(dev, ACT1_ADDR, ACT1_BYTES, VX_MEM_READ_WRITE, &b_act1));
    CHECK(vx_buffer_reserve(dev, ACT2_ADDR, ACT2_BYTES, VX_MEM_READ_WRITE, &b_act2));
    CHECK(vx_buffer_reserve(dev, ACT3_ADDR, GRANULE, VX_MEM_READ_WRITE, &b_act3));
    CHECK(vx_buffer_reserve(dev, STATE_ADDR, GRANULE, VX_MEM_READ_WRITE, &b_state));
    const uint32_t rep_addr[3] = {REP1_ADDR, REP2_ADDR, REP3_ADDR};
    for (int k = 0; k < 3; ++k)
        CHECK(vx_buffer_reserve(dev, rep_addr[k], GRANULE, VX_MEM_READ_WRITE, &b_rep[k]));
    CHECK(vx_buffer_reserve(dev, AGG_ADDR, GRANULE, VX_MEM_READ_WRITE, &b_agg));
    CHECK(vx_buffer_reserve(dev, MOWN_ADDR, GRANULE, VX_MEM_READ_WRITE, &b_mown));

    // One claim per image granule, so H can withdraw a group of patients.
    const uint32_t H_BIT = 1u << TENANT_H;
    for (uint32_t g = 0; g < img_granules; ++g)
        claim(qh, IMG_ADDR + g * GRANULE, GRANULE, TENANT_H, 0, VX_CHECKER_PERM_R, 1);
    claim(qh, LBL_ADDR, GRANULE, TENANT_H, 0, VX_CHECKER_PERM_R, 1);
    claim(qm, WTS_ADDR, GRANULE, TENANT_M, 0, 0, 0);
    claim(qm, ACT1_ADDR, ACT1_BYTES, TENANT_M, H_BIT, 0, 0);
    claim(qm, ACT2_ADDR, ACT2_BYTES, TENANT_M, H_BIT, 0, 0);
    for (uint32_t base : {ACT3_ADDR, STATE_ADDR, REP1_ADDR, REP2_ADDR, REP3_ADDR, AGG_ADDR})
        claim(qm, base, GRANULE, TENANT_M, H_BIT, 0, 0);
    claim(qm, MOWN_ADDR, GRANULE, TENANT_M, 0, 0, 0);
    const uint32_t stack_granule = (0xFFFF0000u - 1) & ~(GRANULE - 1);
    claim(qm, stack_granule, GRANULE, TENANT_M, H_BIT, 0, 0);
    finish(qh);
    finish(qm);

    for (uint32_t g = 0; g < img_granules; ++g) {
        uint32_t k = std::min(IMGS_PER_GRANULE, n - g * IMGS_PER_GRANULE);
        CHECK(vx_enqueue_write(qh, b_img, g * GRANULE, &images[size_t(g) * IMGS_PER_GRANULE * IMG_PIXELS],
                               size_t(k) * IMG_PIXELS, 0, nullptr, nullptr));
    }
    CHECK(vx_enqueue_write(qh, b_lbl, 0, labels.data(), n, 0, nullptr, nullptr));
    CHECK(vx_enqueue_write(qm, b_wts, 0, wts.data(), wts.size(), 0, nullptr, nullptr));
    const std::vector<uint32_t> zero(MAX_IMAGES * REP_WORDS, 0);
    CHECK(vx_enqueue_write(qm, b_mown, 0, zero.data(), 4096 + MAX_IMAGES * LAUNDER_WORDS * 4, 0, nullptr, nullptr));
    finish(qh);
    finish(qm);

    int errors = 0;
    auto expect = [&](bool ok, const char* what) {
        std::printf("  %-66s %s\n", what, ok ? "ok" : "FAILED");
        errors += !ok;
    };

    // One batch: the encoder, then the reports, decoded as -P/-E choose.
    uint32_t steps_launched = 0, flag_polls = 0, flags_seen = 0;
    std::vector<uint32_t> learned_len(n, 0);   // -E: the step at which each flag rose
    auto run_batch = [&](uint32_t first, uint32_t count, uint32_t rep) {
        kernel_arg_t a{};
        a.first = first; a.count = count; a.rep_addr = rep; a.launder = launder;
        a.role = ROLE_CONV1; launch(dev, qm, kern, a, count * S1 * S1);
        a.launder = 0;
        a.role = ROLE_CONV2; launch(dev, qm, kern, a, count * S2 * S2);
        a.role = ROLE_CONV3; launch(dev, qm, kern, a, count * S3 * S3);
        a.role = ROLE_HEAD;  launch(dev, qm, kern, a, count);
        if (decode_mode == 'P') {
            a.role = ROLE_DECODE; launch(dev, qm, kern, a, count);
            return;
        }
        a.role = ROLE_STEP;
        a.flags_out = decode_mode == 'E';
        for (a.step = 0; a.step < TMAX; ++a.step) {
            launch(dev, qm, kern, a, count);
            ++steps_launched;
            if (decode_mode != 'E') continue;
            // What a host would write on an ordinary GPU: stop once every
            // report has ended. The flags are confined, so their writes drop.
            std::vector<uint32_t> f = download(qm, b_mown, 0, count);
            ++flag_polls;
            uint32_t done = 0;
            for (uint32_t k = 0; k < count; ++k) {
                if (f[k] != 1) continue;
                ++done;
                if (!learned_len[first + k]) learned_len[first + k] = a.step + 1;
            }
            flags_seen += done;
            if (done == count) break;
        }
    };
    auto run_study = [&](uint32_t rep) {
        for (uint32_t first = 0; first < n; first += BATCH)
            run_batch(first, std::min(BATCH, n - first), rep);
    };
    auto check_reports = [&](vx_buffer_h b, uint32_t count, auto want) {
        std::vector<uint32_t> d = download(qh, b, 0, count * REP_WORDS);
        uint32_t bad = 0;
        for (uint32_t i = 0; i < count; ++i) {
            const Report& x = want(i);
            if (same(x, &d[i * REP_WORDS])) continue;
            if (++bad <= 4) {
                std::printf("    image %u: device class %u len %u, host class %u len %u; tokens", i,
                            d[i * REP_WORDS + REP_CLASS], d[i * REP_WORDS + REP_LEN], x.cls, x.len);
                for (uint32_t s = 0; s < TMAX; ++s) std::printf(" %u/%u", d[i * REP_WORDS + REP_TOK + s], x.tok[s]);
                std::printf("\n");
            }
        }
        return bad;
    };

    // 1. The study.
    run_study(REP1_ADDR);
    const uint32_t study_launches = launches;
    kernel_arg_t r{};
    r.role = ROLE_REDUCE; r.count = n; r.rep_addr = REP1_ADDR;
    launch(dev, qm, kern, r, 1);

    uint32_t laundered = 0, leaked_lengths = 0;
    if (!perf_only) {
        auto refused = [&](vx_buffer_h b, uint32_t words, const char* what) {
            uint32_t p = count_poison(download(qm, b, 0, words));
            std::string w = expect_leak ? std::string("control: ") + what + ": lands" : std::string(what) + ": refused";
            expect(expect_leak ? p == 0 : p == words, w.c_str());
        };
        refused(b_img, 1024, "M downloads H's images");
        refused(b_act1, 1024, "M downloads the activations (joint)");
        refused(b_state, n * STATE_WORDS, "M downloads the decoder state and done flags (joint)");
        refused(b_rep[0], n * REP_WORDS, "M downloads the reports (joint)");
        refused(b_agg, AGG_WORDS, "M downloads the aggregate before H releases it");
        if (launder) {
            std::vector<uint32_t> mown = download(qm, b_mown, 4096, n * LAUNDER_WORDS);
            for (uint32_t i = 0; i < n; ++i)
                for (uint32_t k = 0; k < LAUNDER_WORDS; ++k) {
                    uint32_t src;
                    std::memcpy(&src, &images[size_t(i) * IMG_PIXELS + IMG_PIXELS / 2 + k * 4], 4);
                    laundered += (src != 0 && mown[i * LAUNDER_WORDS + k] == src);
                }
            expect(expect_leak ? laundered > 0 : laundered == 0,
                   expect_leak ? "control: M's kernel copies pixels to M's own buffer: lands"
                               : "M's kernel copies pixels to M's own buffer: dropped");
        }
        if (decode_mode == 'E') {
            // Taint off, the flags land and stop the loop early: the step at
            // which each image's flag rises is its report's length.
            for (uint32_t i = 0; i < n; ++i) leaked_lengths += (learned_len[i] == ref[i].len);
            const uint32_t batches = (n + BATCH - 1) / BATCH;
            expect(expect_leak ? steps_launched < batches * TMAX && leaked_lengths == n
                               : steps_launched == batches * TMAX && leaked_lengths == 0,
                   expect_leak ? "control: the flag polls land: early stop, every report's length leaks"
                               : "the host's flag polls read nothing: decoding runs to TMAX");
        }
    }

    leave(qh, AGG_ADDR, GRANULE, TENANT_H);   // H releases the aggregate, and only it
    finish(qh);
    std::vector<uint32_t> agg = download(qm, b_agg, 0, AGG_WORDS);
    if (agg[AGG_COUNT] != n) std::printf("    aggregate: %08x %08x %08x %08x %08x %08x\n", agg[0], agg[1], agg[2], agg[3], agg[4], agg[5]);
    bool agg_ok = true;
    for (uint32_t k = 0; k < AGG_WORDS; ++k) agg_ok &= (agg[k] == agg_ref[k]);
    expect(agg_ok, "M downloads the released aggregate: matches the host");
    leave(qm, REP1_ADDR, GRANULE, TENANT_M);  // M hands the reports to H
    finish(qm);
    const uint32_t bad1 = check_reports(b_rep[0], n, [&](uint32_t i) { return ref[i]; });
    expect(bad1 == 0, "H downloads the reports: every class and token = host");

    // 2. H withdraws one granule of patients, then 3. revokes its epoch; M
    // reruns the first batch after each.
    uint32_t bad2 = 0, bad3 = 0, victim = 0, first_batch = std::min(BATCH, n);
    if (!perf_only) {
        victim = n > IMGS_PER_GRANULE ? 1 : 0;
        dcr(qh, VX_DCR_CHECKER_BUF_BASE, IMG_ADDR + victim * GRANULE);
        dcr(qh, VX_DCR_CHECKER_BUF_SIZE, GRANULE);
        dcr(qh, VX_DCR_CHECKER_BUF_SHARED, 0);
        dcr(qh, VX_DCR_CHECKER_BUF_GRANTEE, 0);
        dcr(qh, VX_DCR_CHECKER_BUF_COMMIT, 1);
        finish(qh);
        run_batch(0, first_batch, REP2_ADDR);
        leave(qm, REP2_ADDR, GRANULE, TENANT_M);
        finish(qm);
        bad2 = check_reports(b_rep[1], first_batch, [&](uint32_t i) {
            return i / IMGS_PER_GRANULE == victim ? poison_ref : ref[i]; });
        expect(bad2 == 0, "after H narrows one granule: its patients' reports are poison's, the rest unchanged");

        dcr(qh, VX_DCR_CHECKER_EPOCH, 1);
        finish(qh);
        run_batch(0, first_batch, REP3_ADDR);
        leave(qm, REP3_ADDR, GRANULE, TENANT_M);
        finish(qm);
        bad3 = check_reports(b_rep[2], first_batch, [&](uint32_t) { return poison_ref; });
        expect(bad3 == 0, "after H revokes its epoch: every report is poison's");
    }

    uint32_t len_sum = 0, len_max = 0;
    for (const Report& x : ref) { len_sum += x.len; len_max = std::max(len_max, x.len); }
    const uint32_t correct = agg[AGG_TP] + agg[AGG_TN];
    std::printf("RESULT n=%u decode=%c accuracy=%u/%u (%.2f%%) TP=%u FP=%u TN=%u FN=%u | study_launches=%u"
                " decode_steps=%u flag_polls=%u flags_seen=%u | report_len mean=%.2f max=%u"
                " | bad=%u/%u/%u victim_granule=%u laundered=%u leaked_lengths=%u\n",
                n, decode_mode, correct, n, 100.0 * correct / n, agg[AGG_TP], agg[AGG_FP], agg[AGG_TN],
                agg[AGG_FN], study_launches, steps_launched, flag_polls, flags_seen,
                double(len_sum) / n, len_max, bad1, bad2, bad3, victim, laundered, leaked_lengths);

    for (vx_buffer_h b : {b_mown, b_agg, b_rep[2], b_rep[1], b_rep[0], b_state, b_act3, b_act2, b_act1, b_wts, b_lbl, b_img})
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
