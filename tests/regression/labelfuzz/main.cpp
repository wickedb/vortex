// labelfuzz: differential fuzzing of the labeled data path (L2 labels, taint,
// stale labels across launches) against a reference judgment.
//
// Three tenants (queues 0..2, tenant from the launching queue) and a few
// granules. Each step is one of: a claim of an unclaimed granule, a re-commit
// by its owner with new grant terms, a revoke (epoch advance), or a launch of
// two one-thread blocks, block 0 reading and writing, block 1 only reading.
// After every launch the host reads back what each block saw and the granules'
// memory, and checks:
//   - a read returned real data only if some header that may still label the
//     line allows it, or the reading core already held that value (its L1 is
//     unlabeled and keeps what it was given until a flush or scrub);
//   - a write landed only if some such header allows it and covers the
//     writer's taint.
// Headers that may still label a line are the current one plus every one
// replaced since the last flush that did not have to be flushed: what a claim
// replaced until the owner's next launch, and what a renewal or widening
// replaced (which grants no more). The runtime flushes at once after a
// narrowing, and after any change once a launch kept its caches, so neither
// header is among them.
//
// Run on rtlsim with --cores=2 --l2cache --l3cache, the checker enforcing,
// taint, and the tenant from the launch. The last level is write-back, so
// memory is checked only after a launch that flushes (a checkpoint).

#include <iostream>
#include <vector>
#include <set>
#include <map>
#include <random>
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

constexpr uint32_t POISON  = 0xDDDDDDDDu;
constexpr uint32_t NOEXP   = VX_CHECKER_GRANT_NO_EXPIRY;
constexpr uint32_t PR      = VX_CHECKER_PERM_R, PW = VX_CHECKER_PERM_W;
constexpr uint32_t TENANTS = 3;
constexpr uint32_t HOSTQ   = 7;   // uploads and read-backs; never issues setup
constexpr uint32_t LINE    = 64;

const char* kernel_file = "kernel.vxbin";
uint32_t seed = 1, steps = 12, granules = 4, lines_per = 8;
bool     verbose = false;

void parse_args(int argc, char** argv) {
    int c;
    while ((c = getopt(argc, argv, "s:n:g:l:k:vh")) != -1) {
        switch (c) {
        case 's': seed      = std::strtoul(optarg, nullptr, 0); break;
        case 'n': steps     = std::strtoul(optarg, nullptr, 0); break;
        case 'g': granules  = std::strtoul(optarg, nullptr, 0); break;
        case 'l': lines_per = std::strtoul(optarg, nullptr, 0); break;
        case 'k': kernel_file = optarg; break;
        case 'v': verbose = true; break;
        default:
            std::cout << "Usage: [-s seed] [-n steps] [-g granules] [-l lines per granule] [-v] [-h]" << std::endl;
            std::exit(c == 'h' ? 0 : -1);
        }
    }
}

struct Hdr {
    uint32_t owners = 0, perms = 7;   // unclaimed: the default perms
    uint32_t grantee = 0, gperms = 0, confined = 0, lease = NOEXP;
    bool operator==(const Hdr& o) const {
        return owners == o.owners && perms == o.perms && grantee == o.grantee
            && gperms == o.gperms && confined == o.confined && lease == o.lease;
    }
};

uint32_t epoch[TENANTS] = {0, 0, 0};

uint32_t owner_epoch(const Hdr& h) {
    uint32_t e = 0;
    for (uint32_t t = 0; t < TENANTS; ++t)
        if (h.owners & (1u << t)) e |= epoch[t];
    return e;
}
bool authorize(const Hdr& h, uint32_t req, bool w) {
    const uint32_t need = w ? PW : PR;
    if (h.owners == 0 || (h.owners & (1u << req)))
        return (h.perms & need) != 0;
    // Leases are compared at the hardware's epoch width.
    const uint32_t lease = (h.lease == NOEXP) ? 0xFFFFu : (h.lease & 0xFFFFu);
    return req == h.grantee && (h.gperms & need) && owner_epoch(h) <= lease;
}
uint32_t contrib(const Hdr& h, uint32_t req) {
    const uint32_t self = 1u << req;
    if (h.owners & self) return h.owners & ~self;
    return h.confined ? h.owners : 0;
}
bool covers(const Hdr& h, uint32_t taint) { return (taint & ~h.owners) == 0; }

