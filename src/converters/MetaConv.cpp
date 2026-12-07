// MetaConv.cpp - GTAConverter. Ver MetaConv.h.
#include <cstdlib>
#include "MetaConv.h"
#include "Gen8Resource.h"
#include "Gen7Builder.h"
#include <cstring>
#include <cstdio>
#include <map>
#include <set>
#include <stdexcept>
#include <climits>

namespace gtac::gen8 {
namespace {

#include "MetaTabs.inc"
#include "MetaCwAlign.inc"

struct Ent { uint32_t name = 0, off = 0; uint8_t type = 0, unk9 = 0; uint16_t ref = 0; uint32_t key = 0; };
struct St { uint32_t name = 0, key = 0, unk8 = 0, unkC = 0, size = 0; uint16_t unk1c = 0; std::vector<Ent> e; };
struct En { uint32_t name = 0, key = 0; std::vector<std::pair<uint32_t, uint32_t>> e; };
struct Blk { uint32_t name = 0; std::vector<uint8_t> d; };
struct Meta { bool g8 = false; uint32_t root = 0; std::vector<St> st; std::vector<En> en; std::vector<Blk> bl; };

constexpr uint32_t kMagic = 0x50524430u;
constexpr uint32_t kDescName = 0x100;

struct Rd {
    const uint8_t* p; size_t n; bool be;
    void chk(size_t o, size_t l) const { if (o + l > n || o + l < o) throw std::runtime_error("Meta: read out of range (0x" + [&] { char b[32]; snprintf(b, sizeof b, "%zx", o); return std::string(b); }() + ")"); }
    uint32_t u32(size_t o) const { chk(o, 4); return be ? ((uint32_t)p[o] << 24) | (p[o + 1] << 16) | (p[o + 2] << 8) | p[o + 3] : ((uint32_t)p[o + 3] << 24) | (p[o + 2] << 16) | (p[o + 1] << 8) | p[o]; }
    uint16_t u16(size_t o) const { chk(o, 2); return be ? (uint16_t)((p[o] << 8) | p[o + 1]) : (uint16_t)((p[o + 1] << 8) | p[o]); }
    // resource pointer (G7: 4 bytes; G8: 8 bytes) -> offset in the system block (0 = null)
    size_t ptr(size_t o) const {
        uint32_t v = u32(o);
        if (!be && u32(o + 4) != 0) throw std::runtime_error("Meta: Gen8 pointer with high bits");
        if (!v) return 0;
        if ((v >> 28) != 5) throw std::runtime_error("Meta: pointer outside the system block");
        return v & 0x0FFFFFFF;
    }
};

void ParseMeta(Meta& m, const std::vector<uint8_t>& sys, bool g8) {
    Rd r{ sys.data(), sys.size(), !g8 };
    m.g8 = g8;
    if (r.u32(0x10) != kMagic) throw std::runtime_error("Meta: not a Meta RSC resource (PRD0 missing)");
    m.root = r.u32(0x1C);
    size_t si = r.ptr(0x20), ei = r.ptr(0x28), db = r.ptr(0x30);
    unsigned ns = r.u16(0x48), ne = r.u16(0x4A), nd = r.u16(0x4C);
    if ((ns && !si) || (ne && !ei) || (nd && !db)) throw std::runtime_error("Meta: tables missing");
    for (unsigned i = 0; i < ns; i++) {
        size_t b = si + (size_t)i * 32;
        St s; s.name = r.u32(b); s.key = r.u32(b + 4); s.unk8 = r.u32(b + 8); s.unkC = r.u32(b + 0xC);
        size_t ep = r.ptr(b + 0x10); s.size = r.u32(b + 0x18); s.unk1c = r.u16(b + 0x1C);
        unsigned cnt = r.u16(b + 0x1E);
        if (cnt && !ep) throw std::runtime_error("Meta: entries missing");
        for (unsigned k = 0; k < cnt; k++) {
            size_t e = ep + (size_t)k * 16; Ent x;
            x.name = r.u32(e); x.off = r.u32(e + 4); r.chk(e + 8, 4); x.type = sys[e + 8]; x.unk9 = sys[e + 9];
            x.ref = r.u16(e + 10); x.key = r.u32(e + 12);
            s.e.push_back(x);
        }
        m.st.push_back(std::move(s));
    }
    for (unsigned i = 0; i < ne; i++) {
        size_t b = ei + (size_t)i * 24;
        En e; e.name = r.u32(b); e.key = r.u32(b + 4);
        size_t ep = r.ptr(b + 8); unsigned cnt = g8 ? r.u32(b + 0x10) : r.u16(b + 0x10);
        if (cnt > 100000 || (cnt && !ep)) throw std::runtime_error("Meta: invalid enum");
        for (unsigned k = 0; k < cnt; k++) e.e.push_back({ r.u32(ep + (size_t)k * 8), r.u32(ep + (size_t)k * 8 + 4) });
        m.en.push_back(std::move(e));
    }
    for (unsigned i = 0; i < nd; i++) {
        size_t b = db + (size_t)i * 16;
        Blk k; k.name = r.u32(b); uint32_t len = r.u32(b + 4); size_t p = r.ptr(b + 8);
        if (len) { r.chk(p, len); k.d.assign(sys.begin() + p, sys.begin() + p + len); }
        m.bl.push_back(std::move(k));
    }
    if (m.root == 0 || m.root > m.bl.size()) throw std::runtime_error("Meta: invalid root block");
}

// ---- types ------------------------------------------------------------------------------------------
uint8_t Norm(uint8_t t) { return t == 0x51 ? 0x52 : t == 0x43 ? 0x44 : t == 0x06 ? 0x07 : t; }      // to Gen8 numbering
uint8_t MapType(uint8_t t, bool toG8) {
    if (toG8) return t == 0x51 ? 0x52 : t == 0x43 ? 0x44 : t == 0x06 ? 0x07 : t;
    return t == 0x52 ? 0x51 : t == 0x44 ? 0x43 : t == 0x07 ? 0x06 : t;
}
int ScalarSize(uint8_t t) {
    switch (t) {
    case 0x01: case 0x10: case 0x11: case 0x60: return 1;
    case 0x12: case 0x13: case 0x64: return 2;
    case 0x14: case 0x15: case 0x21: case 0x4a: case 0x62: case 0x63: case 0x65: return 4;
    case 0x33: case 0x34: return 16;
    default: return 0;
    }
}
bool IsArr(uint8_t t) { return t == 0x51 || t == 0x52 || t == 0x50; }

struct Tables {
    std::map<uint32_t, St> t[3];
    Tables() {
        const uint32_t* p = kMetaTabs;
        while (*p != 0xFFFFFFFFu) {
            uint32_t plat = p[0]; St s; s.name = p[1]; s.key = p[2]; s.unk8 = p[3]; s.unkC = p[4]; s.size = p[5]; s.unk1c = (uint16_t)p[6];
            uint32_t n = p[7]; p += 8;
            for (uint32_t i = 0; i < n; i++, p += 4) {
                Ent e; e.name = p[0]; e.off = p[1]; e.type = (uint8_t)(p[2] & 0xFF); e.unk9 = (uint8_t)((p[2] >> 8) & 0xFF); e.ref = (uint16_t)(p[2] >> 16); e.key = p[3];
                s.e.push_back(e);
            }
            t[plat][s.name] = std::move(s);
        }
    }
};
const Tables& Known() { static Tables k; return k; }

int Log2(size_t v) { int l = 0; while (((size_t)1 << l) < v) l++; return l; }

// ---- contexto de conversion -------------------------------------------------------------------------
struct BlockInfo {
    int kind = 0;                 // 0 = unknown (copy), 1 = structure, 2 = scalar, 3 = pointers
    int si = -1, di = -1;         // structure indices
    size_t ss = 0, ds = 0;        // source/target element size
    int esz = 0;                  // scalar
    uint32_t dstName = 0;
};

struct Ctx {
    bool dstG8 = false, ps3 = false;
    Meta src;
    std::vector<St> dst;                       // paralelo a src.st
    std::vector<std::vector<int>> fmap;        // dst entry -> src entry (o -1)
    std::map<uint32_t, int> sIdx;
    std::vector<int> state;                    // 0 not done, 1 in progress, 2 ready
    std::vector<BlockInfo> bi;
    std::vector<std::string> warns;
    std::set<std::string> warned;
    size_t PS() const { return src.g8 ? 8 : 4; }
    size_t PD() const { return dstG8 ? 8 : 4; }
    int plat() const { return dstG8 ? 2 : (ps3 ? 1 : 0); }

