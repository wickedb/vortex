// Copyright © 2019-2023
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0

// ============================================================================
// module.cpp
//
// Module = a loaded .vxbin (device-side image + parsed symbol table).
// Kernel = a named entry point inside a module, with its PC cached.
//
// .vxbin layout:
//   [min_vma   : 8 bytes LE]
//   [max_vma   : 8 bytes LE]
//   [binary bytes ...]                                     <- length = bin_sz
//   --- optional symbol-table footer ---
//   [string blob (variable, all symbol names back-to-back, NUL-separated)]
//   [entries: N × { name_off:4, name_len:2, _pad:2, pc:8 }  = 16 bytes each ]
//   [n_symbols : 4 bytes LE]
//   [magic     : 8 bytes 'VXSYMTAB']                       <- end of file
//
// Loader checks the last 8 bytes for the magic. If present, parses
// backward to recover the symbol table. If absent, falls back to a single
// "main" entry whose PC is min_vma.
// ============================================================================

#include "vortex2_internal.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <fstream>
#include <vector>

namespace vx {

// ----------------------------------------------------------------------------
// Module
// ----------------------------------------------------------------------------

Module::Module(Device* dev, Buffer* image, uint64_t base_addr)
    : device_(dev), image_(image), base_addr_(base_addr) {
    device_->retain();
    // image_ ref was already created by Buffer::reserve.
}

Module::~Module() {
    // Cached kernels hold a ref on this module; once we're being deleted,
    // they're already gone (release order ensures kernels drop us first).
    if (args_image_) args_image_->release();
    if (image_) image_->release();
    if (device_) device_->release();
}

vx_result_t Module::load_file(Device* dev, const char* path, Module** out) {
    if (!dev || !path || !out) return VX_ERR_INVALID_VALUE;
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return VX_ERR_INVALID_VALUE;
    ifs.seekg(0, ifs.end);
    auto file_sz = (size_t)ifs.tellg();
    ifs.seekg(0, ifs.beg);
    if (file_sz < 16) return VX_ERR_INVALID_VALUE;

    std::vector<uint8_t> all(file_sz);
    ifs.read(reinterpret_cast<char*>(all.data()), file_sz);
    if (!ifs) return VX_ERR_INVALID_VALUE;
    return load_bytes(dev, all.data(), all.size(), out);
}

namespace {

// A parsed .vxbin: header, payload and the symbol-table footer's extent.
struct Vxbin {
    uint64_t       min_vma = 0, max_vma = 0, rt_sz = 0, bin_sz = 0;
    const uint8_t* bin = nullptr;
    uint32_t       n_syms = 0;
    bool           has_footer = false;
};

vx_result_t parse_vxbin(const void* bytes_, size_t size, Vxbin* v) {
    if (!bytes_ || size < 16) return VX_ERR_INVALID_VALUE;
    auto* bytes = static_cast<const uint8_t*>(bytes_);

    v->min_vma = *reinterpret_cast<const uint64_t*>(bytes + 0);
    v->max_vma = *reinterpret_cast<const uint64_t*>(bytes + 8);
    if (v->max_vma <= v->min_vma) return VX_ERR_INVALID_VALUE;
    v->rt_sz = v->max_vma - v->min_vma;

    // Sniff for the symbol footer. It lives at the END of the file; the bin
    // proper is everything between the 16-byte header and (start-of-footer).
    static const char kFooterMagic[8] = {'V','X','S','Y','M','T','A','B'};
    size_t footer_total = 0;
    v->n_syms = 0;
    v->has_footer = false;
    if (size >= 16 + 12 &&
        std::memcmp(bytes + size - 8, kFooterMagic, 8) == 0) {
        uint32_t n_syms = *reinterpret_cast<const uint32_t*>(bytes + size - 12);
        const size_t entries_sz = size_t(n_syms) * 16;
        if (size >= 16 + 12 + entries_sz) {
            footer_total = 12 + entries_sz;
            // String blob sits between the bin and the entries; we figure
            // its size out from the entries' (name_off, name_len) pairs.
            const uint8_t* entries_start = bytes + size - 12 - entries_sz;
            size_t max_end_off = 0;
            for (uint32_t i = 0; i < n_syms; ++i) {
                const uint8_t* e = entries_start + size_t(i) * 16;
                const uint32_t name_off = *reinterpret_cast<const uint32_t*>(e + 0);
                const uint16_t name_len = *reinterpret_cast<const uint16_t*>(e + 4);
                const size_t end_off = size_t(name_off) + name_len;
                if (end_off > max_end_off) max_end_off = end_off;
            }
            footer_total += max_end_off;   // string blob included
            if (footer_total <= size - 16) {
                v->has_footer = true;
                v->n_syms = n_syms;
            } else {
                footer_total = 0;
            }
        }
    }

    v->bin_sz = size - 16 - footer_total;
    if (v->bin_sz > v->rt_sz) return VX_ERR_INVALID_VALUE;
    v->bin = bytes + 16;
    return VX_SUCCESS;
}

// Stage one claim through the calling thread's CP queue and commit it: the
// granules [base, base+size) owned by {owner} alone with `perms`, no grant.
// Every staging register is written, since staging persists per issuer.
vx_result_t claim_sole(Device* dev, uint64_t base, uint64_t size,
                       uint32_t owner, uint32_t perms) {
    const uint32_t regs[][2] = {
        { VX_DCR_CHECKER_BUF_BASE,     (uint32_t)base },
        { VX_DCR_CHECKER_BUF_SIZE,     (uint32_t)size },
        { VX_DCR_CHECKER_BUF_OWNER,    owner },
        { VX_DCR_CHECKER_BUF_PERMS,    perms },
        { VX_DCR_CHECKER_BUF_SHARED,   0 },
        { VX_DCR_CHECKER_BUF_GRANTEE,  0 },
        { VX_DCR_CHECKER_BUF_JOINT,    0 },
        { VX_DCR_CHECKER_BUF_CONFINED, 0 },
        { VX_DCR_CHECKER_BUF_EPOCH,    0xFFFFFFFFu },
        { VX_DCR_CHECKER_BUF_COMMIT,   1 },
    };
    for (const auto& w : regs) {
        auto r = dev->cp_submit_dcr_write(w[0], w[1]);
        if (r != VX_SUCCESS) return r;
    }
    return VX_SUCCESS;
}

constexpr uint32_t CLAIM_R = 0x1, CLAIM_W = 0x2, CLAIM_X = 0x4;

} // namespace

void Module::set_symbols(const uint8_t* bytes, size_t size, uint64_t bin_sz,
                         uint32_t n_syms, bool has_footer) {
    if (has_footer) {
        const uint8_t* entries_start = bytes + size - 12 - size_t(n_syms) * 16;
        const uint8_t* strings_start = bytes + 16 + bin_sz;
        for (uint32_t i = 0; i < n_syms; ++i) {
            const uint8_t* e = entries_start + size_t(i) * 16;
            const uint32_t name_off = *reinterpret_cast<const uint32_t*>(e + 0);
            const uint16_t name_len = *reinterpret_cast<const uint16_t*>(e + 4);
            const uint64_t pc       = *reinterpret_cast<const uint64_t*>(e + 8);
            symbols_.push_back({
                std::string(reinterpret_cast<const char*>(strings_start + name_off),
                            name_len),
                pc
            });
        }
        // A single-kernel vxbin (the regression tests) carries exactly one
        // entry stub. Expose "main" @ base too — the same launch entry
        // used for stub-less single-entry images — so callers using the
        // conventional entry name resolve it whether or not the compiler
        // emitted a per-kernel entry stub. Multi-kernel images keep their
        // explicit names.
        if (symbols_.size() == 1 && symbols_[0].name != "main") {
            symbols_.push_back({"main", base_addr_});
        }
    } else {
        symbols_.push_back({"main", base_addr_});
    }
}

vx_result_t Module::load_bytes(Device* dev, const void* bytes_, size_t size,
                               Module** out) {
    if (!dev || !bytes_ || size < 16 || !out) return VX_ERR_INVALID_VALUE;
    auto* bytes = static_cast<const uint8_t*>(bytes_);
    Vxbin v;
    auto r = parse_vxbin(bytes, size, &v);
    if (r != VX_SUCCESS) return r;

    // Reserve the image's VMA range on the device.
    Buffer* image = nullptr;
    r = Buffer::reserve(dev, v.min_vma, v.rt_sz, 0, &image);
    if (r != VX_SUCCESS) return r;

    // .text/.rodata read-only, .bss read-write.
    r = image->access(0, v.bin_sz, VX_MEM_READ);
    if (r != VX_SUCCESS) { image->release(); return r; }
    if (v.rt_sz > v.bin_sz) {
        r = image->access(v.bin_sz, v.rt_sz - v.bin_sz, VX_MEM_READ_WRITE);
        if (r != VX_SUCCESS) { image->release(); return r; }
    }

    two_tenant::As loader(two_tenant::mode() > two_tenant::SINGLE
                          ? two_tenant::TENANT_B : Device::cp_thread_queue());
    // Synchronously upload the binary payload + zero the BSS region.
    // Routed via dev_write (the CP's DMA on a CP-only-DMA backend); still
    // synchronous, so Module stays a pure synchronous primitive — the
    // caller doesn't need a queue handy to load a module.
    const bool split = two_tenant::mode() != two_tenant::OFF;
    uint64_t bss = v.min_vma + v.bin_sz;
    if (split) bss = two_tenant::claim_image(dev, v.min_vma, v.rt_sz);
    r = dev->dev_write(v.min_vma, v.bin, v.bin_sz);
    if (r != VX_SUCCESS) { image->release(); return r; }
    if (v.max_vma > bss) {
        std::vector<uint8_t> zeros(v.max_vma - bss, 0);
        r = dev->dev_write(bss, zeros.data(), zeros.size());
        if (r != VX_SUCCESS) { image->release(); return r; }
    }
    if (split) two_tenant::image_loaded(dev, v.min_vma);

    // Build the Module. Symbol table comes from the footer if present;
    // otherwise we fall back to a single "main" entry at min_vma.
    Module* m = new Module(dev, image, v.min_vma);
    m->set_symbols(bytes, size, v.bin_sz, v.n_syms, v.has_footer);
    *out = m;
    return VX_SUCCESS;
}

vx_result_t Module::load_bytes_on_queue(Queue* q, const void* bytes_,
                                        size_t size, Module** out) {
    if (!q || !bytes_ || size < 16 || !out) return VX_ERR_INVALID_VALUE;
    auto* bytes = static_cast<const uint8_t*>(bytes_);
    Device* dev = q->device();
    Vxbin v;
    auto r = parse_vxbin(bytes, size, &v);
    if (r != VX_SUCCESS) return r;

    // The slot: the image's own granule (it is linked there) for code, and
    // the next granule for argument blocks. Claims are 32-bit (the DCR data
    // bus), and a code granule is R|X once loaded, so the image may have no
    // writable part (.bss); .data cannot be told apart in a .vxbin, so a
    // kernel with initialised globals has its global writes refused.
    const uint64_t G = uint64_t(1) << VX_CFG_CHECKER_BUF_LOG2;
    if ((v.min_vma & (G - 1)) != 0 || v.rt_sz > G) {
        std::fprintf(stderr, "[VXDRV] module slot: image [0x%llx, 0x%llx) must "
                     "start at a %llu-byte granule and fit in it\n",
                     (unsigned long long)v.min_vma, (unsigned long long)v.max_vma,
                     (unsigned long long)G);
        return VX_ERR_INVALID_VALUE;
    }
    if (v.rt_sz > v.bin_sz) {
        std::fprintf(stderr, "[VXDRV] module slot: image has a writable .bss; "
                     "a code slot is read and fetch only\n");
        return VX_ERR_NOT_SUPPORTED;
    }
    if (v.min_vma + 2 * G > 0x100000000ull) return VX_ERR_INVALID_VALUE;

    Buffer* code = nullptr;
    Buffer* args = nullptr;
    r = Buffer::reserve(dev, v.min_vma, G, 0, &code);
    if (r != VX_SUCCESS) return r;
    r = Buffer::reserve(dev, v.min_vma + G, G, 0, &args);
    if (r != VX_SUCCESS) { code->release(); return r; }

    const uint32_t owner = q->hw_queue();
    const uint64_t base  = v.min_vma;
    r = q->run_sync([&]() -> vx_result_t {
        auto rr = claim_sole(dev, base, G, owner, CLAIM_R | CLAIM_W);
        if (rr != VX_SUCCESS) return rr;
        rr = dev->dev_write(base, v.bin, v.bin_sz);
        if (rr != VX_SUCCESS) return rr;
        // Read the image back as the owner. A refused claim (the granule
        // is another tenant's) refuses the upload or poisons the read.
        std::vector<uint8_t> back(v.bin_sz);
        rr = dev->dev_read(back.data(), base, v.bin_sz);
        if (rr != VX_SUCCESS) return rr;
        if (std::memcmp(back.data(), v.bin, v.bin_sz) != 0) {
            std::fprintf(stderr, "[VXDRV] module slot: image at 0x%llx did not "
                         "land for queue %u (granule claimed by another tenant?)\n",
                         (unsigned long long)base, owner);
            return VX_ERR_INVALID_VALUE;
        }
        // Re-grant (S4: sole owner, owner set unchanged): no longer writable.
        rr = claim_sole(dev, base, G, owner, CLAIM_R | CLAIM_X);
        if (rr != VX_SUCCESS) return rr;
        return claim_sole(dev, base + G, G, owner, CLAIM_R | CLAIM_W);
    });
    if (r != VX_SUCCESS) { args->release(); code->release(); return r; }

    Module* m = new Module(dev, code, v.min_vma);
    m->slotted_     = true;
    m->owner_queue_ = owner;
    m->args_image_  = args;
    m->args_base_   = v.min_vma + G;
    m->set_symbols(bytes, size, v.bin_sz, v.n_syms, v.has_footer);
    *out = m;
    return VX_SUCCESS;
}

vx_result_t Module::args_acquire(uint64_t size, uint64_t* addr) {
    constexpr uint64_t SLOT = 4096;   // = Device::ARGS_SLOT_SIZE
    const uint64_t G = uint64_t(1) << VX_CFG_CHECKER_BUF_LOG2;
    if (!addr) return VX_ERR_INVALID_VALUE;
    if (size > SLOT) return VX_ERR_NOT_SUPPORTED;
    std::lock_guard<std::mutex> g(args_mu_);
    const uint64_t now = device_->flush_count();
    for (size_t i = args_free_.size(); i-- > 0;) {
        if (args_free_[i].ready_at <= now) {
            *addr = args_free_[i].addr;
            args_free_.erase(args_free_.begin() + i);
            return VX_SUCCESS;
        }
    }
    if (args_next_ + SLOT > G) return VX_ERR_OUT_OF_DEVICE_MEMORY;
    *addr = args_base_ + args_next_;
    args_next_ += SLOT;
    return VX_SUCCESS;
}

void Module::args_release(uint64_t addr, bool cached) {
    std::lock_guard<std::mutex> g(args_mu_);
    args_free_.push_back({addr, cached ? device_->flush_count() + 1 : 0});
}

vx_result_t Module::get_kernel(const char* name, Kernel** out) {
    if (!name || !out) return VX_ERR_INVALID_VALUE;
    std::lock_guard<std::mutex> g(kcache_mu_);
    auto it = kernel_cache_.find(name);
    if (it != kernel_cache_.end()) {
        it->second->retain();
        *out = it->second;
        return VX_SUCCESS;
    }
    for (const auto& s : symbols_) {
        if (s.name == name) {
            Kernel* k = nullptr;
            auto r = Kernel::create(this, s.pc, &k);
            if (r != VX_SUCCESS) return r;
            // Cache holds a non-owning reference — Kernel's destructor
            // removes itself from the cache.
            kernel_cache_[name] = k;
            // The kernel was created with refcount=1; return that ref to
            // the caller. The cache's "reference" is a raw pointer only.
            *out = k;
            return VX_SUCCESS;
        }
    }
    return VX_ERR_INVALID_VALUE;
}

// ----------------------------------------------------------------------------
// Kernel
// ----------------------------------------------------------------------------

Kernel::Kernel(Module* mod, uint64_t pc)
    : module_(mod), pc_(pc) {
    module_->retain();
}

Kernel::~Kernel() {
    // Best-effort removal from the module's cache (in case some lookup
    // raced; the cache holds a weak ref so it's safe to leave a dangling
    // entry briefly, but cleaning up keeps the map size bounded over
    // many create/release cycles of the same kernel name).
    if (module_) {
        std::lock_guard<std::mutex> g(module_->kcache_mu_);
        for (auto it = module_->kernel_cache_.begin();
             it != module_->kernel_cache_.end(); ++it) {
            if (it->second == this) {
                module_->kernel_cache_.erase(it);
                break;
            }
        }
        module_->release();
    }
}

vx_result_t Kernel::create(Module* mod, uint64_t pc, Kernel** out) {
    if (!mod || !out) return VX_ERR_INVALID_VALUE;
    *out = new Kernel(mod, pc);
    return VX_SUCCESS;
}

vx_result_t Kernel::get_max_block_size(uint32_t* x, uint32_t* y, uint32_t* z) {
    if (!x || !y || !z) return VX_ERR_INVALID_VALUE;
    // Default block size: full warp width × num_warps × 1.
    uint64_t nt = 0, nw = 0;
    auto* dev = module_->device();
    auto r = dev->query_caps(VX_CAPS_NUM_THREADS, &nt);
    if (r != VX_SUCCESS) return r;
    r = dev->query_caps(VX_CAPS_NUM_WARPS, &nw);
    if (r != VX_SUCCESS) return r;
    *x = (uint32_t)nt;
    *y = (uint32_t)nw;
    *z = 1;
    return VX_SUCCESS;
}

} // namespace vx

