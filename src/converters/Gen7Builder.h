// Gen7Builder.h - GTAConverter
// Block builder with deferred pointers for the 2013 resources (Gen7).
// Shared by Gen7Writer.cpp and the writers of other formats.
#pragma once
#include <vector>
#include <string>
#include <cstring>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include "../Rsc7.h"
#include "PagePlan.h"

namespace gtac::gen8 {

inline size_t Align(size_t v, size_t a) { return (v + a - 1) / a * a; }

class Builder {
public:
    explicit Builder(bool bigEndian) : be(bigEndian) {}

    int New(bool gfx, size_t size, size_t align = 16) {
        Blk k; k.gfx = gfx; k.align = align; k.d.assign(size, 0);
        blks.push_back(std::move(k));
        return (int)blks.size() - 1;
    }
    size_t Size(int k) const { return blks[k].d.size(); }
    void Grow(int k, size_t size) { if (blks[k].d.size() < size) blks[k].d.resize(size, 0); }

    void U8(int k, size_t o, uint8_t v) { blks[k].d[o] = v; }
    void U16(int k, size_t o, uint16_t v) { Put(k, o, &v, 2, true); }
    void U32(int k, size_t o, uint32_t v) { Put(k, o, &v, 4, true); }
    void F32(int k, size_t o, float f) { uint32_t u; memcpy(&u, &f, 4); U32(k, o, u); }
    void RawLE16(int k, size_t o, uint16_t v) { Put(k, o, &v, 2, false); } // raw LE on both platforms
    void Raw(int k, size_t o, const uint8_t* p, size_t n) { memcpy(&blks[k].d[o], p, n); }
    // Pointer (logical value) to (target block, displacement).
    void P(int k, size_t o, int t, size_t to = 0, uint32_t orBits = 0) { fixes.push_back({k, o, t, to, orBits}); }

    // Distributes the blocks into the RSC7 pages: page sizes = base<<shift
    // x16 (max 1), x8 (3), x4 (15), x2 (63), x1 (127) and halves/quarters/eighths/
    // sixteenths (1 each). Algorithm: first-fit decreasing creating the
    // smallest page that contains the block; each shift is tried until
    // the flag limits are met. The root (first physical block)
    // stays at the start of the largest page, that is at offset 0.
    // The real pgBase block is 8 + 4*(physical + virtual pages) bytes (verified in real xdr/xdd/xbn/xft/
    // xpt/xld/xcd): it is enlarged until it converges.
    // virtBase != 0: different page base for the graphics block (PS3: 4096 physical / 5504 virtual).
    bool Layout(uint32_t base, uint32_t& flagsPhys, uint32_t& flagsVirt, std::string& err, uint32_t virtBase = 0) {
        vBase = virtBase;
        for (int it = 0; it < 16; it++) {
            if (!LayoutOnce(base, flagsPhys, flagsVirt, err)) return false;
            if (pageInfoBlk < 0) return true;
            size_t need = Align(8 + 4 * (physPageCount + virtPageCount), 16);
            if (Size(pageInfoBlk) >= need) return true;
            Grow(pageInfoBlk, need);
        }
        err = "pgBase does not converge"; return false;
    }
    bool LayoutOnce(uint32_t base, uint32_t& flagsPhys, uint32_t& flagsVirt, std::string& err) {
        for (int gfx = 0; gfx < 2; gfx++) {
            std::vector<int> ids;
            std::vector<PlanItem> items;
            for (int i = 0; i < (int)blks.size(); i++) if ((blks[i].gfx ? 1 : 0) == gfx) {
                ids.push_back(i);
                PlanItem it; it.size = blks[i].d.size(); it.align = blks[i].align; items.push_back(it);
            }
            uint32_t flag = 0; size_t total = 0, pc = 0;
            if (!ids.empty() && !PlanPageLayout(items, gfx == 0, flag, total, pc, err, (gfx && vBase) ? vBase : base)) {
                err = std::string("Could not distribute the ") + (gfx ? "virtual" : "physical") + " block into RSC7 pages.";
                return false;
            }
            if (getenv("GTAC_DEBUG_LAYOUT")) { size_t sm = 0; for (auto& it : items) sm += it.size; fprintf(stderr, "LAYOUT %s: items=%zu sum=%zu total=%zu pages=%zu flag=%08x\n", gfx ? "virt" : "phys", items.size(), sm, total, pc, flag); }
            for (size_t k = 0; k < ids.size(); k++) blks[ids[k]].addr = items[k].addr;
            (gfx ? virtPageCount : physPageCount) = ids.empty() ? 0 : pc;
            (gfx ? flagsVirt : flagsPhys) = flag;
            (gfx ? virtTotal : physTotal) = total;
        }
        return true;
    }

    void Emit(std::vector<uint8_t>& phys, std::vector<uint8_t>& virt) {
        phys.assign(physTotal, 0); virt.assign(virtTotal, 0);
        for (auto& k : blks) {
            auto& dst = k.gfx ? virt : phys;
            if (!k.d.empty()) memcpy(dst.data() + k.addr, k.d.data(), k.d.size());
        }
        if (pageInfoBlk >= 0) {
            uint8_t* pi = phys.data() + blks[pageInfoBlk].addr;
            pi[4] = (uint8_t)std::min<size_t>(255, physPageCount); pi[5] = (uint8_t)std::min<size_t>(255, virtPageCount);
        }
        for (auto& f : fixes) {
            const Blk& t = blks[f.tblk];
            uint32_t v = (t.gfx ? 0x60000000u : 0x50000000u) | (uint32_t)(t.addr + f.toff) | f.orBits;
            auto& dst = blks[f.blk].gfx ? virt : phys;
            uint8_t* p = dst.data() + blks[f.blk].addr + f.off;
            if (be) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
            else    { p[3] = v >> 24; p[2] = v >> 16; p[1] = v >> 8; p[0] = v; }
        }
    }

private:
    struct Blk { bool gfx = false; size_t align = 16; std::vector<uint8_t> d; size_t addr = 0; };
    struct Fix { int blk; size_t off; int tblk; size_t toff; uint32_t orBits; };

    void Put(int k, size_t o, const void* src, size_t n, bool swapIfBE) {
        uint8_t* dst = &blks[k].d[o];
        const uint8_t* s = (const uint8_t*)src;
        if (be && swapIfBE) for (size_t i = 0; i < n; i++) dst[i] = s[n - 1 - i];
        else memcpy(dst, s, n);
    }

    bool be;
    std::vector<Blk> blks;
    std::vector<Fix> fixes;
    size_t physTotal = 0, virtTotal = 0;
public:
    size_t lastPageCount = 0, physPageCount = 0, virtPageCount = 0;
    uint32_t vBase = 0;
    int pageInfoBlk = -1;   // pgBase block (+4 = physical pages, +5 = virtual, like the real ones)
};


} // namespace gtac::gen8