    std::string where; const uint8_t* curBase = nullptr;
    void Warn(const std::string& s0) { std::string s = s0 + (where.empty() ? "" : " [" + where + "]"); if (warned.insert(s).second && warns.size() < 40) warns.push_back(s); }
    static std::string H(uint32_t v) { char b[16]; snprintf(b, sizeof b, "%08x", v); return b; }

    int Find(uint32_t name) const { auto it = sIdx.find(name); return it == sIdx.end() ? -1 : it->second; }

    // size/alignment of an element (entry or descriptor) in the target
    void ElemSA(const Ent& e, size_t& sz, size_t& al) {
        uint8_t t = e.type; size_t P = PD();
        if (int s = ScalarSize(t)) { sz = (size_t)s; al = (t == 0x33 || t == 0x34) ? 16 : (size_t)s; return; }
        switch (t) {
        case 0x51: case 0x52: case 0x43: case 0x44: sz = 2 * P; al = P; return;
        case 0x06: case 0x07: case 0x59: sz = P; al = P; return;
        case 0x40: sz = e.key; al = 1; return;
        case 0x05: {
            int i = Find(e.key);
            if (i < 0) throw std::runtime_error("Meta: nested structure without table (" + H(e.key) + ")");
            Build(i);
            sz = dst[(size_t)i].size; al = (size_t)1 << (dst[(size_t)i].unk8 >> (dstG8 ? 8 : 16)); return;
        }
        }
        throw std::runtime_error("Meta: unknown field type 0x" + [&] { char b[8]; snprintf(b, sizeof b, "%02x", t); return std::string(b); }());
    }

