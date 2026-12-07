// Skeleton.cpp - GTAConverter
#include "Skeleton.h"
#include <set>
#include <algorithm>

namespace gtac {

SkeletonHeader ReadSkeletonHeader(const PgBase& pg, const uint8_t* p) {
    SkeletonHeader h{};
    h.VT                = pg.ReadRaw32(p + 0x00);
    h.Unknown_04h       = pg.ReadU32(p + 0x04);
    h.BoneTagsPointer   = pg.ReadU32(p + 0x08);
    h.BoneTagsCapacity  = pg.ReadU16(p + 0x0C);
    h.BoneTagsCount     = pg.ReadU16(p + 0x0E);
    h.Flags_10h         = pg.ReadU32(p + 0x10);
    h.BonesPointer      = pg.ReadU32(p + 0x14);
    h.TransformationsInvertedPointer = pg.ReadU32(p + 0x18);
    h.TransformationsPointer         = pg.ReadU32(p + 0x1C);
    h.ParentIndicesPointer           = pg.ReadU32(p + 0x20);
    h.ChildIndicesPointer            = pg.ReadU32(p + 0x24);
    h.Unknown_28h = pg.ReadU32(p + 0x28);
    h.Hash_2Ch = pg.ReadU32(p + 0x2C);
    h.Hash_30h = pg.ReadU32(p + 0x30);
    h.Hash_34h = pg.ReadU32(p + 0x34);
    h.Unknown_38h = pg.ReadU16(p + 0x38);
    h.BonesCount  = pg.ReadU16(p + 0x3A);
    h.ChildIndicesCount = pg.ReadU16(p + 0x3C);
    h.Unknown_3Eh = pg.ReadU16(p + 0x3E);
    return h;
}

void WriteSkeletonHeader(const PgBase& pg, uint8_t* p, const SkeletonHeader& h, bool outBE) {
    pg.WriteRaw32(p + 0x00, h.VT);
    pg.WriteU32(p + 0x04, h.Unknown_04h, outBE);
    pg.WriteU32(p + 0x08, h.BoneTagsPointer, outBE);
    pg.WriteU16(p + 0x0C, h.BoneTagsCapacity, outBE);
    pg.WriteU16(p + 0x0E, h.BoneTagsCount, outBE);
    pg.WriteU32(p + 0x10, h.Flags_10h, outBE);
    pg.WriteU32(p + 0x14, h.BonesPointer, outBE);
    pg.WriteU32(p + 0x18, h.TransformationsInvertedPointer, outBE);
    pg.WriteU32(p + 0x1C, h.TransformationsPointer, outBE);
    pg.WriteU32(p + 0x20, h.ParentIndicesPointer, outBE);
    pg.WriteU32(p + 0x24, h.ChildIndicesPointer, outBE);
    pg.WriteU32(p + 0x28, h.Unknown_28h, outBE);
    pg.WriteU32(p + 0x2C, h.Hash_2Ch, outBE);
    pg.WriteU32(p + 0x30, h.Hash_30h, outBE);
    pg.WriteU32(p + 0x34, h.Hash_34h, outBE);
    pg.WriteU16(p + 0x38, h.Unknown_38h, outBE);
    pg.WriteU16(p + 0x3A, h.BonesCount, outBE);
    pg.WriteU16(p + 0x3C, h.ChildIndicesCount, outBE);
    pg.WriteU16(p + 0x3E, h.Unknown_3Eh, outBE);
}

namespace {

// Swapper with overlap protection: each byte is inverted at most
// once in the whole skeleton conversion.
struct Swapper {
    std::vector<uint8_t>& phys;
    std::vector<uint8_t>& virt;
    std::vector<bool> doneP, doneV;
    int overlaps = 0;
    Swapper(std::vector<uint8_t>& p, std::vector<uint8_t>& v)
        : phys(p), virt(v), doneP(p.size(), false), doneV(v.size(), false) {}

    // Locates the range [off, off+len) of the pgPtr; nullptr if it does not fit.
    uint8_t* Locate(uint32_t ptr, size_t len, std::vector<bool>*& done) {
        uint32_t base = ptr & 0xF0000000u, off = ptr & 0x0FFFFFFFu;
        if (ptr == 0) return nullptr;
        if (base == PG_SYSTEM_BASE) {
            if ((uint64_t)off + len > phys.size()) return nullptr;
            done = &doneP; return phys.data() + off;
        }
        if (base == PG_GRAPHICS_BASE) {
            if ((uint64_t)off + len > virt.size()) return nullptr;
            done = &doneV; return virt.data() + off;
        }
        return nullptr;
    }
    // Inverts `count` units of `unit` bytes (2 or 4) starting at ptr.
    bool SwapUnits(uint32_t ptr, size_t count, int unit) {
        std::vector<bool>* done = nullptr;
        size_t len = count * (size_t)unit;
        uint8_t* p = Locate(ptr, len, done);
        if (!p || len == 0) return false;
        size_t o = (size_t)(p - ((done == &doneP) ? phys.data() : virt.data()));
        for (size_t i = 0; i < len; i++) if ((*done)[o + i]) { overlaps++; return false; }
        for (size_t i = 0; i < len; i++) (*done)[o + i] = true;
        for (size_t u = 0; u < count; u++) {
            uint8_t* q = p + u * unit;
            if (unit == 2) std::swap(q[0], q[1]);
            else { std::swap(q[0], q[3]); std::swap(q[1], q[2]); }
        }
        return true;
    }
};

uint32_t Rd32(const uint8_t* p, bool be) {
    return be ? ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3]
              : ((uint32_t)p[3]<<24)|((uint32_t)p[2]<<16)|((uint32_t)p[1]<<8)|p[0];
}
uint16_t Rd16(const uint8_t* p, bool be) {
    return be ? (uint16_t)((p[0]<<8)|p[1]) : (uint16_t)((p[1]<<8)|p[0]);
}

} // namespace

