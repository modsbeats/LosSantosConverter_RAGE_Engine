// EdConv.cpp - GTAConverter. See EdConv.h.
// Expression dictionary: crExpressionDictionary (pgDictionary) -> crExpressions -> instruction streams.
// Layouts (verified against a_c_cow.xed and a_c_birds.yed; the instructions are walked with the same decoder
// as CodeWalker and the consumption of Data1/Data2 matches exactly in the Xbox 360 file):
//   Gen7 root 0x20 : 00 vft | 04 pgBase | 08 u32 | 0C u32 (=1) | 10 hashes{ptr,n,cap} | 18 items{ptr,n,cap}
//   Gen8 root 0x40 : 00 vft | 04 1 | 08 pgBase(8) | 10 u32 | 18 u32 (=1) | 20 hashes{ptr8,n,cap,pad} | 30 items
//   Expression Gen7 0x50 : 10 streams | 18 tracks | 20 springs | 28 vars | 30 name{ptr,len,cap} | 38 u32 | 3C sig | 40 max | 44 2xu16
//   Expression Gen8 0x90 : 20 streams | 30 tracks | 40 springs | 50 vars | 60 name{ptr8,len,cap} | 70 u32 | 74 sig | 78 max | 7C 2xu16
#include "EdConv.h"
#include "Gen8Resource.h"
#include "Gen7Builder.h"
#include <cstring>
#include <stdexcept>

namespace gtac::gen8 {
namespace {

struct Src {
    const std::vector<uint8_t>& s; bool be;
    void chk(size_t o, size_t n) const { if (o + n > s.size() || o + n < o) throw std::runtime_error("Expression: read out of range"); }
    uint32_t u32(size_t o) const { chk(o, 4); const uint8_t* p = &s[o]; return be ? ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3] : ((uint32_t)p[3] << 24) | (p[2] << 16) | (p[1] << 8) | p[0]; }
    uint16_t u16(size_t o) const { chk(o, 2); const uint8_t* p = &s[o]; return be ? (uint16_t)((p[0] << 8) | p[1]) : (uint16_t)((p[1] << 8) | p[0]); }
    size_t ptr(size_t o) const {
        uint32_t v = u32(o);
        if (!be && u32(o + 4)) throw std::runtime_error("Expression: Gen8 pointer with high bits");
        if (!v) return 0;
        if ((v >> 28) != 5) throw std::runtime_error("Expression: pointer outside the system block");
        return v & 0x0FFFFFFF;
    }
    // list {ptr, n, cap}: returns (offset, n, cap)
    void list(size_t o, size_t& p, unsigned& n, unsigned& cap) const { p = ptr(o); size_t k = be ? 4 : 8; n = u16(o + k); cap = u16(o + k + 2); if (n && !p) throw std::runtime_error("Expression: list without pointer"); }
};

void Sw(uint8_t* p, int n) { for (int i = 0; i < n / 2; i++) std::swap(p[i], p[n - 1 - i]); }

// Walks the instructions and returns Data1/Data2 with the multibyte fields swapped.
void ConvStreamData(const uint8_t* d1, size_t l1, const uint8_t* d2, size_t l2, const uint8_t* d3, size_t l3, bool srcBE,
                    std::vector<uint8_t>& o1, std::vector<uint8_t>& o2) {
    o1.assign(d1, d1 + l1); o2.assign(d2, d2 + l2);
    size_t p1 = 0, p2 = 0;
    auto need1 = [&](size_t n) { if (p1 + n > l1) throw std::runtime_error("Expression: Data1 insufficient"); };
    auto need2 = [&](size_t n) { if (p2 + n > l2) throw std::runtime_error("Expression: Data2 insufficient"); };
    auto rd32 = [&](const uint8_t* p) { return srcBE ? ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3] : ((uint32_t)p[3] << 24) | (p[2] << 16) | (p[1] << 8) | p[0]; };
    auto sw32n = [&](std::vector<uint8_t>& v, size_t p, size_t n) { for (size_t i = 0; i < n; i++) Sw(&v[p + i * 4], 4); };
    auto sw16n = [&](std::vector<uint8_t>& v, size_t p, size_t n) { for (size_t i = 0; i < n; i++) Sw(&v[p + i * 2], 2); };
    for (size_t i = 0; i < l3; i++) {
        uint8_t t = d3[i];
        switch (t) {
        case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x0F: case 0x10: case 0x11: case 0x12: case 0x1B: case 0x1C: case 0x1D:
        case 0x1E: case 0x1F: case 0x21: case 0x22: case 0x2E: case 0x2F: case 0x30: case 0x31: case 0x32: case 0x33: case 0x35: case 0x36:
        case 0x37: case 0x38: case 0x39: case 0x3A: case 0x3B: case 0x3C: case 0x3D: case 0x3F: case 0x40: case 0x46: case 0x48: case 0x49:
            break;
        case 0x44: case 0x45: {
            need1(16);
            uint32_t sc = rd32(&d1[p1 + 4]), nw = rd32(&d1[p1 + 8]);
            if (nw == 0 || sc > 100000 || nw > 1000) throw std::runtime_error("Expression: invalid Blend instruction");
            size_t nvals = (size_t)(sc / 4) * (6 + (size_t)(nw - 1) * 9);
            size_t total = 16 + (size_t)sc * 4 + nvals * 16;
            need1(total);
            sw32n(o1, p1, 4); sw16n(o1, p1 + 16, (size_t)sc * 2); sw32n(o1, p1 + 16 + (size_t)sc * 4, nvals * 4);
            p1 += total; break;
        }
        case 0x06: case 0x07: case 0x08: case 0x09: case 0x0A: case 0x20: case 0x23: case 0x26: case 0x27: case 0x28: case 0x29: case 0x2A:
            need2(8); sw16n(o2, p2, 2); p2 += 8; break;
        case 0x42: case 0x43: need2(8); sw32n(o2, p2, 2); p2 += 8; break;
        case 0x2B: case 0x2C: case 0x2D: need2(12); sw32n(o2, p2, 3); p2 += 12; break;
        case 0x05: need2(4); sw32n(o2, p2, 1); p2 += 4; break;
        case 0x0B: need1(16); sw32n(o1, p1, 4); p1 += 16; break;
        case 0x0E:
            need1(0xB0);
            for (int k = 0; k < 10; k++) { sw32n(o1, p1 + k * 16, 3); sw16n(o1, p1 + k * 16 + 12, 2); }
            sw32n(o1, p1 + 0xA0, 4); p1 += 0xB0; break;
        case 0x3E: need1(32); sw32n(o1, p1, 8); p1 += 32; break;
        default: { char b[64]; snprintf(b, sizeof b, "Expression: unknown instruction 0x%02x", t); throw std::runtime_error(b); }
        }
    }
    if (p1 != l1 || p2 != l2) throw std::runtime_error("Expression: the stream does not match its lengths (Data1/Data2)");
}

