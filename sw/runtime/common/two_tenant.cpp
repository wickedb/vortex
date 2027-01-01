// Two-tenant mode: VX_CHECKER_TWO_TENANT=<mode>.
//
// Runs an unmodified single-queue program (the OpenCL kernels) as two tenants.
// A, the data owner, is tenant 0: every upload and download is its own. B, the
// kernel owner, is tenant 1: it loads the code and launches. Neither the
// program nor its kernels change; the setup calls below are all there is.
//
//   input   (a buffer the program declares read-only): A claims it and grants
//           B a confined read.
//   others  B claims them jointly with A, so B's kernel, tainted with A, may
//           write them and B alone cannot download them.
//   stacks  B claims them jointly with A, for the same reason.
//   code, kernel arguments: B's alone; the code is read and fetch only.
//   kernel globals (.bss): joint. PoCL's wrapper stores the launch's offsets in
//           globals for every work-group, which a tainted kernel may not do in
//           memory B owns alone. sw/kernel/scripts/link32_bss_granule.ld gives
//           .bss a granule of its own.
//   download: B leaves the buffer, then A reads it.
//
// A claim never changes an owner set, so a buffer B has left cannot become
// joint again in place. If a later launch uses it, it moves to fresh granules:
// B claims them jointly, A uploads the bytes it read, and the address in the
// kernel's argument block is replaced.
//
// Modes: 1 = the same placement, one tenant (the cost reference). 2 = as above.
// 3 = as 2, but buffers the program declares write-only are B's alone: the
// control, in which the tainted kernel's writes to them must be refused.
//
// Every buffer gets granules of its own. Evaluation only: read-back of part of
// a buffer leaves the whole buffer, and granules are never reused.

#include "vortex2_internal.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <vector>