bool ConvertSkeletonInPlace(std::vector<uint8_t>& physical, std::vector<uint8_t>& virtual_,
    uint32_t skeletonPtr, bool sourceBE, bool targetBE, SkeletonConvertStats* stats) {

    SkeletonConvertStats local; SkeletonConvertStats& st = stats ? *stats : local;
    if (sourceBE == targetBE) { st.ok = true; return true; }

    Swapper sw(physical, virtual_);
    std::vector<bool>* d = nullptr;
    uint8_t* sk = sw.Locate(skeletonPtr, SkeletonHeader::SIZE, d);
    if (!sk) return false;

    // --- Read the header in SOURCE endianness before touching anything ---
    PgBase pgIn(physical, virtual_, sourceBE ? Platform::Xenon : Platform::PC);
    SkeletonHeader h = ReadSkeletonHeader(pgIn, sk);
    uint32_t bones = h.BonesCount;
    uint32_t childN = h.ChildIndicesCount;
    uint32_t tagCap = h.BoneTagsCapacity;
    bool countOk = bones > 0 && bones <= 1024;
    if (childN > 4096) childN = 0;
    if (tagCap > 1024) tagCap = 0;

    // Collect the tag-entries (chain) BEFORE swapping the array pointers.
    std::vector<uint32_t> tagEntries;
    if (tagCap && h.BoneTagsPointer) {
        std::set<uint32_t> seen;
        std::vector<bool>* dd = nullptr;
        uint8_t* arr = sw.Locate(h.BoneTagsPointer, (size_t)tagCap * 4, dd);
        if (arr) {
            for (uint32_t i = 0; i < tagCap; i++) {
                uint32_t e = Rd32(arr + i * 4, sourceBE);
                int guard = 0;
                while (e && guard++ < 4096 && !seen.count(e)) {
                    uint8_t* ep = sw.Locate(e, 16, dd);
                    if (!ep) break;
                    seen.insert(e);
                    tagEntries.push_back(e);
                    e = Rd32(ep + 8, sourceBE);
                }
            }
        }
    }

    // Bones: the names are read as pointers as-is; only the numeric
    // content of the struct is swapped.
    uint32_t bonesBlock = (countOk && h.BonesPointer >= 16) ? h.BonesPointer - 16 : 0;

    // --- Writing (each byte only once) ---
    sw.SwapUnits(skeletonPtr + 0x04, 1, 4);
    // Header: 0x00 VT stays raw; the rest in units of 4 except the u16s.
    // We do the u16s explicitly (0x0C,0x0E and 0x38..0x3E) and the rest as u32.
    sw.SwapUnits(skeletonPtr + 0x08, 1, 4);
    sw.SwapUnits(skeletonPtr + 0x0C, 2, 2);
    sw.SwapUnits(skeletonPtr + 0x10, 1, 4);
    sw.SwapUnits(skeletonPtr + 0x14, 5, 4);   // 5 pointers
    sw.SwapUnits(skeletonPtr + 0x28, 4, 4);   // 0x28 + 3 hashes (0x2C..0x34)
    sw.SwapUnits(skeletonPtr + 0x38, 4, 2);   // u16 x4

    if (countOk) {
        if (bonesBlock) {
            sw.SwapUnits(bonesBlock, 1, 4);   // count; the rest of the 12-byte header are zeros
            for (uint32_t b = 0; b < bones; b++) {
                uint32_t bp = h.BonesPointer + b * 0x40;
                sw.SwapUnits(bp, 12, 4);        // rot, trans, unk, scale, f32
                sw.SwapUnits(bp + 0x30, 2, 2);  // sibling, parent
                sw.SwapUnits(bp + 0x34, 1, 4);  // NamePtr
                sw.SwapUnits(bp + 0x38, 4, 2);  // flags, index, tag, index2
                st.bones++;
            }
        }
        sw.SwapUnits(h.TransformationsInvertedPointer, (size_t)bones * 16, 4);
        sw.SwapUnits(h.TransformationsPointer, (size_t)bones * 16, 4);
        sw.SwapUnits(h.ParentIndicesPointer, bones, 2);
    }
    if (childN) sw.SwapUnits(h.ChildIndicesPointer, childN, 2);

    if (tagCap && h.BoneTagsPointer) sw.SwapUnits(h.BoneTagsPointer, tagCap, 4);
    for (uint32_t e : tagEntries) { sw.SwapUnits(e, 3, 4); st.tags++; }

    st.skippedOverlaps = sw.overlaps;
    st.ok = true;
    return true;
}

} // namespace gtac