struct Stream { uint32_t hash = 0; uint16_t depth = 0; std::vector<uint8_t> d1, d2, d3; };
struct Expr {
    std::vector<Stream> streams; unsigned streamsCap = 0;
    std::vector<uint8_t> tracks; unsigned trackN = 0, trackCap = 0;                 // 4 bytes per track (already in TARGET endianness)
    std::vector<uint8_t> springs; unsigned springN = 0, springCap = 0;              // 0xA0 per spring (target)
    std::vector<uint32_t> vars; unsigned varCap = 0;
    std::string name; uint16_t nameLen = 0, nameCap = 0;
    uint32_t unk70 = 0, sig = 0, maxs = 0; uint8_t unk7c[4] = {};                   // unk7c: 2 x u16 already in target endianness
};
struct Dict { uint32_t u10 = 0, u18 = 1; std::vector<uint32_t> hashes; unsigned hashCap = 0, itemCap = 0; std::vector<Expr> items; };

Dict ReadDict(const std::vector<uint8_t>& sys, bool be) {
    Src r{ sys, be };
    Dict d;
    size_t hp, ip; unsigned hn, ic, in_, hc;
    size_t k = be ? 4 : 8;
    (void)k;
    if (be) { d.u10 = r.u32(8); d.u18 = r.u32(0xC); r.list(0x10, hp, hn, hc); r.list(0x18, ip, in_, ic); }
    else { d.u10 = r.u32(0x10); d.u18 = r.u32(0x18); r.list(0x20, hp, hn, hc); r.list(0x30, ip, in_, ic); }
    d.hashCap = hc; d.itemCap = ic;
    for (unsigned i = 0; i < hn; i++) d.hashes.push_back(r.u32(hp + (size_t)i * 4));
    for (unsigned i = 0; i < in_; i++) {
        size_t eo = r.ptr(ip + (size_t)i * (be ? 4 : 8));
        if (!eo) throw std::runtime_error("Expression: expresion nula");
        Expr e;
        size_t b_streams = be ? 0x10 : 0x20, b_tracks = be ? 0x18 : 0x30, b_springs = be ? 0x20 : 0x40, b_vars = be ? 0x28 : 0x50, b_name = be ? 0x30 : 0x60;
        size_t b_u70 = be ? 0x38 : 0x70, b_sig = be ? 0x3C : 0x74, b_max = be ? 0x40 : 0x78, b_7c = be ? 0x44 : 0x7C;
        size_t lp; unsigned ln, lc;
        r.list(eo + b_streams, lp, ln, lc); e.streamsCap = lc;
        for (unsigned s = 0; s < ln; s++) {
            size_t so = r.ptr(lp + (size_t)s * (be ? 4 : 8));
            if (!so) throw std::runtime_error("Expression: null stream");
            Stream st; st.hash = r.u32(so); uint32_t l1 = r.u32(so + 4), l2 = r.u32(so + 8); uint16_t l3 = r.u16(so + 12); st.depth = r.u16(so + 14);
            size_t tot = 16 + (size_t)l1 + l2 + l3; r.chk(so, tot);
            std::vector<uint8_t> o1, o2;
            ConvStreamData(&sys[so + 16], l1, &sys[so + 16 + l1], l2, &sys[so + 16 + l1 + l2], l3, be, o1, o2);
            st.d1 = std::move(o1); st.d2 = std::move(o2); st.d3.assign(sys.begin() + so + 16 + l1 + l2, sys.begin() + so + tot);
            e.streams.push_back(std::move(st));
        }
        r.list(eo + b_tracks, lp, ln, lc); e.trackN = ln; e.trackCap = lc;
        if (ln) { r.chk(lp, (size_t)ln * 4); e.tracks.assign(sys.begin() + lp, sys.begin() + lp + (size_t)ln * 4); for (unsigned t = 0; t < ln; t++) Sw(&e.tracks[(size_t)t * 4], 2); }
        r.list(eo + b_springs, lp, ln, lc); e.springN = ln; e.springCap = lc;
        if (ln) {
            r.chk(lp, (size_t)ln * 0xA0); e.springs.assign(sys.begin() + lp, sys.begin() + lp + (size_t)ln * 0xA0);
            for (unsigned t = 0; t < ln; t++) for (int q = 0; q < 10; q++) { uint8_t* p = &e.springs[(size_t)t * 0xA0 + q * 16]; for (int w = 0; w < 3; w++) Sw(p + w * 4, 4); Sw(p + 12, 2); Sw(p + 14, 2); }
        }
        r.list(eo + b_vars, lp, ln, lc); e.varCap = lc;
        for (unsigned v = 0; v < ln; v++) e.vars.push_back(r.u32(lp + (size_t)v * 4));
        size_t np = r.ptr(eo + b_name); size_t nk = be ? 4 : 8;
        e.nameLen = r.u16(eo + b_name + nk); e.nameCap = r.u16(eo + b_name + nk + 2);
        if (np) { r.chk(np, e.nameLen); e.name.assign((const char*)&sys[np], e.nameLen); }
        e.unk70 = r.u32(eo + b_u70); e.sig = r.u32(eo + b_sig); e.maxs = r.u32(eo + b_max);
        r.chk(eo + b_7c, 4); memcpy(e.unk7c, &sys[eo + b_7c], 4); Sw(e.unk7c, 2); Sw(e.unk7c + 2, 2);
        d.items.push_back(std::move(e));
    }
    return d;
}

} // namespace

