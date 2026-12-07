// ScriptConv.cpp - GTAConverter. Ver ScriptConv.h.
#include "ScriptConv.h"
#include "Gen8Resource.h"
#include "Gen7Builder.h"
#include <algorithm>
#include <cstring>

namespace gtac::gen8 {
namespace {
#include "ScriptNatives.inc"

struct Script {
    uint32_t magic = 0, globalsVersion = 0, codeLength = 0, paramCount = 0, staticsCount = 0, globalsCount = 0, nativesCount = 0;
    uint32_t null1 = 0, null2 = 0, nameHash = 0, null3 = 0, stringsSize = 0, null4 = 0;
    std::string name;
    std::vector<uint8_t> code, strings;
    std::vector<uint32_t> statics, globals;    // 32-bit value (the high part of PC is discarded / filled with 0)
    std::vector<uint64_t> natives;             // "canonical" hash of the source (32-bit console or original 64-bit PC)
};

uint32_t RB32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
uint32_t RL32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
uint64_t RL64(const uint8_t* p) { return (uint64_t)RL32(p) | ((uint64_t)RL32(p + 4) << 32); }
void WB32(uint8_t* p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
uint64_t Rotl(uint64_t h, unsigned r) { r %= 64; return r ? (h << r) | (h >> (64 - r)) : h; }
uint64_t Rotr(uint64_t h, unsigned r) { r %= 64; return r ? (h >> r) | (h << (64 - r)) : h; }

struct Mem {   // access to pointers 0x5xxxxxxx (physical) / 0x6xxxxxxx (virtual)
    const Rsc7File& f;
    const uint8_t* At(uint64_t ptr, size_t len) const {
        uint32_t nib = (uint32_t)(ptr >> 28) & 0xF, off = (uint32_t)(ptr & 0x0FFFFFFF);
        const auto& v = nib == 6 ? f.Virtual : f.Physical;
        if ((size_t)off + len > v.size()) return nullptr;
        return v.data() + off;
    }
};

// Operand length and swap per opcode. Returns false if the opcode is unknown.
// Converts (swaps) the operands from src to dst; len = total bytes of the instruction (includes opcode).
bool ConvInstr(const uint8_t* s, size_t avail, uint8_t* d, bool swap, size_t& len) {
    uint8_t op = s[0]; d[0] = op;
    auto cp = [&](size_t n) { if (1 + n > avail) return false; memcpy(d + 1, s + 1, n); len = 1 + n; return true; };
    auto sw = [&](size_t off, size_t n) { for (size_t i = 0; i < n; i++) d[off + i] = swap ? s[off + n - 1 - i] : s[off + i]; };
    if (op == 0 || (op >= 1 && op <= 36) || op == 42 || op == 43 || (op >= 47 && op <= 51) || op == 63 || op == 99 || op == 100 ||
        (op >= 105 && op <= 126)) { len = 1; return true; }
    if (op == 37 || (op >= 52 && op <= 62) || (op >= 64 && op <= 66) || (op >= 101 && op <= 104)) return cp(1);
    if (op == 38 || op == 46) return cp(2);
    if (op == 39 || op == 44) return cp(3);
    if (op == 40 || op == 41) { if (!cp(4)) return false; sw(1, 4); return true; }
    if (op >= 67 && op <= 92) { if (!cp(2)) return false; sw(1, 2); return true; }
    if (op >= 93 && op <= 97) { if (!cp(3)) return false; sw(1, 3); return true; }
    if (op == 45) {   // Enter: params(1) vars(2) nameLen(1) name
        if (avail < 5) return false;
        size_t nl = s[4]; if (5 + nl > avail) return false;
        memcpy(d + 1, s + 1, 4 + nl); sw(2, 2); len = 5 + nl; return true;
    }
    if (op == 98) {   // Switch: n, n * (value 4, jump 2)
        if (avail < 2) return false;
        size_t n = s[1]; if (2 + n * 6 > avail) return false;
        d[1] = s[1];
        for (size_t i = 0; i < n; i++) { size_t b = 2 + i * 6; sw(b, 4); sw(b + 4, 2); }
        len = 2 + n * 6; return true;
    }
    return false;
}

bool ConvCode(const std::vector<uint8_t>& in, std::vector<uint8_t>& out, bool swap, std::string& err) {
    out.assign(in.size(), 0);
    size_t p = 0;
    while (p < in.size()) {
        size_t len = 0;
        if (!ConvInstr(&in[p], in.size() - p, &out[p], swap, len)) {
            char b[96]; snprintf(b, sizeof b, "opcode %u unknown or truncated at code offset 0x%zX.", in[p], p); err = b; return false;
        }
        p += len;
    }
    return true;
}

uint64_t TransPc(uint64_t h) {   // PC hash (new) -> original hash (translation chain)
    for (int guard = 0; guard < 64; guard++) {
        size_t lo = 0, hi = sizeof kNatTrans / sizeof *kNatTrans;
        while (lo < hi) { size_t m = (lo + hi) / 2; if (kNatTrans[m].n < h) lo = m + 1; else hi = m; }
        if (lo < sizeof kNatTrans / sizeof *kNatTrans && kNatTrans[lo].n == h) h = kNatTrans[lo].o; else break;
    }
    return h;
}
bool ConsToPc(uint32_t c, uint64_t& p) {
    size_t lo = 0, hi = sizeof kNatPairs / sizeof *kNatPairs;
    while (lo < hi) { size_t m = (lo + hi) / 2; if (kNatPairs[m].c < c) lo = m + 1; else hi = m; }
    if (lo < sizeof kNatPairs / sizeof *kNatPairs && kNatPairs[lo].c == c) { p = kNatPairs[lo].p; return true; }
    return false;
}
bool PcToCons(uint64_t p, uint32_t& c) {
    for (auto& e : kNatPairs) if (e.p == p) { c = e.c; return true; }
    return false;
}

// ---------- reading ----------
bool ReadGen7(const Rsc7File& f, Script& s, std::string& err) {
    Mem m{f};
    const uint8_t* h = m.At(0x50000000u, 0x50);
    if (!h) { err = "Truncated Gen7 script header."; return false; }
    s.magic = RB32(h);
    uint32_t pCode = RB32(h + 8), pStat = RB32(h + 0x24), pGlob = RB32(h + 0x28), pNat = RB32(h + 0x2C), pName = RB32(h + 0x40), pStr = RB32(h + 0x44);
    s.globalsVersion = RB32(h + 0xC); s.codeLength = RB32(h + 0x10); s.paramCount = RB32(h + 0x14); s.staticsCount = RB32(h + 0x18);
    s.globalsCount = RB32(h + 0x1C); s.nativesCount = RB32(h + 0x20); s.null1 = RB32(h + 0x30); s.null2 = RB32(h + 0x34);
    s.nameHash = RB32(h + 0x38); s.null3 = RB32(h + 0x3C); s.stringsSize = RB32(h + 0x48); s.null4 = RB32(h + 0x4C);
    if (s.codeLength > 0x4000000 || s.stringsSize > 0x4000000 || s.staticsCount > 0x1000000 || s.globalsCount > 0x1000000 || s.nativesCount > 0x100000) { err = "Script header with absurd values."; return false; }
    auto pages = [&](uint32_t table, uint32_t total, std::vector<uint8_t>& dst, const char* what) {
        uint32_t n = (total + 0x3FFF) >> 14;
        const uint8_t* t = n ? m.At(table, n * 4) : nullptr;
        if (n && !t) { err = std::string("Page table of ") + what + " invalid."; return false; }
        dst.clear();
        for (uint32_t i = 0; i < n; i++) {
            uint32_t len = std::min<uint32_t>(0x4000, total - i * 0x4000);
            const uint8_t* pg = m.At(RB32(t + i * 4), len);
            if (!pg) { err = std::string("Page of ") + what + " out of range."; return false; }
            dst.insert(dst.end(), pg, pg + len);
        }
        return true;
    };
    if (!pages(pCode, s.codeLength, s.code, "code") || !pages(pStr, s.stringsSize, s.strings, "strings")) return false;
    auto vec = [&](uint32_t ptr, uint32_t cnt, std::vector<uint32_t>& dst) {
        const uint8_t* t = cnt ? m.At(ptr, (size_t)cnt * 4) : nullptr;
        if (cnt && !t) return false;
        for (uint32_t i = 0; i < cnt; i++) dst.push_back(RB32(t + i * 4));
        return true;
    };
    if (!vec(pStat, s.staticsCount, s.statics) || !vec(pGlob, s.globalsCount, s.globals)) { err = "Statics/globals out of range."; return false; }
    std::vector<uint32_t> nat; if (!vec(pNat, s.nativesCount, nat)) { err = "Natives table out of range."; return false; }
    for (auto c : nat) s.natives.push_back(c);
    if (pName) { const uint8_t* n = m.At(pName, 1); if (n) { const auto& v = (pName >> 28) == 6 ? f.Virtual : f.Physical; size_t o = pName & 0x0FFFFFFF; while (o < v.size() && v[o]) s.name += (char)v[o++]; } }
    return true;
}

bool ReadGen8(const Rsc7File& f, Script& s, std::string& err) {
    Mem m{f};
    const uint8_t* h = m.At(0x50000000u, 0x80);
    if (!h) { err = "Truncated Gen8 script header."; return false; }
    s.magic = RL32(h);
    uint64_t pCode = RL64(h + 0x10), pStat = RL64(h + 0x30), pGlob = RL64(h + 0x38), pNat = RL64(h + 0x40), pName = RL64(h + 0x60), pStr = RL64(h + 0x68);
    s.globalsVersion = RL32(h + 0x18); s.codeLength = RL32(h + 0x1C); s.paramCount = RL32(h + 0x20); s.staticsCount = RL32(h + 0x24);
    s.globalsCount = RL32(h + 0x28); s.nativesCount = RL32(h + 0x2C); s.null1 = RL32(h + 0x48); s.null2 = RL32(h + 0x50);
    s.nameHash = RL32(h + 0x58); s.null3 = RL32(h + 0x5C); s.stringsSize = RL32(h + 0x70); s.null4 = RL32(h + 0x78);
    if (s.codeLength > 0x4000000 || s.stringsSize > 0x4000000 || s.staticsCount > 0x1000000 || s.globalsCount > 0x1000000 || s.nativesCount > 0x100000) { err = "Script header with absurd values."; return false; }
    auto pages = [&](uint64_t table, uint32_t total, std::vector<uint8_t>& dst, const char* what) {
        uint32_t n = (total + 0x3FFF) >> 14;
        const uint8_t* t = n ? m.At(table, (size_t)n * 8) : nullptr;
        if (n && !t) { err = std::string("Page table of ") + what + " invalid."; return false; }
        dst.clear();
        for (uint32_t i = 0; i < n; i++) {
            uint32_t len = std::min<uint32_t>(0x4000, total - i * 0x4000);
            const uint8_t* pg = m.At(RL64(t + i * 8), len);
            if (!pg) { err = std::string("Page of ") + what + " out of range."; return false; }
            dst.insert(dst.end(), pg, pg + len);
        }
        return true;
    };
    if (!pages(pCode, s.codeLength, s.code, "code") || !pages(pStr, s.stringsSize, s.strings, "strings")) return false;
    auto vec = [&](uint64_t ptr, uint32_t cnt, std::vector<uint32_t>& dst) {
        const uint8_t* t = cnt ? m.At(ptr, (size_t)cnt * 8) : nullptr;
        if (cnt && !t) return false;
        for (uint32_t i = 0; i < cnt; i++) dst.push_back(RL32(t + i * 8));
        return true;
    };
    if (!vec(pStat, s.staticsCount, s.statics) || !vec(pGlob, s.globalsCount, s.globals)) { err = "Statics/globals out of range."; return false; }
    const uint8_t* t = s.nativesCount ? m.At(pNat, (size_t)s.nativesCount * 8) : nullptr;
    if (s.nativesCount && !t) { err = "Natives table out of range."; return false; }
    for (uint32_t i = 0; i < s.nativesCount; i++) s.natives.push_back(TransPc(Rotl(RL64(t + i * 8), s.codeLength + i)));
    if (pName) { const auto& v = (pName >> 28) == 6 ? f.Virtual : f.Physical; size_t o = pName & 0x0FFFFFFF; while (o < v.size() && v[o]) s.name += (char)v[o++]; }
    return true;
}
}  // namespace

bool ConvertScriptGen7ToGen8(const Rsc7File& f, std::vector<uint8_t>& outFile, std::vector<std::string>& warns, std::string& err) {
    Script s; if (!ReadGen7(f, s, err)) return false;
    std::vector<uint8_t> code;
    if (!ConvCode(s.code, code, true, err)) return false;
    std::vector<uint64_t> nat; std::vector<uint32_t> missing;
    for (auto c : s.natives) { uint64_t p; if (ConsToPc((uint32_t)c, p)) nat.push_back(p); else { missing.push_back((uint32_t)c); nat.push_back(0); } }
    if (!missing.empty()) {
        char b[64]; err = "Natives without PC equivalent (" + std::to_string(missing.size()) + "): ";
        for (size_t i = 0; i < missing.size() && i < 8; i++) { snprintf(b, sizeof b, "%s0x%08X", i ? ", " : "", missing[i]); err += b; }
        err += missing.size() > 8 ? ", ..." : ""; return false;
    }
    Gen8Writer w(0x80);
    size_t pagesOff = w.Alloc(0x10, 16);
    uint32_t nCode = (s.codeLength + 0x3FFF) >> 14, nStr = (s.stringsSize + 0x3FFF) >> 14;
    size_t codeTab = nCode ? w.Alloc((size_t)nCode * 8, 16) : 0, strTab = nStr ? w.Alloc((size_t)nStr * 8, 16) : 0;
    for (uint32_t i = 0; i < nCode; i++) {
        size_t len = std::min<size_t>(0x4000, s.codeLength - (size_t)i * 0x4000), o = w.Alloc(len, 16);
        w.Write(o, &code[(size_t)i * 0x4000], len); w.PackU64(codeTab + i * 8, Gen8Writer::SYS_TAG | o);
    }
    for (uint32_t i = 0; i < nStr; i++) {
        size_t len = std::min<size_t>(0x4000, s.stringsSize - (size_t)i * 0x4000), o = w.Alloc(len, 16);
        w.Write(o, &s.strings[(size_t)i * 0x4000], len); w.PackU64(strTab + i * 8, Gen8Writer::SYS_TAG | o);
    }
    size_t stat = s.staticsCount ? w.Alloc((size_t)s.staticsCount * 8, 16) : 0, glob = s.globalsCount ? w.Alloc((size_t)s.globalsCount * 8, 16) : 0;
    size_t natOff = s.nativesCount ? w.Alloc((size_t)s.nativesCount * 8, 16) : 0;
    for (uint32_t i = 0; i < s.staticsCount; i++) w.PackU64(stat + i * 8, s.statics[i]);
    for (uint32_t i = 0; i < s.globalsCount; i++) w.PackU64(glob + i * 8, s.globals[i]);
    for (uint32_t i = 0; i < s.nativesCount; i++) w.PackU64(natOff + i * 8, Rotr(nat[i], s.codeLength + i));
    size_t nameOff = w.Alloc(s.name.size() + 1, 16); w.Write(nameOff, (const uint8_t*)s.name.c_str(), s.name.size() + 1);
    w.PackU32(0, s.magic); w.PackU32(4, 1);
    w.PackU64(0x08, Gen8Writer::SYS_TAG | pagesOff);
    if (nCode) w.PackU64(0x10, Gen8Writer::SYS_TAG | codeTab);
    w.PackU32(0x18, s.globalsVersion); w.PackU32(0x1C, s.codeLength); w.PackU32(0x20, s.paramCount); w.PackU32(0x24, s.staticsCount);
    w.PackU32(0x28, s.globalsCount); w.PackU32(0x2C, s.nativesCount);
    if (stat) w.PackU64(0x30, Gen8Writer::SYS_TAG | stat);
    if (glob) w.PackU64(0x38, Gen8Writer::SYS_TAG | glob);
    if (natOff) w.PackU64(0x40, Gen8Writer::SYS_TAG | natOff);
    w.PackU32(0x48, s.null1); w.PackU32(0x50, s.null2); w.PackU32(0x58, s.nameHash); w.PackU32(0x5C, s.null3);
    w.PackU64(0x60, Gen8Writer::SYS_TAG | nameOff);
    if (nStr) w.PackU64(0x68, Gen8Writer::SYS_TAG | strTab);
    w.PackU32(0x70, s.stringsSize); w.PackU32(0x78, s.null4);
    Gen8Writer::Paged pg; std::string e2;
    if (!w.Finalize(pg, pagesOff, e2)) { err = "Gen8: " + e2; return false; }
    outFile = BuildRsc7Gen8Paged(pg, 0x0C);
    (void)warns;
    return true;
}

bool ConvertScriptGen8ToGen7(const Rsc7File& f, Rsc7File& out, std::vector<std::string>& warns, std::string& err) {
    Script s; if (!ReadGen8(f, s, err)) return false;
    std::vector<uint8_t> code;
    if (!ConvCode(s.code, code, true, err)) return false;
    std::vector<uint32_t> nat; std::vector<uint64_t> missing;
    for (auto p : s.natives) { uint32_t c; if (PcToCons(p, c)) nat.push_back(c); else { missing.push_back(p); nat.push_back(0); } }
    if (!missing.empty()) {
        char b[64]; err = "Natives without console equivalent (" + std::to_string(missing.size()) + "): ";
        for (size_t i = 0; i < missing.size() && i < 6; i++) { snprintf(b, sizeof b, "%s0x%016llX", i ? ", " : "", (unsigned long long)missing[i]); err += b; }
        err += missing.size() > 6 ? ", ..." : ""; return false;
    }
    for (auto v : s.statics) (void)v;
    Builder B(true);
    int root = B.New(false, 0x50, 16), pages = B.New(false, 0x10, 16); B.pageInfoBlk = pages;
    uint32_t nCode = (s.codeLength + 0x3FFF) >> 14, nStr = (s.stringsSize + 0x3FFF) >> 14;
    int codeTab = nCode ? B.New(false, (size_t)nCode * 4, 16) : -1, strTab = nStr ? B.New(false, (size_t)nStr * 4, 16) : -1;
    for (uint32_t i = 0; i < nCode; i++) {
        size_t len = std::min<size_t>(0x4000, s.codeLength - (size_t)i * 0x4000); int k = B.New(false, len, 16);
        B.Raw(k, 0, &code[(size_t)i * 0x4000], len); B.P(codeTab, i * 4, k);
    }
    for (uint32_t i = 0; i < nStr; i++) {
        size_t len = std::min<size_t>(0x4000, s.stringsSize - (size_t)i * 0x4000); int k = B.New(false, len, 16);
        B.Raw(k, 0, &s.strings[(size_t)i * 0x4000], len); B.P(strTab, i * 4, k);
    }
    int stat = s.staticsCount ? B.New(false, (size_t)s.staticsCount * 4, 16) : -1, glob = s.globalsCount ? B.New(false, (size_t)s.globalsCount * 4, 16) : -1;
    int natB = s.nativesCount ? B.New(false, (size_t)s.nativesCount * 4, 16) : -1;
    for (uint32_t i = 0; i < s.staticsCount; i++) B.U32(stat, i * 4, s.statics[i]);
    for (uint32_t i = 0; i < s.globalsCount; i++) B.U32(glob, i * 4, s.globals[i]);
    for (uint32_t i = 0; i < s.nativesCount; i++) B.U32(natB, i * 4, nat[i]);
    int nameB = B.New(false, s.name.size() + 1, 16); B.Raw(nameB, 0, (const uint8_t*)s.name.c_str(), s.name.size() + 1);
    B.U32(root, 0, s.magic); B.P(root, 4, pages);
    if (nCode) B.P(root, 8, codeTab);
    B.U32(root, 0xC, s.globalsVersion); B.U32(root, 0x10, s.codeLength); B.U32(root, 0x14, s.paramCount); B.U32(root, 0x18, s.staticsCount);
    B.U32(root, 0x1C, s.globalsCount); B.U32(root, 0x20, s.nativesCount);
    if (stat >= 0) B.P(root, 0x24, stat);
    if (glob >= 0) B.P(root, 0x28, glob);
    if (natB >= 0) B.P(root, 0x2C, natB);
    B.U32(root, 0x30, s.null1); B.U32(root, 0x34, s.null2); B.U32(root, 0x38, s.nameHash); B.U32(root, 0x3C, s.null3);
    B.P(root, 0x40, nameB);
    if (nStr) B.P(root, 0x44, strTab);
    B.U32(root, 0x48, s.stringsSize); B.U32(root, 0x4C, s.null4);
    uint32_t fp = 0, fv = 0; std::string e2;
    if (!B.Layout(8192, fp, fv, e2)) { err = "Gen7: " + e2; return false; }
    out = Rsc7File{}; out.SourcePlatform = Platform::Xenon;
    B.Emit(out.Physical, out.Virtual);
    out.Header.Version = 0x0C; out.Header.FlagsPhys = fp; out.Header.FlagsVirt = fv | (0xCu << 28);
    out.Header.FlagsPhys = fp;
    (void)warns;
    return true;
}
}  // namespace gtac::gen8