    void Build(int i) {
        if (state[(size_t)i] == 2) return;
        if (state[(size_t)i] == 1) throw std::runtime_error("Meta: recursive structure");
        state[(size_t)i] = 1;
        const St& s = src.st[(size_t)i];
        auto& tabs = Known().t[plat()];
        auto ov = tabs.find(s.name);
        St d; std::vector<int> fm;
        std::set<int> sdesc;
        for (auto& e : s.e) if (e.type == 0x50 || e.type == 0x51 || e.type == 0x52) sdesc.insert(e.ref);
        if (ov != tabs.end()) {
            d = ov->second;
            std::set<int> ddesc;
            for (auto& e : d.e) if (e.type == 0x50 || e.type == 0x51 || e.type == 0x52) ddesc.insert(e.ref);
            fm.assign(d.e.size(), -1);
            for (size_t k = 0; k < d.e.size(); k++) {
                if (ddesc.count((int)k)) continue;
                if (d.e[k].name == kDescName) continue;
                for (size_t q = 0; q < s.e.size(); q++) {
                    if (sdesc.count((int)q) || s.e[q].name != d.e[k].name) continue;
                    if (MapType(s.e[q].type, dstG8) != d.e[k].type) { Warn("Meta: different type in " + H(s.name) + "." + H(d.e[k].name) + "; field skipped"); break; }
                    fm[k] = (int)q; break;
                }
            }
            for (size_t q = 0; q < s.e.size(); q++) {
                if (sdesc.count((int)q) || s.e[q].name == kDescName) continue;
                bool used = false; for (int v : fm) if (v == (int)q) used = true;
                if (!used) Warn("Meta: the field " + H(s.e[q].name) + " of " + H(s.name) + " does not exist in the target; it is discarded");
            }
        } else {
            d = s;
            size_t P = PD();
            int minoff = INT_MAX;
            for (size_t k = 0; k < s.e.size(); k++) if (!sdesc.count((int)k)) minoff = std::min(minoff, (int)s.e[k].off);
            bool vft = minoff != INT_MAX && minoff > 0;
            size_t off = vft ? P : 0, mx = vft ? P : 1;
            bool same = true;
            for (size_t k = 0; k < d.e.size(); k++) {
                Ent& e = d.e[k];
                e.type = MapType(e.type, dstG8);
                if (sdesc.count((int)k)) { e.off = 0; continue; }
                size_t sz = 0, al = 1;
                if (e.type == 0x50) {
                    if (e.ref >= d.e.size()) throw std::runtime_error("Meta: invalid array reference");
                    Ent de = d.e[e.ref]; de.type = MapType(de.type, dstG8);
                    size_t esz, eal; ElemSA(de, esz, eal); sz = (size_t)e.key * esz; al = eal;
                } else ElemSA(e, sz, al);
                off = (off + al - 1) / al * al;
                if (e.off != off) same = false;
                e.off = (uint32_t)off; off += sz; mx = std::max(mx, al);
            }
            for (size_t k = 0; k < d.e.size(); k++) if (d.e[k].type != s.e[k].type) same = false;
            d.size = (uint32_t)((off + mx - 1) / mx * mx);
            if (d.size != s.size) same = false;
            d.unk8 = (uint32_t)Log2(mx) << (dstG8 ? 8 : 16);
            // the key is a hash of the layout: if the layout changes, it is invalidated (the game will use the slow table path)
            if (!same) d.key = s.key ^ 0xA5A5A5A5u;
            fm.resize(d.e.size());
            for (size_t k = 0; k < fm.size(); k++) fm[k] = sdesc.count((int)k) ? -1 : (int)k;
        }
        dst[(size_t)i] = std::move(d); fmap[(size_t)i] = std::move(fm);
        state[(size_t)i] = 2;
    }