// ---- writers --------------------------------------------------------------------------------------
bool ConvertExprGen7ToGen8(const gtac::Rsc7File& f, std::vector<uint8_t>& outFile, std::string& err) {
    try {
        Dict d = ReadDict(f.Physical, true);
        Gen8Writer w(0x40);
        size_t pagesOff = w.Alloc(0x10, 16);
        auto SP = [](size_t o) { return o ? (Gen8Writer::SYS_TAG | o) : 0ull; };
        size_t hp = d.hashes.empty() ? 0 : w.Alloc(d.hashes.size() * 4, 16);
        for (size_t i = 0; i < d.hashes.size(); i++) w.PackU32(hp + i * 4, d.hashes[i]);
        size_t ip = d.items.empty() ? 0 : w.Alloc(d.items.size() * 8, 16);
        for (size_t i = 0; i < d.items.size(); i++) {
            const Expr& e = d.items[i];
            size_t eo = w.Alloc(0x90, 16);
            w.PackU64(ip + i * 8, SP(eo));
            w.PackU32(eo, 0x405a3548u); w.PackU32(eo + 4, 1);
            size_t sp = e.streams.empty() ? 0 : w.Alloc(e.streams.size() * 8, 16);
            for (size_t s = 0; s < e.streams.size(); s++) {
                const Stream& st = e.streams[s];
                size_t tot = 16 + st.d1.size() + st.d2.size() + st.d3.size();
                size_t so = w.Alloc(tot, 16);
                w.PackU32(so, st.hash); w.PackU32(so + 4, (uint32_t)st.d1.size()); w.PackU32(so + 8, (uint32_t)st.d2.size());
                w.PackU16(so + 12, (uint16_t)st.d3.size()); w.PackU16(so + 14, st.depth);
                if (!st.d1.empty()) w.Write(so + 16, st.d1.data(), st.d1.size());
                if (!st.d2.empty()) w.Write(so + 16 + st.d1.size(), st.d2.data(), st.d2.size());
                if (!st.d3.empty()) w.Write(so + 16 + st.d1.size() + st.d2.size(), st.d3.data(), st.d3.size());
                w.PackU64(sp + s * 8, SP(so));
            }
            w.PackU64(eo + 0x20, SP(sp)); w.PackU16(eo + 0x28, (uint16_t)e.streams.size()); w.PackU16(eo + 0x2A, (uint16_t)std::max<size_t>(e.streamsCap, e.streams.size()));
            size_t tp = e.trackN ? w.Alloc(e.tracks.size(), 16) : 0;
            if (tp) w.Write(tp, e.tracks.data(), e.tracks.size());
            w.PackU64(eo + 0x30, SP(tp)); w.PackU16(eo + 0x38, (uint16_t)e.trackN); w.PackU16(eo + 0x3A, (uint16_t)std::max(e.trackCap, e.trackN));
            size_t sg = e.springN ? w.Alloc(e.springs.size(), 16) : 0;
            if (sg) w.Write(sg, e.springs.data(), e.springs.size());
            w.PackU64(eo + 0x40, SP(sg)); w.PackU16(eo + 0x48, (uint16_t)e.springN); w.PackU16(eo + 0x4A, (uint16_t)std::max(e.springCap, e.springN));
            size_t vp = e.vars.empty() ? 0 : w.Alloc(e.vars.size() * 4, 16);
            for (size_t v = 0; v < e.vars.size(); v++) w.PackU32(vp + v * 4, e.vars[v]);
            w.PackU64(eo + 0x50, SP(vp)); w.PackU16(eo + 0x58, (uint16_t)e.vars.size()); w.PackU16(eo + 0x5A, (uint16_t)std::max<size_t>(e.varCap, e.vars.size()));
            size_t np = 0;
            if (!e.name.empty()) { np = w.Alloc(e.name.size() + 1, 16); w.Write(np, (const uint8_t*)e.name.c_str(), e.name.size() + 1); }
            w.PackU64(eo + 0x60, SP(np)); w.PackU16(eo + 0x68, e.nameLen); w.PackU16(eo + 0x6A, e.nameCap);
            w.PackU32(eo + 0x70, e.unk70); w.PackU32(eo + 0x74, e.sig); w.PackU32(eo + 0x78, e.maxs); w.Write(eo + 0x7C, e.unk7c, 4);
        }
        w.PackU32(0, 0x40573540u); w.PackU32(4, 1); w.PackU64(8, SP(pagesOff));
        w.PackU32(0x10, d.u10); w.PackU32(0x18, d.u18);
        w.PackU64(0x20, SP(hp)); w.PackU16(0x28, (uint16_t)d.hashes.size()); w.PackU16(0x2A, (uint16_t)std::max<size_t>(d.hashCap, d.hashes.size()));
        w.PackU64(0x30, SP(ip)); w.PackU16(0x38, (uint16_t)d.items.size()); w.PackU16(0x3A, (uint16_t)std::max<size_t>(d.itemCap, d.items.size()));
        Gen8Writer::Paged pg; std::string e2;
        if (!w.Finalize(pg, pagesOff, e2)) { err = "Gen8: " + e2; return false; }
        outFile = BuildRsc7Gen8Paged(pg, 0x19);
        return true;
    } catch (const std::exception& e) { err = e.what(); return false; }
}

