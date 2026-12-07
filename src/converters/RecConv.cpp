// RecConv.cpp - GTAConverter. Ver RecConv.h.
#include "RecConv.h"
#include "Gen8Resource.h"
#include "Gen7Builder.h"
#include <cstring>

namespace gtac::gen8 {
namespace {
uint32_t B32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
uint16_t B16(const uint8_t* p) { return (uint16_t)((p[0] << 8) | p[1]); }
uint32_t L32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
uint16_t L16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
uint64_t L64(const uint8_t* p) { return (uint64_t)L32(p) | ((uint64_t)L32(p + 4) << 32); }
void PB32(uint8_t* p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
void PB16(uint8_t* p, uint16_t v) { p[0] = v >> 8; p[1] = v; }
void PL32(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
void PL16(uint8_t* p, uint16_t v) { p[0] = v; p[1] = v >> 8; }

// One record: list of (offset, swap width) -- the rest (loose bytes) is copied as-is.
struct Item { int off, w; };
const Item kVeh[] = { {0,4}, {4,2}, {6,2}, {8,2}, {0x14,4}, {0x18,4}, {0x1C,4} };   // 0x20 bytes
const Item kWay[] = { {0,4}, {4,4}, {8,4}, {12,2}, {14,2}, {16,2}, {18,2} };        // 20 bytes

void SwapRec(const uint8_t* s, uint8_t* d, size_t recSize, const Item* it, size_t n) {
    memcpy(d, s, recSize);
    for (size_t i = 0; i < n; i++) {
        if (it[i].w == 4) { d[it[i].off] = s[it[i].off + 3]; d[it[i].off + 1] = s[it[i].off + 2]; d[it[i].off + 2] = s[it[i].off + 1]; d[it[i].off + 3] = s[it[i].off]; }
        else { d[it[i].off] = s[it[i].off + 1]; d[it[i].off + 1] = s[it[i].off]; }
    }
}
}

bool ConvertRecordGen7ToGen8(const gtac::Rsc7File& f, bool veh, std::vector<uint8_t>& outFile, std::string& err) {
    const auto& s = f.Physical;
    const size_t rs = veh ? 0x20 : 20;
    if (s.size() < 0x20) { err = "System block too small."; return false; }
    uint32_t eptr = veh ? B32(&s[8]) : B32(&s[0x10]);
    size_t count = veh ? B16(&s[0xC]) : B32(&s[0x14]);
    if ((eptr >> 28) != 5) { err = "Invalid entries pointer."; return false; }
    size_t eoff = eptr & 0x0FFFFFFF;
    if (eoff + count * rs > s.size()) { err = "Entries out of range."; return false; }
    if (veh && B16(&s[0xE]) < count) { err = "Capacity smaller than the count."; return false; }
    Gen8Writer w(veh ? 0x20 : 0x30);
    size_t ents = w.Alloc(std::max<size_t>(count * rs, 1), 16);
    size_t pagesOff = w.Alloc(0x10, 16);
    std::vector<uint8_t> rec(rs);
    for (size_t i = 0; i < count; i++) {
        // G7 BE -> G8 LE
        const uint8_t* sp = &s[eoff + i * rs];
        memcpy(rec.data(), sp, rs);
        const Item* it = veh ? kVeh : kWay; size_t n = veh ? sizeof kVeh / sizeof *kVeh : sizeof kWay / sizeof *kWay;
        SwapRec(sp, rec.data(), rs, it, n);
        w.Write(ents + i * rs, rec.data(), rs);
    }
    w.PackU32(0, veh ? 0x40571218u : 0x4061ee88u); w.PackU32(4, 1);
    w.PackU64(8, Gen8Writer::SYS_TAG | pagesOff);
    if (veh) { w.PackU64(0x10, Gen8Writer::SYS_TAG | ents); w.PackU16(0x18, (uint16_t)count); w.PackU16(0x1A, B16(&s[0xE])); }
    else { w.PackU64(0x18, Gen8Writer::SYS_TAG | ents); w.PackU32(0x20, (uint32_t)count); }
    Gen8Writer::Paged pg; std::string e2;
    if (!w.Finalize(pg, pagesOff, e2)) { err = "Gen8: " + e2; return false; }
    outFile = BuildRsc7Gen8Paged(pg, 1);
    return true;
}

bool ConvertRecordGen8ToGen7(const gtac::Rsc7File& f, bool veh, gtac::Rsc7File& out, std::string& err) {
    const auto& s = f.Physical;
    const size_t rs = veh ? 0x20 : 20;
    if (s.size() < 0x30) { err = "System block too small."; return false; }
    uint64_t eptr = veh ? L64(&s[0x10]) : L64(&s[0x18]);
    size_t count = veh ? L16(&s[0x18]) : L32(&s[0x20]);
    if ((eptr >> 28) != 5) { err = "Invalid entries pointer."; return false; }
    size_t eoff = eptr & 0x0FFFFFFF;
    if (eoff + count * rs > s.size()) { err = "Entries out of range."; return false; }
    Builder B(true);
    int root = B.New(false, veh ? 0x10 : 0x20, 16);     // root: first physical block
    int ents = B.New(false, std::max<size_t>(count * rs, 1), 16);
    int pages = B.New(false, 0x10, 16);
    B.pageInfoBlk = pages;
    std::vector<uint8_t> rec(rs);
    const Item* it = veh ? kVeh : kWay; size_t n = veh ? sizeof kVeh / sizeof *kVeh : sizeof kWay / sizeof *kWay;
    for (size_t i = 0; i < count; i++) {
        SwapRec(&s[eoff + i * rs], rec.data(), rs, it, n);
        B.Raw(ents, i * rs, rec.data(), rs);
    }
    static const uint8_t VT_VEH[4] = { 0xa4, 0x5b, 0x81, 0x00 }, VT_WAY[4] = { 0x18, 0x84, 0x84, 0x00 };
    B.Raw(root, 0, veh ? VT_VEH : VT_WAY, 4);
    B.P(root, 4, pages);
    if (veh) { B.P(root, 8, ents); B.U16(root, 0xC, (uint16_t)count); B.U16(root, 0xE, (uint16_t)std::max<size_t>(count, L16(&s[0x1A]))); }
    else { B.P(root, 0x10, ents); B.U32(root, 0x14, (uint32_t)count); }
    uint32_t fp = 0, fv = 0; std::string e2;
    if (!B.Layout(8192, fp, fv, e2)) { err = "Gen7: " + e2; return false; }
    out = gtac::Rsc7File{};
    out.SourcePlatform = gtac::Platform::Xenon;
    B.Emit(out.Physical, out.Virtual);
    out.Header.Version = 1;
    out.Header.FlagsPhys = fp;
    out.Header.FlagsVirt = fv | (1u << 28);
    return true;
}

} // namespace gtac::gen8