    // ---- data -------------------------------------------------------------------------------------
    bool sBE() const { return !src.g8; }
    uint32_t Rd32(const uint8_t* p) const { return sBE() ? ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3] : ((uint32_t)p[3] << 24) | (p[2] << 16) | (p[1] << 8) | p[0]; }
    uint16_t Rd16(const uint8_t* p) const { return sBE() ? (uint16_t)((p[0] << 8) | p[1]) : (uint16_t)((p[1] << 8) | p[0]); }
    void Wr32(uint8_t* p, uint32_t v) const { if (!dstG8) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; } else { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; } }
    void Wr16(uint8_t* p, uint16_t v) const { if (!dstG8) { p[0] = v >> 8; p[1] = v; } else { p[0] = v; p[1] = v >> 8; } }
    void Sw(const uint8_t* s, uint8_t* d, int n) const { for (int i = 0; i < n; i++) d[i] = s[n - 1 - i]; }

    uint32_t Remap(uint32_t p) {
        if (!p) return 0;
        uint32_t b = p & 0xFFF, off = p >> 12;
        if (b == 0 || b > bi.size()) { Warn("Meta: pointer to nonexistent block 0x" + H(p) + " (left unchanged)"); return p; }
        const BlockInfo& k = bi[b - 1];
        if (!k.ss) return p;
        uint64_t idx = off / k.ss, rem = off % k.ss, no = idx * k.ds;
        if (rem) {
            if (k.kind != 1) { Warn("Meta: interior pointer in scalar block"); no += rem; }
            else {
                bool ok = false;
                const St& ss = src.st[(size_t)k.si]; const auto& fm = fmap[(size_t)k.di]; const St& dd = dst[(size_t)k.di];
                for (size_t q = 0; q < fm.size() && !ok; q++) if (fm[q] >= 0 && ss.e[(size_t)fm[q]].off == rem) { no += dd.e[q].off; ok = true; }
                if (!ok) { Warn("Meta: interior pointer without equivalent field"); no += rem; }
            }
        }
        if (no >= (1u << 20)) throw std::runtime_error("Meta: the target block exceeds the 1 MB offset limit");
        return (uint32_t)(no << 12) | b;
    }

    void ConvField(const St& ss, const Ent& se, const St& ds, const Ent& de, const uint8_t* s, uint8_t* d) {
        uint8_t t = Norm(se.type);
        if (int n = ScalarSize(t)) {
            if (t == 0x33 || t == 0x34) { for (int k = 0; k < 4; k++) Sw(s + k * 4, d + k * 4, 4); }
            else if (n == 1) d[0] = s[0];
            else Sw(s, d, n);
            return;
        }
        switch (t) {
        case 0x40: memcpy(d, s, std::min<size_t>(se.key, de.key)); return;
        case 0x05: {
            int a = Find(se.key);
            if (a < 0) { Warn("Meta: nested structure without table " + H(se.key)); return; }
            ConvStruct(a, s, d); return;
        }
        case 0x50: {
            if (se.ref >= ss.e.size() || de.ref >= ds.e.size()) return;
            const Ent& sd = ss.e[se.ref]; const Ent& dd = ds.e[de.ref];
            size_t sz, al, dz; sz = ElemSrc(sd); ElemSA(dd, dz, al);
            uint32_t n = std::min(se.key, de.key);
            for (uint32_t k = 0; k < n; k++) ConvField(ss, sd, ds, dd, s + k * sz, d + k * dz);
            return;
        }
        case 0x52: case 0x44: {
            Wr32(d, Remap(Rd32(s)));
            if (src.g8 && Rd32(s + 4) != 0) { char b[64]; snprintf(b, sizeof b, " v=%08x hi=%08x", Rd32(s), Rd32(s + 4)); Warn("Meta: Gen8 pointer with high bits" + std::string(b)); }
            size_t so = src.g8 ? 8 : 4, dof = dstG8 ? 8 : 4;
            Wr16(d + dof, Rd16(s + so)); Wr16(d + dof + 2, Rd16(s + so + 2));
            return;
        }
        case 0x07: case 0x59: Wr32(d, Remap(Rd32(s))); return;
        }
        throw std::runtime_error("Meta: unsupported field type 0x" + [&] { char b[8]; snprintf(b, sizeof b, "%02x", se.type); return std::string(b); }());
    }