namespace vx {
namespace two_tenant {

namespace {

constexpr uint64_t G = uint64_t(1) << VX_CFG_CHECKER_BUF_LOG2;
constexpr uint64_t FIRST = 0x10000000ull, LIMIT = 0x70000000ull;
constexpr uint32_t R = VX_CHECKER_PERM_R, W = VX_CHECKER_PERM_W, X = VX_CHECKER_PERM_X;
constexpr uint32_t POISON = 0xDDDDDDDDu;

enum class Role { GRANTED, JOINT, RELEASED, SOLE_B };

std::recursive_mutex mu;
std::map<Buffer*, Role> live;
std::map<uint64_t, Buffer*> moved_from;   // earlier addresses, for launches queued before the move
std::set<uint64_t> bss_claimed;
uint64_t next_granule = FIRST, args_base = 0, args_next = 0;
bool started = false;

struct Stats {
    unsigned granted = 0, joint = 0, sole_b = 0, leaves = 0, moves = 0, launches = 0, probes = 0;
    uint64_t moved_bytes = 0, probed_words = 0, poisoned_words = 0;
    ~Stats() {
        if (mode() == OFF) return;
        std::fprintf(stderr, "TWO_TENANT: mode=%d granted=%u joint=%u sole_b=%u leaves=%u moves=%u "
                     "moved_bytes=%llu launches=%u probes=%u probed_words=%llu poisoned_words=%llu\n",
                     (int)mode(), granted, joint, sole_b, leaves, moves, (unsigned long long)moved_bytes,
                     launches, probes, (unsigned long long)probed_words, (unsigned long long)poisoned_words);
    }
} stats;

bool probing() {
    static const bool p = std::getenv("VX_CHECKER_TWO_TENANT_PROBE") != nullptr;
    return p;
}

uint64_t granules(uint64_t size) { return (size + G - 1) & ~(G - 1); }

// One claim, as the calling thread's tenant. Every staged register is written.
vx_result_t claim(Device* dev, uint64_t addr, uint64_t size, uint32_t owner,
                  uint32_t perms, uint32_t joint, uint32_t grant) {
    const uint32_t regs[][2] = {
        { VX_DCR_CHECKER_BUF_BASE,     (uint32_t)addr },
        { VX_DCR_CHECKER_BUF_SIZE,     (uint32_t)size },
        { VX_DCR_CHECKER_BUF_OWNER,    owner },
        { VX_DCR_CHECKER_BUF_PERMS,    perms },
        { VX_DCR_CHECKER_BUF_SHARED,   grant },
        { VX_DCR_CHECKER_BUF_GRANTEE,  grant ? TENANT_B : 0u },
        { VX_DCR_CHECKER_BUF_EPOCH,    grant ? 0u : VX_CHECKER_GRANT_NO_EXPIRY },
        { VX_DCR_CHECKER_BUF_JOINT,    joint },
        { VX_DCR_CHECKER_BUF_CONFINED, grant ? 1u : 0u },
        { VX_DCR_CHECKER_BUF_COMMIT,   1 },
    };
    for (const auto& w : regs) {
        auto r = dev->cp_submit_dcr_write(w[0], w[1]);
        if (r != VX_SUCCESS) {
            std::fprintf(stderr, "TWO_TENANT: claim 0x%llx +%llu by %u FAILED (%d)\n",
                         (unsigned long long)addr, (unsigned long long)size, owner, (int)r);
            return r;
        }
    }
    return VX_SUCCESS;
}

void start(Device* dev) {
    if (started) return;
    started = true;
    if (mode() == SINGLE) return;
    if (dev->cp_queue_open(TENANT_B) != VX_SUCCESS)
        std::fprintf(stderr, "TWO_TENANT: queue 1 FAILED to open\n");
    As b(TENANT_B);
    claim(dev, (VX_MEM_STACK_BASE_ADDR - 1) & ~(G - 1), G, TENANT_B, R | W, 1u << TENANT_A, 0);
}

// Tenant t downloads `b`, which must come back as poison.
void probe(Buffer* b, uint32_t t) {
    std::vector<uint32_t> w(b->size() / 4);
    if (w.empty()) return;
    As as(t);
    if (b->device()->dev_read(w.data(), b->dev_address(), w.size() * 4) != VX_SUCCESS)
        std::fprintf(stderr, "TWO_TENANT: probe read FAILED\n");
    uint64_t p = 0;
    for (uint32_t v : w) p += (v == POISON);
    ++stats.probes;
    stats.probed_words += w.size();
    stats.poisoned_words += p;
}

} // namespace

Mode mode() {
    static const Mode m = [] {
        const char* s = std::getenv("VX_CHECKER_TWO_TENANT");
        return (Mode)(s ? std::atoi(s) : 0);
    }();
    return m;
}

bool place(Device* dev, uint64_t size, uint64_t* addr) {
    if (mode() == OFF) return false;
    std::lock_guard<std::recursive_mutex> g(mu);
    const uint64_t n = granules(size);
    if (next_granule + n > LIMIT || dev->mem_reserve(next_granule, size, 0) != VX_SUCCESS) {
        std::fprintf(stderr, "TWO_TENANT: placement FAILED\n");
        std::abort();
    }
    *addr = next_granule;
    next_granule += n;
    return true;
}

bool args_slot(Device* dev, uint64_t size, uint64_t* addr) {
    if (mode() == OFF) return false;
    std::lock_guard<std::recursive_mutex> g(mu);
    start(dev);
    size = (size + 4095) & ~uint64_t(4095);
    if (args_base == 0) {
        place(dev, G, &args_base);
        const uint32_t t = mode() == SINGLE ? TENANT_A : TENANT_B;
        As as(t);
        claim(dev, args_base, G, t, R | W, 0, 0);
    }
    if (args_next + size > G) return false;
    *addr = args_base + args_next;
    args_next += size;
    return true;
}

void claim_buffer(Buffer* b) {
    std::lock_guard<std::recursive_mutex> g(mu);
    Device* dev = b->device();
    start(dev);
    std::fprintf(stderr, "TWO_TENANT: buffer 0x%llx size=%llu flags=0x%x\n",
                 (unsigned long long)b->dev_address(), (unsigned long long)b->size(), b->flags());
    const uint32_t rw = b->flags() & (VX_MEM_READ | VX_MEM_WRITE);
    if (mode() == SINGLE) {
        claim(dev, b->dev_address(), b->size(), TENANT_A, R | W, 0, 0);
    } else if (rw == VX_MEM_READ) {
        As a(TENANT_A);
        claim(dev, b->dev_address(), b->size(), TENANT_A, R | W, 0, R);
        live[b] = Role::GRANTED;
        ++stats.granted;
    } else if (rw == VX_MEM_WRITE && mode() == SOLE_OUTPUT) {
        As t(TENANT_B);
        claim(dev, b->dev_address(), b->size(), TENANT_B, R | W, 0, 0);
        live[b] = Role::SOLE_B;
        ++stats.sole_b;
    } else {
        As t(TENANT_B);
        claim(dev, b->dev_address(), b->size(), TENANT_B, R | W, 1u << TENANT_A, 0);
        live[b] = Role::JOINT;
        ++stats.joint;
    }
}

uint64_t claim_image(Device* dev, uint64_t addr, uint64_t size) {
    std::lock_guard<std::recursive_mutex> g(mu);
    start(dev);
    const uint32_t t = mode() == SINGLE ? TENANT_A : TENANT_B;
    As as(t);
    claim(dev, addr, G, t, R | W, 0, 0);
    if (size <= G) {
        std::fprintf(stderr, "TWO_TENANT: image has no .bss granule, layout FAILED\n");
        return addr + size;
    }
    if (bss_claimed.insert(addr + G).second)
        claim(dev, addr + G, size - G, t, R | W, t == TENANT_B ? 1u << TENANT_A : 0, 0);
    return addr + G;
}

void image_loaded(Device* dev, uint64_t addr) {
    std::lock_guard<std::recursive_mutex> g(mu);
    const uint32_t t = mode() == SINGLE ? TENANT_A : TENANT_B;
    As as(t);
    claim(dev, addr, G, t, R | X, 0, 0);
}

void forget(Buffer* b) {
    if (mode() == OFF) return;
    std::lock_guard<std::recursive_mutex> g(mu);
    live.erase(b);
    for (auto it = moved_from.begin(); it != moved_from.end();)
        it = it->second == b ? moved_from.erase(it) : std::next(it);
}

// A download by A. `b` may be joint: B leaves it first.
vx_result_t read(Buffer* b, uint64_t off, void* host, uint64_t size) {
    Device* dev = b->device();
    std::lock_guard<std::recursive_mutex> g(mu);
    auto it = live.find(b);
    if (mode() <= SINGLE || it == live.end())
        return dev->dev_read(host, b->dev_address() + off, size);
    if (probing())
        for (auto& e : live)
            if (e.second == Role::GRANTED) probe(e.first, TENANT_B);
    if (it->second == Role::SOLE_B) {       // the control: only B can look
        As t(TENANT_B);
        return dev->dev_read(host, b->dev_address() + off, size);
    }
    if (it->second == Role::JOINT) {
        if (probing()) { probe(b, TENANT_A); probe(b, TENANT_B); }
        As t(TENANT_B);
        const uint32_t regs[][2] = {
            { VX_DCR_CHECKER_BUF_BASE,  (uint32_t)b->dev_address() },
            { VX_DCR_CHECKER_BUF_SIZE,  (uint32_t)b->size() },
            { VX_DCR_CHECKER_BUF_LEAVE, TENANT_B },
        };
        for (const auto& w : regs) {
            auto r = dev->cp_submit_dcr_write(w[0], w[1]);
            if (r != VX_SUCCESS) { std::fprintf(stderr, "TWO_TENANT: leave FAILED\n"); return r; }
        }
        it->second = Role::RELEASED;
        ++stats.leaves;
    }
    As a(TENANT_A);
    return dev->dev_read(host, b->dev_address() + off, size);
}

// Moves every released buffer that `args` names to fresh joint granules.
vx_result_t before_launch(Device* dev, std::vector<uint8_t>& args) {
    if (mode() == OFF) return VX_SUCCESS;
    std::lock_guard<std::recursive_mutex> g(mu);
    ++stats.launches;
    for (auto& m : moved_from)
        for (size_t i = 0; i + 4 <= args.size(); i += 4) {
            uint32_t v;
            std::memcpy(&v, &args[i], 4);
            if (v < m.first || v >= m.first + m.second->size()) continue;
            v = uint32_t(v - m.first + m.second->dev_address());
            std::memcpy(&args[i], &v, 4);
        }
    for (auto& e : live) {
        if (e.second != Role::RELEASED) continue;
        Buffer* b = e.first;
        const uint64_t lo = b->dev_address(), hi = lo + b->size();
        std::vector<size_t> at;
        for (size_t i = 0; i + 4 <= args.size(); i += 4) {
            uint32_t v;
            std::memcpy(&v, &args[i], 4);
            if (v >= lo && v < hi) at.push_back(i);
        }
        if (at.empty()) continue;
        std::vector<uint8_t> bytes(b->size());
        uint64_t to = 0;
        place(dev, b->size(), &to);
        As a(TENANT_A);
        auto r = dev->dev_read(bytes.data(), lo, b->size());
        if (r == VX_SUCCESS) {
            As t(TENANT_B);
            r = claim(dev, to, b->size(), TENANT_B, R | W, 1u << TENANT_A, 0);
        }
        if (r == VX_SUCCESS) r = dev->dev_write(to, bytes.data(), b->size());
        if (r != VX_SUCCESS) return r;
        for (size_t i : at) {
            uint32_t v;
            std::memcpy(&v, &args[i], 4);
            v = uint32_t(v - lo + to);
            std::memcpy(&args[i], &v, 4);
        }
        moved_from[lo] = b;
        b->relocate(to);
        e.second = Role::JOINT;
        ++stats.moves;
        stats.moved_bytes += b->size();
    }
    return VX_SUCCESS;
}

As::As(uint32_t t) : prev(Device::cp_thread_queue()) { Device::cp_bind_thread_queue(t); }
As::~As() { Device::cp_bind_thread_queue(prev); }

} // namespace two_tenant
} // namespace vx