// ============================================================================
// C entry points
// ============================================================================

using namespace vx;

extern "C" vx_result_t vx_module_load_file(vx_device_h dev, const char* path,
                                           vx_module_h* out) {
    VX_C_ENTRY_TRY
    if (!dev || !path || !out) return VX_ERR_INVALID_VALUE;
    Module* m = nullptr;
    auto r = Module::load_file(to_device(dev), path, &m);
    if (r != VX_SUCCESS) return r;
    *out = to_handle(m);
    return VX_SUCCESS;
    VX_C_ENTRY_CATCH
}

extern "C" vx_result_t vx_module_load_bytes(vx_device_h dev, const void* bytes,
                                            size_t size, vx_module_h* out) {
    VX_C_ENTRY_TRY
    if (!dev || !bytes || !out) return VX_ERR_INVALID_VALUE;
    Module* m = nullptr;
    auto r = Module::load_bytes(to_device(dev), bytes, size, &m);
    if (r != VX_SUCCESS) return r;
    *out = to_handle(m);
    return VX_SUCCESS;
    VX_C_ENTRY_CATCH
}

extern "C" vx_result_t vx_module_load_file_on_queue(vx_queue_h q,
                                                    const char* path,
                                                    vx_module_h* out) {
    VX_C_ENTRY_TRY
    if (!q || !path || !out) return VX_ERR_INVALID_VALUE;
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return VX_ERR_INVALID_VALUE;
    std::vector<uint8_t> all((std::istreambuf_iterator<char>(ifs)),
                             std::istreambuf_iterator<char>());
    Module* m = nullptr;
    auto r = Module::load_bytes_on_queue(to_queue(q), all.data(), all.size(), &m);
    if (r != VX_SUCCESS) return r;
    *out = to_handle(m);
    return VX_SUCCESS;
    VX_C_ENTRY_CATCH
}