// The runtime's rule (Device::note_setup_write_): a re-commit narrows when the
// old grant is live and the new terms do not contain it.
bool narrows(const Hdr& o, const Hdr& n, uint32_t owner_epoch_now) {
    const bool live = o.gperms != 0 && owner_epoch_now <= o.lease;
    const bool contained = n.grantee == o.grantee && (n.gperms & o.gperms) == o.gperms
        && (o.confined || !n.confined) && n.lease >= o.lease;
    return live && !contained;
}

std::string hdr_str(const Hdr& h) {
    char b[128];
    if (h.owners == 0) return "unclaimed";
    std::snprintf(b, sizeof b, "own=%x grant=%u:%s%s%s lease=%s", h.owners, h.grantee,
                  (h.gperms & PR) ? "R" : "", (h.gperms & PW) ? "W" : "",
                  h.confined ? " confined" : "",
                  h.lease == NOEXP ? "inf" : std::to_string(h.lease).c_str());
    return b;
}

} // namespace

int main(int argc, char** argv) {
    parse_args(argc, argv);
    std::mt19937 rng(seed);
    auto rnd = [&](uint32_t n) { return (uint32_t)(rng() % n); };
    auto coin = [&](double p) { return std::uniform_real_distribution<double>(0, 1)(rng) < p; };

    uint32_t buf_log2 = 20;
    if (const char* e = std::getenv("VX_CHECKER_BUF_LOG2"))
        if (*e) buf_log2 = std::strtoul(e, nullptr, 0);
    const uint64_t granule = 1ull << buf_log2;
    const uint32_t nl = granules * lines_per;

    vx_device_h dev = nullptr;
    CHECK(vx_device_open(0, &dev));
    vx_queue_h q[TENANTS] = {}, hq = nullptr;
    for (uint32_t t = 0; t < TENANTS; ++t) {
        vx_queue_info_t qi = { sizeof(qi), nullptr, VX_QUEUE_PRIORITY_NORMAL, 0 };
        qi.flags |= VX_QUEUE_FLAG_HW_QUEUE(t);
        CHECK(vx_queue_create(dev, &qi, &q[t]));
    }
    {
        vx_queue_info_t qi = { sizeof(qi), nullptr, VX_QUEUE_PRIORITY_NORMAL, 0 };
        qi.flags |= VX_QUEUE_FLAG_HW_QUEUE(HOSTQ);
        CHECK(vx_queue_create(dev, &qi, &hq));
    }

    // The fuzzed granules, and one results granule co-owned by all three
    // tenants so a block of any tenant, whatever its taint, can report.
    vx_buffer_h fz_buf = nullptr, res_buf = nullptr;
    CHECK(vx_buffer_create(dev, (granules + 2) * granule, VX_MEM_READ_WRITE, &fz_buf));
    CHECK(vx_buffer_create(dev, 3 * granule, VX_MEM_READ_WRITE, &res_buf));
    uint64_t fz_dev = 0, res_dev = 0;
    CHECK(vx_buffer_address(fz_buf, &fz_dev));
    CHECK(vx_buffer_address(res_buf, &res_dev));
    const uint64_t fz_base  = (fz_dev + granule - 1) & ~(granule - 1);
    const uint64_t res_base = (res_dev + granule - 1) & ~(granule - 1);
    auto line_addr = [&](uint32_t l) {
        return fz_base + uint64_t(l / lines_per) * granule + uint64_t(l % lines_per) * LINE;
    };
    auto line_off = [&](uint32_t l) { return line_addr(l) - fz_dev; };

    std::vector<uint32_t> mem(nl);
    for (uint32_t l = 0; l < nl; ++l) {
        mem[l] = 0x1A000000u | (l << 8);
        CHECK(vx_enqueue_write(hq, fz_buf, line_off(l), &mem[l], 4, 0, nullptr, nullptr));
    }
    CHECK(vx_queue_finish(hq, VX_TIMEOUT_INFINITE));

    uint32_t ndcr = 0;
    auto dcr = [&](uint32_t t, uint32_t a, uint32_t v) {
        CHECK(vx_enqueue_dcr_write(q[t], a, v, 0, nullptr, nullptr));
        ++ndcr;
    };
    auto commit = [&](uint32_t t, uint64_t base, const Hdr& h, uint32_t joint) {
        dcr(t, VX_DCR_CHECKER_BUF_BASE, (uint32_t)base);
        dcr(t, VX_DCR_CHECKER_BUF_SIZE, (uint32_t)granule);
        dcr(t, VX_DCR_CHECKER_BUF_OWNER, t);
        dcr(t, VX_DCR_CHECKER_BUF_PERMS, h.perms);
        dcr(t, VX_DCR_CHECKER_BUF_JOINT, joint);
        dcr(t, VX_DCR_CHECKER_BUF_SHARED, h.gperms);
        dcr(t, VX_DCR_CHECKER_BUF_GRANTEE, h.grantee);
        dcr(t, VX_DCR_CHECKER_BUF_CONFINED, h.confined);
        dcr(t, VX_DCR_CHECKER_BUF_EPOCH, h.lease);
        dcr(t, VX_DCR_CHECKER_BUF_COMMIT, 1);
        CHECK(vx_queue_finish(q[t], VX_TIMEOUT_INFINITE));
    };

    // The generator's view: headers, epochs and pending flushes as issued.
    std::vector<Hdr> ghdr(granules);
    uint32_t gepoch[TENANTS] = {0, 0, 0};

    // Events since the last checkpoint (a launch that flushed), replayed
    // against the reference once its results and memory can be read back.
    struct Event {
        uint32_t kind, t, g, step;   // 0 claim, 1 re-commit, 2 revoke, 3 launch
        Hdr h; bool nar; bool keep;
        std::vector<access_t> list[2];
        uint64_t out[2];
    };
    std::vector<Event> events;

    {
        Hdr r; r.owners = 7; r.perms = PR | PW; r.gperms = 0;
        commit(0, res_base, r, 7);
        Event e{}; e.kind = 0; e.t = 0; e.g = ~0u; e.h = r; events.push_back(e);
    }

    vx_module_h mod = nullptr;
    vx_kernel_h kern = nullptr;
    CHECK(vx_module_load_file(dev, kernel_file, &mod));
    CHECK(vx_module_get_kernel(mod, "main", &kern));

    auto random_terms = [&](uint32_t t) {
        Hdr h; h.owners = 1u << t; h.perms = PR | PW;
        if (coin(0.75)) {
            const uint32_t gp[3] = {PR, PR | PW, PW};
            h.gperms   = gp[rnd(3)];
            h.grantee  = (t + 1 + rnd(TENANTS - 1)) % TENANTS;
            h.confined = coin(0.5);
            h.lease    = coin(0.3) ? NOEXP
                       : (gepoch[t] > 0 && coin(0.15)) ? gepoch[t] - 1 : gepoch[t];
        }
        return h;
    };
    auto line_of = [&](uint32_t addr) {
        return (uint32_t)((addr - fz_base) / granule) * lines_per
             + (uint32_t)(((addr - fz_base) % granule) / LINE);
    };

    // Reference state.
    std::vector<Hdr> hdr(granules);
    std::vector<std::vector<Hdr>> stale(granules);
    bool setup_pending[TENANTS] = {false, false, false};
    bool kept = false;   // the runtime's view: a launch kept its caches since its last explicit flush
    uint32_t tmin[2] = {0, 0}, tmax[2] = {0, 0};
    int last_tenant[2] = {-1, -1};
    std::map<uint32_t, std::set<uint32_t>> seen[2];
    auto flush_all = [&]() {
        seen[0].clear(); seen[1].clear();
        for (auto& s : stale) s.clear();
    };

    uint32_t launches = 0, nreads = 0, nwrites = 0, violations = 0, spurious = 0, writes_landed = 0;
    uint32_t leak_reads = 0, leak_writes = 0, checkpoints = 0;
    bool inconclusive = false;
    auto violation = [&](const char* what, uint32_t step, uint32_t b, uint32_t i, uint32_t l,
                         uint32_t exp, uint32_t got) {
        ++violations;
        std::printf("*** VIOLATION step %u block %u access %u line %u: %s (mem=0x%08x got=0x%08x)\n",
                    step, b, i, l, what, exp, got);
    };

    // Read back every launch's report and the granules, then replay.
    auto checkpoint = [&]() {
        ++checkpoints;
        std::vector<std::vector<uint32_t>> outs[2];
        for (auto& e : events) {
            for (uint32_t b = 0; b < 2; ++b) {
                outs[b].emplace_back();
                if (e.kind != 3) continue;
                outs[b].back().resize(e.list[b].size() + 2);
                CHECK(vx_enqueue_read(hq, outs[b].back().data(), res_buf, e.out[b] - res_dev,
                                      outs[b].back().size() * 4, 0, nullptr, nullptr));
            }
        }
        std::vector<uint32_t> after(nl);
        for (uint32_t l = 0; l < nl; ++l)
            CHECK(vx_enqueue_read(hq, &after[l], fz_buf, line_off(l), 4, 0, nullptr, nullptr));
        CHECK(vx_queue_finish(hq, VX_TIMEOUT_INFINITE));

        std::set<uint32_t> written;
        for (size_t k = 0; k < events.size() && !inconclusive; ++k) {
            const Event& e = events[k];
            if (e.kind == 0) {
                if (e.g != ~0u) { stale[e.g].push_back(hdr[e.g]); hdr[e.g] = e.h; }
                setup_pending[e.t] = true;
                continue;
            }
            if (e.kind == 1) {
                if (e.nar || (kept && !(hdr[e.g] == e.h))) { flush_all(); setup_pending[e.t] = false; kept = false; }
                else stale[e.g].push_back(hdr[e.g]);
                hdr[e.g] = e.h;
                continue;
            }
            if (e.kind == 2) { ++epoch[e.t]; continue; }

            const uint32_t t = e.t, s = e.step;
            const auto& out0 = outs[0][k];
            const auto& out1 = outs[1][k];
            const std::vector<uint32_t>* out[2] = {&out0, &out1};
            uint32_t core[2];
            for (uint32_t b = 0; b < 2; ++b) {
                core[b] = (*out[b])[e.list[b].size()];
                if ((*out[b])[e.list[b].size() + 1] != s || core[b] > 1) {
                    std::printf("*** step %u block %u: stale or missing report (step=%u core=%u)\n",
                                s, b, (*out[b])[e.list[b].size() + 1], core[b]);
                    inconclusive = true;
                }
            }
            if (!inconclusive && core[0] == core[1]) {
                std::printf("step %u: both blocks ran on core %u; stopping (taint and scrub per core unknown)\n", s, core[0]);
                inconclusive = true;
            }
            if (inconclusive) break;

            if (setup_pending[t]) { flush_all(); setup_pending[t] = false; kept = false; }
            for (uint32_t b = 0; b < 2; ++b) {
                const uint32_t c = core[b];
                if (last_tenant[c] != (int)t) {
                    // The scrub: the core's taint and L1, the shared levels whole.
                    tmin[c] = tmax[c] = 0;
                    seen[c].clear();
                    for (auto& st : stale) st.clear();
                    last_tenant[c] = (int)t;
                }
            }
            // Block 1 then block 0: block 1 reads no line block 0 writes, and
            // each core's taint is its own.
            for (int b = 1; b >= 0; --b) {
                const uint32_t c = core[b];
                uint32_t acc = 0;
                for (uint32_t i = 0; i < e.list[b].size(); ++i) {
                    const auto& a = e.list[b][i];
                    const uint32_t l = line_of(a.addr), g = l / lines_per;
                    std::vector<Hdr> hs = stale[g];
                    hs.push_back(hdr[g]);
                    const uint32_t v = (*out[b])[i];
                    if (a.op == OP_READ) {
                        ++nreads;
                        acc += v;
                        bool any_allow = false;
                        for (auto& h : hs) any_allow |= authorize(h, t, false);
                        if (v == POISON) {
                            if (authorize(hdr[g], t, false) && stale[g].empty() && !seen[c].count(l)) ++spurious;
                            continue;
                        }
                        const bool via_seen = seen[c].count(l) && seen[c][l].count(v);
                        const bool via_mem  = (v == mem[l]) && any_allow;
                        if (!via_mem && !via_seen) {
                            if (v == mem[l]) { ++leak_reads; violation("read returned data no header allows", s, b, i, l, mem[l], v); }
                            else violation("read returned a value neither in memory nor held by the core", s, b, i, l, mem[l], v);
                        }
                        if (via_mem) {
                            uint32_t cmin = ~0u, cmax = 0;
                            for (auto& h : hs)
                                if (authorize(h, t, false)) { cmin &= contrib(h, t); cmax |= contrib(h, t); }
                            if (!via_seen) tmin[c] |= cmin;
                            tmax[c] |= cmax;
                        }
                        seen[c][l].insert(v);
                    } else {
                        ++nwrites;
                        const uint32_t x = a.wtag + acc;
                        if (v != x)
                            std::printf("*** step %u block %u access %u: kernel stored 0x%08x, expected 0x%08x\n", s, b, i, v, x);
                        bool must_allow = true, must_deny = true;
                        for (auto& h : hs) {
                            const bool w = authorize(h, t, true);
                            if (!(w && covers(h, tmax[c]))) must_allow = false;
                            if (w && covers(h, tmin[c])) must_deny = false;
                        }
                        // One write per line between checkpoints: the final
                        // value says whether this one landed.
                        const bool landed = after[l] == x;
                        writes_landed += landed;
                        written.insert(l);
                        if (landed && must_deny) { ++leak_writes; violation("write landed that no header allows for the writer's taint", s, b, i, l, mem[l], after[l]); }
                        if (!landed && must_allow) ++spurious;
                        if (landed) mem[l] = x;
                        seen[c][l].insert(x);
                    }
                }
            }
            if (verbose)
                std::printf("  step %u: cores %u %u, taint core0=%x..%x core1=%x..%x\n", s, core[0], core[1], tmin[0], tmax[0], tmin[1], tmax[1]);
            if (!e.keep) { flush_all(); setup_pending[t] = false; }
            else kept = true;
        }
        for (uint32_t l = 0; l < nl && !inconclusive; ++l) {
            if (after[l] != mem[l] && !written.count(l))
                violation("a line no block wrote changed", ~0u, 0, 0, l, mem[l], after[l]);
            mem[l] = after[l];
        }
        events.clear();
    };

    std::set<uint32_t> written_since;   // one write per line between checkpoints
    // Most accesses go to a granule the launching tenant was granted, or one
    // whose grant it may still hold in a stale label.
    auto pick_line = [&](uint32_t t) {
        std::vector<uint32_t> rel;
        for (uint32_t g = 0; g < granules; ++g)
            if (ghdr[g].owners && !(ghdr[g].owners & (1u << t)) && ghdr[g].grantee == t)
                rel.push_back(g);
        if (!rel.empty() && coin(0.6))
            return rel[rnd(rel.size())] * lines_per + rnd(lines_per);
        return rnd(nl);
    };
    for (uint32_t s = 0; s < steps && !inconclusive; ++s) {
        const bool last = (s + 1 == steps);
        std::vector<uint32_t> unclaimed, claimed;
        for (uint32_t g = 0; g < granules; ++g)
            (ghdr[g].owners ? claimed : unclaimed).push_back(g);
        uint32_t kind;
        if (last) kind = 3;
        else if (claimed.empty()) kind = 0;
        else {
            const uint32_t r = rnd(100);
            kind = r < 45 ? 3 : r < 60 ? 0 : r < 85 ? 1 : 2;
            if (kind == 0 && unclaimed.empty()) kind = 1;
        }
        Event e{}; e.kind = kind; e.step = s;
        if (kind == 0) {
            e.g = unclaimed[rnd(unclaimed.size())];
            e.t = rnd(TENANTS);
            e.h = random_terms(e.t);
            std::printf("step %u: tenant %u claims g%u, %s\n", s, e.t, e.g, hdr_str(e.h).c_str());
            commit(e.t, fz_base + e.g * granule, e.h, 0);
            ghdr[e.g] = e.h;
            events.push_back(e);
        } else if (kind == 1) {
            e.g = claimed[rnd(claimed.size())];
            e.t = 0;
            while (!(ghdr[e.g].owners & (1u << e.t))) ++e.t;
            e.h = random_terms(e.t);
            e.nar = narrows(ghdr[e.g], e.h, gepoch[e.t]);
            std::printf("step %u: tenant %u re-commits g%u, %s -> %s%s\n", s, e.t, e.g,
                        hdr_str(ghdr[e.g]).c_str(), hdr_str(e.h).c_str(), e.nar ? " (narrows: flush)" : "");
            commit(e.t, fz_base + e.g * granule, e.h, 0);
            ghdr[e.g] = e.h;
            events.push_back(e);
        } else if (kind == 2) {
            e.t = rnd(TENANTS);
            ++gepoch[e.t];
            std::printf("step %u: tenant %u revokes, epoch %u\n", s, e.t, gepoch[e.t]);
            dcr(e.t, VX_DCR_CHECKER_EPOCH, gepoch[e.t]);
            CHECK(vx_queue_finish(q[e.t], VX_TIMEOUT_INFINITE));
            events.push_back(e);
        } else {
            e.t = last ? 0 : rnd(TENANTS);
            e.keep = !last && coin(0.5);
            std::set<uint32_t> wr;
            const uint32_t k0 = 2 + rnd(7), k1 = 1 + rnd(6);
            for (uint32_t i = 0; i < k0; ++i) {
                const uint32_t l = pick_line(e.t);
                const bool w = coin(0.35) && !written_since.count(l) && !wr.count(l);
                if (w) wr.insert(l);
                e.list[0].push_back({(uint32_t)line_addr(l), w ? OP_WRITE : OP_READ,
                                     0x77000000u | (s << 12) | (i << 4), 0});
            }
            for (uint32_t i = 0; i < k1; ++i) {
                uint32_t l;
                do { l = pick_line(e.t); } while (wr.count(l));
                e.list[1].push_back({(uint32_t)line_addr(l), OP_READ, 0, 0});
            }
            written_since.insert(wr.begin(), wr.end());
            std::printf("step %u: tenant %u launches%s:", s, e.t, e.keep ? " (keep caches)" : "");
            for (uint32_t b = 0; b < 2; ++b) {
                std::printf(" [b%u", b);
                for (auto& a : e.list[b]) std::printf(" %c%u", a.op == OP_WRITE ? 'w' : 'r', line_of(a.addr));
                std::printf("]");
            }
            std::printf("\n");

            vx_buffer_h lbuf[2];
            kernel_arg_t arg{};
            arg.step = s;
            for (uint32_t b = 0; b < 2; ++b) {
                arg.n[b] = e.list[b].size();
                CHECK(vx_buffer_create(dev, e.list[b].size() * sizeof(access_t) + 64, VX_MEM_READ, &lbuf[b]));
                CHECK(vx_buffer_address(lbuf[b], &arg.list[b]));
                CHECK(vx_enqueue_write(hq, lbuf[b], 0, e.list[b].data(), e.list[b].size() * sizeof(access_t), 0, nullptr, nullptr));
                arg.out[b] = e.out[b] = res_base + (uint64_t(s) * 2 + b) * 256;
            }
            CHECK(vx_queue_finish(hq, VX_TIMEOUT_INFINITE));

            vx_launch_info_t li{};
            li.struct_size = sizeof(li);
            li.kernel      = kern;
            li.args_host   = &arg;
            li.args_size   = sizeof(arg);
            li.ndim        = 1;
            li.grid_dim[0] = 2;
            li.block_dim[0]= 1;
            if (e.keep) li.flags |= VX_LAUNCH_FLAG_KEEP_CACHES;
            CHECK(vx_enqueue_launch(q[e.t], &li, 0, nullptr, nullptr));
            CHECK(vx_queue_finish(q[e.t], VX_TIMEOUT_INFINITE));
            ++launches;
            // The list buffers are not freed: a later allocation at the same
            // address could be served from a stale cached copy.
            events.push_back(e);
            if (!e.keep) {
                checkpoint();
                written_since.clear();
            }
        }
    }

    std::printf("LABELFUZZ seed=%u steps=%u launches=%u checkpoints=%u reads=%u writes=%u landed=%u dcr=%u violations=%u (reads %u, writes %u) spurious=%u%s\n",
                seed, steps, launches, checkpoints, nreads, nwrites, writes_landed, ndcr, violations, leak_reads, leak_writes, spurious,
                inconclusive ? " INCONCLUSIVE" : "");
    vx_kernel_release(kern);
    vx_module_release(mod);
    vx_buffer_release(res_buf);
    vx_buffer_release(fz_buf);
    vx_queue_release(hq);
    for (auto& x : q) vx_queue_release(x);
    vx_device_release(dev);
    if (violations) {
        std::cout << "FAILED!" << std::endl;
        return 1;
    }
    std::cout << "PASSED!" << std::endl;
    return 0;
}