bool ConvertExprGen8ToGen7(const gtac::Rsc7File& f, bool ps3, gtac::Rsc7File& out, std::string& err) {
    try {
        Dict d = ReadDict(f.Physical, false);
        Builder B(true);
        int root = B.New(false, 0x20, 16);
        int pages = B.New(false, 0x10, 16);
        B.pageInfoBlk = pages;
        int hp = d.hashes.empty() ? -1 : B.New(false, d.hashes.size() * 4, 16);
        for (size_t i = 0; i < d.hashes.size(); i++) B.U32(hp, i * 4, d.hashes[i]);
        int ip = d.items.empty() ? -1 : B.New(false, d.items.size() * 4, 16);
        for (size_t i = 0; i < d.items.size(); i++) {
            const Expr& e = d.items[i];
            int eo = B.New(false, 0x50, 16);
            B.P(ip, i * 4, eo);
            static const uint8_t VT[4] = { 0x1c, 0x1d, 0x84, 0x00 };
            B.Raw(eo, 0, VT, 4);
            int sp = e.streams.empty() ? -1 : B.New(false, e.streams.size() * 4, 16);
            for (size_t s = 0; s < e.streams.size(); s++) {
                const Stream& st = e.streams[s];
                size_t tot = 16 + st.d1.size() + st.d2.size() + st.d3.size();
                int so = B.New(false, tot, 16);
                B.U32(so, 0, st.hash); B.U32(so, 4, (uint32_t)st.d1.size()); B.U32(so, 8, (uint32_t)st.d2.size());
                B.U16(so, 12, (uint16_t)st.d3.size()); B.U16(so, 14, st.depth);
                if (!st.d1.empty()) B.Raw(so, 16, st.d1.data(), st.d1.size());
                if (!st.d2.empty()) B.Raw(so, 16 + st.d1.size(), st.d2.data(), st.d2.size());
                if (!st.d3.empty()) B.Raw(so, 16 + st.d1.size() + st.d2.size(), st.d3.data(), st.d3.size());
                B.P(sp, s * 4, so);
            }
            if (sp >= 0) B.P(eo, 0x10, sp);
            B.U16(eo, 0x14, (uint16_t)e.streams.size()); B.U16(eo, 0x16, (uint16_t)std::max<size_t>(e.streamsCap, e.streams.size()));
            if (e.trackN) { int tp = B.New(false, e.tracks.size(), 16); B.Raw(tp, 0, e.tracks.data(), e.tracks.size()); B.P(eo, 0x18, tp); }
            B.U16(eo, 0x1C, (uint16_t)e.trackN); B.U16(eo, 0x1E, (uint16_t)std::max(e.trackCap, e.trackN));
            if (e.springN) { int sg = B.New(false, e.springs.size(), 16); B.Raw(sg, 0, e.springs.data(), e.springs.size()); B.P(eo, 0x20, sg); }
            B.U16(eo, 0x24, (uint16_t)e.springN); B.U16(eo, 0x26, (uint16_t)std::max(e.springCap, e.springN));
            if (!e.vars.empty()) { int vp = B.New(false, e.vars.size() * 4, 16); for (size_t v = 0; v < e.vars.size(); v++) B.U32(vp, v * 4, e.vars[v]); B.P(eo, 0x28, vp); }
            B.U16(eo, 0x2C, (uint16_t)e.vars.size()); B.U16(eo, 0x2E, (uint16_t)std::max<size_t>(e.varCap, e.vars.size()));
            if (!e.name.empty()) { int np = B.New(false, e.name.size() + 1, 16); B.Raw(np, 0, (const uint8_t*)e.name.c_str(), e.name.size() + 1); B.P(eo, 0x30, np); }
            B.U16(eo, 0x34, e.nameLen); B.U16(eo, 0x36, e.nameCap);
            B.U32(eo, 0x38, e.unk70); B.U32(eo, 0x3C, e.sig); B.U32(eo, 0x40, e.maxs); B.Raw(eo, 0x44, e.unk7c, 4);
        }
        static const uint8_t VR[4] = { 0x08, 0x68, 0x81, 0x00 };
        B.Raw(root, 0, VR, 4); B.P(root, 4, pages);
        B.U32(root, 8, d.u10); B.U32(root, 0xC, d.u18);
        if (hp >= 0) B.P(root, 0x10, hp);
        B.U16(root, 0x14, (uint16_t)d.hashes.size()); B.U16(root, 0x16, (uint16_t)std::max<size_t>(d.hashCap, d.hashes.size()));
        if (ip >= 0) B.P(root, 0x18, ip);
        B.U16(root, 0x1C, (uint16_t)d.items.size()); B.U16(root, 0x1E, (uint16_t)std::max<size_t>(d.itemCap, d.items.size()));
        uint32_t fp = 0, fv = 0; std::string e2;
        if (!B.Layout(8192, fp, fv, e2)) { err = "Gen7: " + e2; return false; }
        out = gtac::Rsc7File{};
        out.SourcePlatform = ps3 ? gtac::Platform::Cell : gtac::Platform::Xenon;
        B.Emit(out.Physical, out.Virtual);
        out.Header.Version = 0x19;
        out.Header.FlagsPhys = fp | (1u << 28);
        out.Header.FlagsVirt = fv | (9u << 28);
        return true;
    } catch (const std::exception& e) { err = e.what(); return false; }
}

} // namespace gtac::gen8