extern "C" vx_result_t vx_module_retain(vx_module_h mod) {
    if (!mod) return VX_ERR_INVALID_HANDLE;
    to_module(mod)->retain();
    return VX_SUCCESS;
}

extern "C" vx_result_t vx_module_release(vx_module_h mod) {
    if (!mod) return VX_ERR_INVALID_HANDLE;
    to_module(mod)->release();
    return VX_SUCCESS;
}

extern "C" vx_result_t vx_module_get_kernel(vx_module_h mod, const char* name,
                                            vx_kernel_h* out) {
    VX_C_ENTRY_TRY
    if (!mod || !name || !out) return VX_ERR_INVALID_VALUE;
    Kernel* k = nullptr;
    auto r = to_module(mod)->get_kernel(name, &k);
    if (r != VX_SUCCESS) return r;
    *out = to_handle(k);
    return VX_SUCCESS;
    VX_C_ENTRY_CATCH
}

extern "C" vx_result_t vx_kernel_address(vx_kernel_h k, uint64_t* out_addr) {
    if (!k || !out_addr) return VX_ERR_INVALID_VALUE;
    // The kernel's device function-entry PC (== VX_CSR_CTA_ENTRY at launch).
    // Used by the graphics RASTER fragment-dispatch descriptor (frag_entry).
    *out_addr = to_kernel(k)->pc();
    return VX_SUCCESS;
}

extern "C" vx_result_t vx_kernel_retain(vx_kernel_h k) {
    if (!k) return VX_ERR_INVALID_HANDLE;
    to_kernel(k)->retain();
    return VX_SUCCESS;
}

extern "C" vx_result_t vx_kernel_release(vx_kernel_h k) {
    if (!k) return VX_ERR_INVALID_HANDLE;
    to_kernel(k)->release();
    return VX_SUCCESS;
}

extern "C" vx_result_t vx_kernel_get_max_block_size(vx_kernel_h k,
                                                    uint32_t* x, uint32_t* y,
                                                    uint32_t* z) {
    if (!k) return VX_ERR_INVALID_HANDLE;
    return to_kernel(k)->get_max_block_size(x, y, z);
}
