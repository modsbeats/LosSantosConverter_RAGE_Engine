// Gen8Resource.cpp - GTAConverter
#include "Gen8Resource.h"
#include "PagePlan.h"
#include <cstring>
#include <array>
#include <algorithm>

#define MINIZ_NO_ARCHIVE_APIS
#include "../../vendor/miniz/miniz.h"

namespace gtac::gen8 {

uint32_t GetResourceSizeFromFlags(uint32_t flags) {
    uint32_t s0 = ((flags >> 27) & 0x1u) << 0;
    uint32_t s1 = ((flags >> 26) & 0x1u) << 1;
    uint32_t s2 = ((flags >> 25) & 0x1u) << 2;
    uint32_t s3 = ((flags >> 24) & 0x1u) << 3;
    uint32_t s4 = ((flags >> 17) & 0x7Fu) << 4;
    uint32_t s5 = ((flags >> 11) & 0x3Fu) << 5;
    uint32_t s6 = ((flags >> 7)  & 0xFu)  << 6;
    uint32_t s7 = ((flags >> 5)  & 0x3u)  << 7;
    uint32_t s8 = ((flags >> 4)  & 0x1u)  << 8;
    uint32_t baseShift = flags & 0xFu;
    uint32_t baseSize = 0x200u << baseShift;
    return baseSize * (s0 + s1 + s2 + s3 + s4 + s5 + s6 + s7 + s8);
}

static bool DecomposePageCount(uint32_t blockCount, std::array<uint32_t, 9>& counts) {
    static const uint32_t weights[9] = {256,128,64,32,16,8,4,2,1};
    static const uint32_t caps[9]    = {1,3,15,63,127,1,1,1,1};
    uint32_t remaining = blockCount;
    for (int i = 0; i < 9; i++) {
        uint32_t take = std::min(caps[i], remaining / weights[i]);
        counts[i] = take;
        remaining -= take * weights[i];
    }
    return remaining == 0;
}

static bool GetResourceFlagsFromBlocks(uint32_t blockCount, uint32_t blockSize,
    uint32_t versionNibble, uint32_t& outFlags) {
    if (blockCount == 0 && blockSize == 0) return false;
    uint32_t sizeShift = 0;
    uint32_t baseTest = blockSize;
    while (baseTest > 0x200u) { sizeShift++; baseTest >>= 1; }
    if (baseTest != 0x200u || sizeShift > 0xFu) return false;

    std::array<uint32_t, 9> counts;
    if (!DecomposePageCount(blockCount, counts)) return false;

    uint32_t s8 = counts[0], s7 = counts[1], s6 = counts[2], s5 = counts[3],
             s4 = counts[4], s3 = counts[5], s2 = counts[6], s1 = counts[7],
             s0 = counts[8];

    uint32_t flags = 0;
    flags |= (versionNibble & 0xFu) << 28;
    flags |= s0 << 27;
    flags |= s1 << 26;
    flags |= s2 << 25;
    flags |= s3 << 24;
    flags |= s4 << 17;
    flags |= s5 << 11;
    flags |= s6 << 7;
    flags |= s7 << 5;
    flags |= s8 << 4;
    flags |= sizeShift & 0xFu;
    outFlags = flags;
    return true;
}

uint32_t GetResourceFlagsFromSizeAdaptive(uint32_t size, uint32_t versionNibble) {
    if (size == 0) return (versionNibble & 0xFu) << 28;
    uint32_t blockSize = 0x200u;
    while (true) {
        uint32_t rounded = (uint32_t)Gen8Writer::Align(size, blockSize);
        uint32_t blockCount = rounded / blockSize;
        uint32_t flags;
        if (GetResourceFlagsFromBlocks(blockCount, blockSize, versionNibble, flags))
            return flags;
        blockSize <<= 1;
        if (blockSize > (0x200u << 0xFu))
            throw std::runtime_error("Gen8: resource size too large to encode in RSC7 flags");
    }
}

static std::vector<uint8_t> DeflateRsc(const std::vector<uint8_t>& payload, uint32_t version, uint32_t systemFlags, uint32_t graphicsFlags) {
    mz_stream stream = {};
    stream.next_in = payload.data();
    stream.avail_in = (unsigned)payload.size();
    mz_deflateInit2(&stream, 8, MZ_DEFLATED, -15, 9, MZ_DEFAULT_STRATEGY);
    std::vector<uint8_t> compressed(mz_deflateBound(&stream, (mz_ulong)payload.size()));
    stream.next_out = compressed.data();
    stream.avail_out = (unsigned)compressed.size();
    int err = mz_deflate(&stream, MZ_FINISH);
    size_t written = compressed.size() - stream.avail_out;
    mz_deflateEnd(&stream);
    if (err != MZ_STREAM_END)
        throw std::runtime_error("Gen8: zlib compression of the payload failed");
    compressed.resize(written);

    std::vector<uint8_t> out(16 + compressed.size());
    uint32_t magic = RSC7_MAGIC;
    memcpy(out.data() + 0, &magic, 4);
    memcpy(out.data() + 4, &version, 4);
    memcpy(out.data() + 8, &systemFlags, 4);
    memcpy(out.data() + 12, &graphicsFlags, 4);
    memcpy(out.data() + 16, compressed.data(), compressed.size());
    return out;
}

std::vector<uint8_t> BuildRsc7Gen8(const std::vector<uint8_t>& systemData,
    const std::vector<uint8_t>& graphicsData, uint32_t version) {

    uint32_t systemFlags   = GetResourceFlagsFromSizeAdaptive((uint32_t)systemData.size(), (version >> 4) & 0xF);
    uint32_t graphicsFlags = GetResourceFlagsFromSizeAdaptive((uint32_t)graphicsData.size(), version & 0xF);

    // The payload is padded with zeros up to the size declared by the flags
    // (as in the genuine files).
    size_t sysSz = std::max<size_t>(systemData.size(), GetResourceSizeFromFlags(systemFlags));
    size_t gfxSz = std::max<size_t>(graphicsData.size(), GetResourceSizeFromFlags(graphicsFlags));
    std::vector<uint8_t> payload(sysSz + gfxSz, 0);
    memcpy(payload.data(), systemData.data(), systemData.size());
    if (!graphicsData.empty()) memcpy(payload.data() + sysSz, graphicsData.data(), graphicsData.size());
    return DeflateRsc(payload, version, systemFlags, graphicsFlags);
}

std::vector<uint8_t> BuildRsc7Gen8Paged(const Gen8Writer::Paged& p, uint32_t version) {
    uint32_t fs = p.flagsSys | (((version >> 4) & 0xFu) << 28);
    uint32_t fg = p.flagsGfx | ((version & 0xFu) << 28);
    std::vector<uint8_t> payload;
    payload.reserve(p.sys.size() + p.gfx.size());
    payload.insert(payload.end(), p.sys.begin(), p.sys.end());
    payload.insert(payload.end(), p.gfx.begin(), p.gfx.end());
    return DeflateRsc(payload, version, fs, fg);
}

bool Gen8Writer::Finalize(Paged& out, size_t pagesBlockOff, std::string& err) const {
    out = Paged{};
    // --- plan physical (root = first block) and graphics ---
    // The pgBase block of the real files is 16 + 8*(physical + virtual pages) bytes (the game
    // writes the page table there on load): it is enlarged in the plan until the size converges.
    int pgIdx = -1;
    if (pagesBlockOff != (size_t)-1)
        for (size_t i = 0; i < blks.size(); i++) if (blks[i].off == pagesBlockOff && blks[i].size >= 0x10) { pgIdx = (int)i; break; }
    size_t sysTotal = 0, gfxTotal = 0;
    std::vector<PlanItem> sit, git;
    size_t pgSize = 0x10;
    for (int iter = 0; iter < 16; iter++) {
        sit.clear(); git.clear();
        for (size_t i = 0; i < blks.size(); i++) {
            PlanItem it; it.size = (int)i == pgIdx ? std::max(blks[i].size, pgSize) : blks[i].size; it.align = blks[i].align ? blks[i].align : 1; sit.push_back(it);
        }
        for (auto& b : gblks) { PlanItem it; it.size = b.size; it.align = b.align ? b.align : 1; git.push_back(it); }
        sysTotal = gfxTotal = 0; out.sysPages = out.gfxPages = 0;
        if (!sit.empty()) {
            if (blks[0].off != 0) { err = "Gen8: the root must be at offset 0."; return false; }
            if (!PlanPageLayout(sit, true, out.flagsSys, sysTotal, out.sysPages, err)) return false;
        }
        if (!git.empty()) {
            if (!PlanPageLayout(git, false, out.flagsGfx, gfxTotal, out.gfxPages, err)) return false;
        }
        if (pgIdx < 0) break;
        size_t need = (0x10 + 8 * (out.sysPages + out.gfxPages) + 15) & ~(size_t)15;
        if (need <= sit[pgIdx].size) break;
        pgSize = need;
    }
    out.sys.assign(sysTotal, 0);
    out.gfx.assign(gfxTotal, 0);
    for (size_t i = 0; i < blks.size(); i++) {
        if (blks[i].size == 0) continue;
        memcpy(out.sys.data() + sit[i].addr, data.data() + blks[i].off, blks[i].size);  // (the pgBase block may be larger in the plan)
    }
    for (size_t i = 0; i < gblks.size(); i++) {
        if (gblks[i].size == 0) continue;
        memcpy(out.gfx.data() + git[i].addr, gdata.data() + gblks[i].off, gblks[i].size);
    }
    // --- logical offset -> final offset maps ---
    auto mapOff = [&](const std::vector<Blk>& bl, const std::vector<PlanItem>& pl, size_t logical, size_t& result) -> bool {
        // block with off <= logical (the last one), and logical <= off+size
        size_t lo = 0, hi = bl.size();
        while (lo < hi) { size_t mid = (lo + hi) / 2; if (bl[mid].off <= logical) lo = mid + 1; else hi = mid; }
        if (lo == 0) return false;
        size_t k = lo - 1;
        // size-0 blocks share offset with the next one: prefer one that contains the offset
        while (k > 0 && logical >= bl[k].off + bl[k].size && bl[k - 1].off + bl[k - 1].size > logical) k--;
        if (logical > bl[k].off + bl[k].size) return false;
        result = pl[k].addr + (logical - bl[k].off);
        return true;
    };
    // --- rewrite tagged pointers (aligned to 8 inside each block) ---
    for (size_t i = 0; i < blks.size(); i++) {
        if (blks[i].align < 8 || blks[i].size < 8) continue;
        uint8_t* base = out.sys.data() + sit[i].addr;
        for (size_t j = 0; j + 8 <= blks[i].size; j += 4) {   // step 4: there are misaligned pointers (e.g. NavMeshSector)
            uint64_t v; memcpy(&v, base + j, 8);
            uint64_t tag = v & 0xFFFFFFFF00000000ull;
            if (tag != SYS_TAG && tag != GFX_TAG) continue;
            size_t logical = (size_t)(v & 0xFFFFFFFFull), fin = 0;
            bool ok = tag == SYS_TAG ? mapOff(blks, sit, logical, fin) : mapOff(gblks, git, logical, fin);
            if (!ok) { err = "Gen8: pointer to an offset outside every block (0x" + std::to_string(logical) + ")."; return false; }
            uint64_t nv = (tag == SYS_TAG ? (uint64_t)PG_SYSTEM_BASE_G8 : (uint64_t)PG_GRAPHICS_BASE_G8) | (uint64_t)fin;
            memcpy(base + j, &nv, 8);
        }
    }
    // --- pgBase: page counters ---
    if (pagesBlockOff != (size_t)-1) {
        size_t fin = 0;
        if (!mapOff(blks, sit, pagesBlockOff, fin) || fin + 0x10 > out.sys.size()) { err = "Gen8: pgBase block not found."; return false; }
        out.sys[fin + 8] = (uint8_t)std::min<size_t>(255, out.sysPages);
        out.sys[fin + 9] = (uint8_t)std::min<size_t>(255, out.gfxPages);
    }
    return true;
}

} // namespace gtac::gen8
