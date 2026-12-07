// PagePlan.h - GTAConverter
//
// RSC7 page planner shared by the Gen7 and Gen8 writers.
// The flags format (bits 0-3 shift, 4 = x16, 5-6 = x8, 7-10 = x4, 11-16 = x2,
// 17-23 = x1, 24-27 = 1/2..1/16) is IDENTICAL in Gen7 (base 0x2000) and Gen8 (base
// 0x200 with sizes x1..x256): both describe exactly the same set of
// page sizes (verified numerically). No structure must cross
// a page boundary: the game resolves pointers per page.
//
// As in the real files (Rockstar), fractional pages (1/2..1/16 of the base)
// are NEVER used: the minimum page is the base (0x2000 << shift).
//
// Algorithm: first-fit decreasing; each (shift, maximum page type) is tried
// and the one with the smallest total size is chosen. In the physical blocks the root (index 0)
// stays at the start of the largest page, that is at offset 0.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <string>
#include <algorithm>
#include <cstdint>
#include <cstddef>
#include "../Rsc7.h"

namespace gtac::gen8 {

struct PlanItem {
    size_t size = 0;
    size_t align = 16;
    size_t addr = 0;     // output
};

namespace plan_detail {

inline size_t AlignUp(size_t v, size_t a) { return (v + a - 1) / a * a; }

struct Page { uint32_t size; size_t cur = 0; int type; std::vector<int> blocks; std::vector<size_t> offs; };

inline bool PlanPages(std::vector<PlanItem>& items, uint32_t base, uint32_t shift, bool rootFirst, int capType,
                      uint32_t& flagOut, size_t& totalOut, size_t& pageCountOut) {
    const uint32_t nb = base << shift;
    // types: 0:x16 1:x8 2:x4 3:x2 4:x1 5:1/2 6:1/4 7:1/8 8:1/16
    const uint32_t tsize[9] = { nb * 16, nb * 8, nb * 4, nb * 2, nb, nb / 2, nb / 4, nb / 8, nb / 16 };
    const int tmax[9] = { 1, 3, 15, 63, 127, 1, 1, 1, 1 };
    int used[9] = { 0 };
    std::vector<Page> pages;
    std::vector<int> order;
    for (int i = 0; i < (int)items.size(); i++) order.push_back(i);
    size_t firstCount = rootFirst ? 1 : 0;
    std::stable_sort(order.begin() + firstCount, order.end(), [&](int a, int b) { return items[a].size > items[b].size; });
    size_t biggest = 0;
    for (auto& it : items) biggest = std::max(biggest, it.size);
    int minType = capType;
    auto smallestType = [&](size_t need) {
        for (int t = 4; t >= minType; t--) if (tsize[t] >= need && used[t] < tmax[t]) return t;
        return -1;
    };
    for (size_t n = 0; n < order.size(); n++) {
        const PlanItem& b = items[order[n]];
        bool placed = false;
        if (!(rootFirst && n == 0)) {
            for (auto& pg : pages) {
                size_t a = AlignUp(pg.cur, b.align);
                if (a + b.size <= pg.size) { pg.offs.push_back(a); pg.blocks.push_back(order[n]); pg.cur = a + b.size; placed = true; break; }
            }
        }
        if (placed) continue;
        size_t need = std::max<size_t>(AlignUp(b.size, b.align), 1);
        if (rootFirst && n == 0) need = std::max(need, biggest);
        int t = (rootFirst && n == 0) ? (tsize[capType] >= need && used[capType] < tmax[capType] ? capType : -1) : smallestType(need);
        if (t < 0) return false;
        used[t]++;
        Page pg; pg.size = tsize[t]; pg.type = t;
        pg.offs.push_back(0); pg.blocks.push_back(order[n]); pg.cur = b.size;
        pages.push_back(std::move(pg));
    }
    std::stable_sort(pages.begin(), pages.end(), [](const Page& a, const Page& b) { return a.size > b.size; });
    if (rootFirst && !pages.empty() && (pages[0].blocks.empty() || pages[0].blocks[0] != order[0])) {
        for (size_t i = 0; i < pages.size(); i++)
            if (pages[i].size == pages[0].size && !pages[i].blocks.empty() && pages[i].blocks[0] == order[0]) { std::swap(pages[0], pages[i]); break; }
        if (pages[0].blocks[0] != order[0]) return false;
    }
    size_t start = 0;
    for (auto& pg : pages) {
        for (size_t k = 0; k < pg.blocks.size(); k++) items[pg.blocks[k]].addr = start + pg.offs[k];
        start += pg.size;
    }
    uint32_t f = shift & 0xF;
    f |= (uint32_t)used[0] << 4; f |= (uint32_t)used[1] << 5; f |= (uint32_t)used[2] << 7;
    f |= (uint32_t)used[3] << 11; f |= (uint32_t)used[4] << 17;
    f |= (uint32_t)used[5] << 24; f |= (uint32_t)used[6] << 25; f |= (uint32_t)used[7] << 26; f |= (uint32_t)used[8] << 27;
    if (gtac::Rsc7Header::PgGetSize(f, base) != start) return false;
    flagOut = f; totalOut = start; pageCountOut = pages.size();
    return true;
}

} // namespace plan_detail

// Distributes `items` into pages. `flags` comes out WITHOUT the version nibble.
inline bool PlanPageLayout(std::vector<PlanItem>& items, bool rootFirst, uint32_t& flags, size_t& total,
                           size_t& pageCount, std::string& err, uint32_t base = 8192) {
    flags = 0; total = 0; pageCount = 0;
    if (items.empty()) return true;
    if (getenv("GTAC_DBG")) { std::vector<size_t> sz; for (auto& it : items) sz.push_back(it.size); std::sort(sz.rbegin(), sz.rend()); fprintf(stderr, "PLAN n=%zu top:", items.size()); for (size_t i = 0; i < sz.size() && i < 6; i++) fprintf(stderr, " %zu", sz[i]); fprintf(stderr, "\n"); }
    uint32_t bestShift = 0; int bestCap = 0; size_t bestTotal = (size_t)-1;
    for (uint32_t shift = 0; shift <= 8; shift++)
        for (int cap = 4; cap >= 0; cap--) {   // never fractional; at equal total size small pages are preferred (like the real emperor/carbonizzare)
            uint32_t f = 0; size_t t = 0, pc = 0;
            if (plan_detail::PlanPages(items, base, shift, rootFirst, cap, f, t, pc) && t < bestTotal) { bestTotal = t; bestShift = shift; bestCap = cap; }
        }
    if (bestTotal == (size_t)-1 || !plan_detail::PlanPages(items, base, bestShift, rootFirst, bestCap, flags, total, pageCount)) {
        err = "Could not distribute the block into RSC7 pages.";
        return false;
    }
    return true;
}

} // namespace gtac::gen8