    size_t ElemSrc(const Ent& e) {                     // size of an element in the SOURCE
        uint8_t t = Norm(e.type); size_t P = PS();
        if (int s = ScalarSize(t)) return (size_t)s;
        switch (t) {
        case 0x52: case 0x44: return 2 * P;
        case 0x07: case 0x59: return P;
        case 0x40: return e.key;
        case 0x05: { int i = Find(e.key); if (i < 0) throw std::runtime_error("Meta: nested structure without table"); return src.st[(size_t)i].size; }
        }
        throw std::runtime_error("Meta: unknown array element");
    }

    void ConvStruct(int si, const uint8_t* s, uint8_t* d) {
        Build(si);
        const St& ss = src.st[(size_t)si]; const St& ds = dst[(size_t)si]; const auto& fm = fmap[(size_t)si];
        for (size_t k = 0; k < ds.e.size(); k++) {
            if (fm[k] < 0) continue;
            const Ent& de = ds.e[k]; const Ent& se = ss.e[(size_t)fm[k]];
            where = H(ss.name) + "." + H(se.name) + "@" + std::to_string((size_t)(s - curBase)) + "/" + std::to_string(se.off);
            ConvField(ss, se, ds, de, s + se.off, d + de.off);
        }
        // new Gen8 fields without a Gen7 equivalent: CBaseArchetypeDef.assetType = DRAWABLE (2) y assetName = name
        if (dstG8 && ss.name == 0x82d6fc83u) {
            const Ent *tyE = nullptr, *nmE = nullptr, *srcName = nullptr;
            for (auto& e : ds.e) { if (e.name == 0x069004b2u) tyE = &e; else if (e.name == 0x9a77c7c5u) nmE = &e; else if (e.name == 0xe6e17f14u) srcName = &e; }
            if (tyE && srcName && fm[(size_t)(tyE - &ds.e[0])] < 0) { d[tyE->off] = 2; }
            if (nmE && srcName && fm[(size_t)(nmE - &ds.e[0])] < 0) memcpy(d + nmE->off, d + srcName->off, 4);
        }
    }

    void PrepareBlocks() {
        bi.assign(src.bl.size(), BlockInfo());
        for (size_t i = 0; i < src.bl.size(); i++) {
            BlockInfo& k = bi[i]; uint32_t n = src.bl[i].name;
            k.dstName = n;
            int si = Find(n);
            if (si >= 0) { Build(si); k.kind = 1; k.si = k.di = si; k.ss = src.st[(size_t)si].size; k.ds = dst[(size_t)si].size; continue; }
            if (n < 0x100) {
                uint8_t t = (uint8_t)n;
                if (t == 0x06 || t == 0x07) { k.kind = 3; k.ss = PS(); k.ds = PD(); k.dstName = dstG8 ? 0x07 : 0x06; continue; }
                if (int s = ScalarSize(t)) { k.kind = 2; k.ss = k.ds = (size_t)s; k.esz = s; continue; }
            }
            k.kind = 0; k.ss = k.ds = 0;
            Warn("Meta: block " + H(n) + " without table; copied as-is");
        }
    }

    void ConvBlock(size_t i, std::vector<uint8_t>& out) {
        const BlockInfo& k = bi[i]; const auto& sd = src.bl[i].d;
        if (k.kind == 0) { out = sd; return; }
        size_t n = sd.size() / k.ss;
        if (sd.size() % k.ss) Warn("Meta: the block " + H(src.bl[i].name) + " is not a multiple of the element size");
        out.assign(n * k.ds, 0);
        for (size_t e = 0; e < n; e++) {
            const uint8_t* s = sd.data() + e * k.ss; uint8_t* d = out.data() + e * k.ds; curBase = sd.data();
            if (k.kind == 1) ConvStruct(k.si, s, d);
            else if (k.kind == 3) { if (src.g8 && Rd32(s + 4) != 0) Warn("Meta: Gen8 pointer with high bits"); Wr32(d, Remap(Rd32(s))); }
            else { if (k.esz == 1) d[0] = s[0]; else if (k.esz == 16) { for (int q = 0; q < 4; q++) Sw(s + q * 4, d + q * 4, 4); } else Sw(s, d, k.esz); }
        }
    }
};

void BE32(uint8_t* p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
void BE16(uint8_t* p, uint16_t v) { p[0] = v >> 8; p[1] = v; }
void LE32(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
void LE16(uint8_t* p, uint16_t v) { p[0] = v; p[1] = v >> 8; }

// Common plan of what is written (already converted, without physical pointers)
struct Plan {
    std::vector<St> st; std::vector<En> en; std::vector<Blk> bl; uint32_t root = 0;
};

bool Prepare(Ctx& c, const gtac::Rsc7File& f, bool srcG8, bool dstG8, bool ps3, Plan& pl, std::string& err) {
    try {
        c.dstG8 = dstG8; c.ps3 = ps3;
        ParseMeta(c.src, f.Physical, srcG8);
        size_t n = c.src.st.size();
        c.dst.assign(n, St()); c.fmap.assign(n, {}); c.state.assign(n, 0);
        for (size_t i = 0; i < n; i++) { if (c.sIdx.count(c.src.st[i].name)) throw std::runtime_error("Meta: duplicate structure"); c.sIdx[c.src.st[i].name] = (int)i; }
        for (size_t i = 0; i < n; i++) c.Build((int)i);
        c.PrepareBlocks();
        pl.st = c.dst; pl.en = c.src.en; pl.root = c.src.root;
        // nested structures BY VALUE that only exist in the target (new Gen8 fields): their tables are added
        {
            auto& tabs = Known().t[c.plat()];
            std::set<uint32_t> have; for (auto& x : pl.st) have.insert(x.name);
            for (size_t i = 0; i < pl.st.size(); i++) {
                std::set<int> byval;
                for (auto& e : pl.st[i].e) if (e.type == 0x50) byval.insert(e.ref);
                for (size_t k = 0; k < pl.st[i].e.size(); k++) {
                    const Ent& e = pl.st[i].e[k];
                    bool isDesc = false; for (auto& q : pl.st[i].e) if ((q.type == 0x50 || q.type == 0x51 || q.type == 0x52) && q.ref == k) isDesc = true;
                    if (e.type != 0x05 || (isDesc && !byval.count((int)k))) continue;
                    if (have.count(e.key)) continue;
                    auto it = tabs.find(e.key);
                    if (it == tabs.end()) continue;
                    pl.st.push_back(it->second); have.insert(e.key);
                }
            }
        }
        for (size_t i = 0; i < c.src.bl.size(); i++) {
            Blk b; b.name = c.bi[i].dstName; c.ConvBlock(i, b.d); pl.bl.push_back(std::move(b));
        }
        return true;
    } catch (const std::exception& e) { err = e.what(); return false; }
}

} // namespace

bool LooksLikeMetaRsc(const std::vector<uint8_t>& s) {
    if (s.size() < 0x50) return false;
    uint32_t a = ((uint32_t)s[0x10] << 24) | (s[0x11] << 16) | (s[0x12] << 8) | s[0x13];
    uint32_t b = ((uint32_t)s[0x13] << 24) | (s[0x12] << 16) | (s[0x11] << 8) | s[0x10];
    return a == kMagic || b == kMagic;
}

bool ConvertMetaGen7ToGen8(const gtac::Rsc7File& f, std::vector<uint8_t>& outFile, std::vector<std::string>& warnings, std::string& err) {
    Ctx c; Plan pl;
    if (!Prepare(c, f, false, true, false, pl, err)) return false;
    try {
        size_t ns = pl.st.size(), ne = pl.en.size(), nb = pl.bl.size();
        Gen8Writer w(0x70);
        size_t pagesOff = w.Alloc(0x10, 16);
        size_t siOff = ns ? w.Alloc(ns * 32, 16) : 0;
        std::vector<size_t> entOff(ns);
        for (size_t i = 0; i < ns; i++) {
            const St& s = pl.st[i];
            entOff[i] = s.e.empty() ? 0 : w.Alloc(s.e.size() * 16, 16);
            uint8_t h[32] = {};
            LE32(h, s.name); LE32(h + 4, s.key); LE32(h + 8, s.unk8); LE32(h + 12, s.unkC);
            LE32(h + 0x18, s.size); LE16(h + 0x1C, s.unk1c); LE16(h + 0x1E, (uint16_t)s.e.size());
            w.Write(siOff + i * 32, h, 32);
            if (entOff[i]) w.PackU64(siOff + i * 32 + 0x10, Gen8Writer::SYS_TAG | entOff[i]);
            for (size_t k = 0; k < s.e.size(); k++) {
                const Ent& e = s.e[k]; uint8_t b[16];
                LE32(b, e.name); LE32(b + 4, e.off); b[8] = e.type; b[9] = e.unk9; LE16(b + 10, e.ref); LE32(b + 12, e.key);
                w.Write(entOff[i] + k * 16, b, 16);
            }
        }
        size_t eiOff = ne ? w.Alloc(ne * 24, 16) : 0;
        for (size_t i = 0; i < ne; i++) {
            const En& e = pl.en[i];
            size_t eo = e.e.empty() ? 0 : w.Alloc(e.e.size() * 8, 16);
            uint8_t h[24] = {};
            LE32(h, e.name); LE32(h + 4, e.key); LE32(h + 0x10, (uint32_t)e.e.size());
            w.Write(eiOff + i * 24, h, 24);
            if (eo) w.PackU64(eiOff + i * 24 + 8, Gen8Writer::SYS_TAG | eo);
            for (size_t k = 0; k < e.e.size(); k++) { uint8_t b[8]; LE32(b, e.e[k].first); LE32(b + 4, e.e[k].second); w.Write(eo + k * 8, b, 8); }
        }
        size_t dbOff = w.Alloc(nb * 16, 16);
        for (size_t i = 0; i < nb; i++) {
            size_t bo = pl.bl[i].d.empty() ? 0 : w.Alloc(pl.bl[i].d.size(), 16);
            uint8_t h[16] = {}; LE32(h, pl.bl[i].name); LE32(h + 4, (uint32_t)pl.bl[i].d.size());
            w.Write(dbOff + i * 16, h, 16);
            if (bo) { w.Write(bo, pl.bl[i].d.data(), pl.bl[i].d.size()); w.PackU64(dbOff + i * 16 + 8, Gen8Writer::SYS_TAG | bo); }
        }
        // header (0x70)
        static const uint8_t VFT[4] = { 0x08, 0xa8, 0x5b, 0x40 };
        w.Write(0, VFT, 4); w.PackU32(4, 1);
        w.PackU64(8, Gen8Writer::SYS_TAG | pagesOff);
        w.PackU32(0x10, kMagic); w.PackU8(0x14, 0x79);
        w.PackU32(0x1C, pl.root);
        if (ns) w.PackU64(0x20, Gen8Writer::SYS_TAG | siOff);
        if (ne) w.PackU64(0x28, Gen8Writer::SYS_TAG | eiOff);
        w.PackU64(0x30, Gen8Writer::SYS_TAG | dbOff);
        w.PackU16(0x48, (uint16_t)ns); w.PackU16(0x4A, (uint16_t)ne); w.PackU16(0x4C, (uint16_t)nb);
        Gen8Writer::Paged pg; std::string e2;
        if (!w.Finalize(pg, pagesOff, e2)) { err = "Gen8: " + e2; return false; }
        outFile = BuildRsc7Gen8Paged(pg, 2);
        warnings = c.warns;
        return true;
    } catch (const std::exception& e) { err = e.what(); return false; }
}

static bool ToGen7(const gtac::Rsc7File& f, bool srcG8, bool ps3, gtac::Rsc7File& out, std::vector<std::string>& warnings, std::string& err) {
    Ctx c; Plan pl;
    if (!Prepare(c, f, srcG8, false, ps3, pl, err)) return false;
    try {
        size_t ns = pl.st.size(), ne = pl.en.size(), nb = pl.bl.size();
        Builder B(true);
        int root = B.New(false, 0x60, 16);
        int pages = B.New(false, 0x10, 16);
        B.pageInfoBlk = pages;
        static const uint32_t PAD = 0x11113333u;
        int siB = ns ? B.New(false, ns * 32, 16) : -1;
        auto padAt = [&](int h, size_t o) { uint8_t b[4]; BE32(b, PAD); B.Raw(h, o, b, 4); };
        for (size_t i = 0; i < ns; i++) {
            const St& s = pl.st[i];
            int eb = s.e.empty() ? -1 : B.New(false, s.e.size() * 16, 16);
            uint8_t h[32] = {};
            BE32(h, s.name); BE32(h + 4, s.key); BE32(h + 8, s.unk8); BE32(h + 12, s.unkC);
            BE32(h + 0x18, s.size); BE16(h + 0x1C, s.unk1c); BE16(h + 0x1E, (uint16_t)s.e.size());
            B.Raw(siB, i * 32, h, 32);
            padAt(siB, i * 32 + 0x14);
            if (eb >= 0) B.P(siB, i * 32 + 0x10, eb);
            for (size_t k = 0; k < s.e.size(); k++) {
                const Ent& e = s.e[k]; uint8_t b[16];
                BE32(b, e.name); BE32(b + 4, e.off); b[8] = e.type; b[9] = e.unk9; BE16(b + 10, e.ref); BE32(b + 12, e.key);
                B.Raw(eb, k * 16, b, 16);
            }
        }
        int eiB = ne ? B.New(false, ne * 24, 16) : -1;
        for (size_t i = 0; i < ne; i++) {
            const En& e = pl.en[i];
            int eo = e.e.empty() ? -1 : B.New(false, e.e.size() * 8, 16);
            uint8_t h[24] = {};
            BE32(h, e.name); BE32(h + 4, e.key); BE16(h + 0x10, (uint16_t)e.e.size());
            B.Raw(eiB, i * 24, h, 24); padAt(eiB, i * 24 + 0xC);
            if (eo >= 0) B.P(eiB, i * 24 + 8, eo);
            for (size_t k = 0; k < e.e.size(); k++) { uint8_t b[8]; BE32(b, e.e[k].first); BE32(b + 4, e.e[k].second); B.Raw(eo, k * 8, b, 8); }
        }
        int dbB = B.New(false, nb * 16, 16);
        for (size_t i = 0; i < nb; i++) {
            int bo = pl.bl[i].d.empty() ? -1 : B.New(false, pl.bl[i].d.size(), 16);
            uint8_t h[16] = {}; BE32(h, pl.bl[i].name); BE32(h + 4, (uint32_t)pl.bl[i].d.size());
            B.Raw(dbB, i * 16, h, 16); padAt(dbB, i * 16 + 12);
            if (bo >= 0) { B.Raw(bo, 0, pl.bl[i].d.data(), pl.bl[i].d.size()); B.P(dbB, i * 16 + 8, bo); }
        }
        static const uint8_t VFT[4] = { 0x38, 0x6e, 0x85, 0x00 };
        B.Raw(root, 0, VFT, 4); B.P(root, 4, pages); padAt(root, 8);
        { uint8_t b[4]; BE32(b, 0x55557777u); B.Raw(root, 0xC, b, 4); }
        B.U32(root, 0x10, kMagic);
        // Optional test (environment variable GTAC_META_ENCSTR=1): the original Gen7 metas always carry a block of encrypted
        // strings (pointer at +0x40, byte +0x17 = 1). They cannot be regenerated (encryption), so an EMPTY block is written.
        const bool encStr = getenv("GTAC_META_ENCSTR") && getenv("GTAC_META_ENCSTR")[0] == '1';
        { uint8_t v[4] = { 0x78, 0, 0, (uint8_t)(encStr ? 1 : 0) }; B.Raw(root, 0x14, v, 4); }
        B.U32(root, 0x1C, pl.root);
        if (ns) B.P(root, 0x20, siB); padAt(root, 0x24);
        if (ne) B.P(root, 0x28, eiB); padAt(root, 0x2C);
        B.P(root, 0x30, dbB); padAt(root, 0x34);
        padAt(root, 0x3C); padAt(root, 0x44);
        if (encStr) { int eb = B.New(false, 16, 16); B.P(root, 0x40, eb); }
        B.U16(root, 0x48, (uint16_t)ns); B.U16(root, 0x4A, (uint16_t)ne); B.U16(root, 0x4C, (uint16_t)nb);
        uint32_t fp = 0, fv = 0; std::string e2;
        if (!B.Layout(8192, fp, fv, e2)) { err = "Gen7: " + e2; return false; }
        out = gtac::Rsc7File{};
        out.SourcePlatform = ps3 ? gtac::Platform::Cell : gtac::Platform::Xenon;
        B.Emit(out.Physical, out.Virtual);
        out.Header.Version = 2;
        out.Header.FlagsPhys = fp;
        out.Header.FlagsVirt = fv | (2u << 28);
        warnings = c.warns;
        return true;
    } catch (const std::exception& e) { err = e.what(); return false; }
}

bool ConvertMetaGen8ToGen7(const gtac::Rsc7File& f, bool ps3, gtac::Rsc7File& out, std::vector<std::string>& warnings, std::string& err) {
    return ToGen7(f, true, ps3, out, warnings, err);
}
bool ConvertMetaGen7ToGen7(const gtac::Rsc7File& f, bool ps3, gtac::Rsc7File& out, std::vector<std::string>& warnings, std::string& err) {
    return ToGen7(f, false, ps3, out, warnings, err);
}

} // namespace gtac::gen8
