// PsoConv.cpp - GTAConverter. Ver PsoConv.h.
#include "PsoConv.h"
#include <cstring>
#include <cstdio>
#include <map>
#include <set>
#include <stdexcept>

namespace gtac::gen8 {
namespace {

struct Ent { uint32_t name = 0; uint8_t type = 0, unk = 0; uint16_t off = 0; uint32_t ref = 0; };
struct Info {
    bool isEnum = false; uint32_t name = 0;
    uint8_t unk = 0; uint32_t size = 0, unkC = 0; std::vector<Ent> e;       // structure
    std::vector<std::pair<uint32_t, uint32_t>> en;                          // enum
    int align = 1;
};
struct Blk { uint32_t name = 0; std::vector<uint8_t> d; };
struct Sec { uint32_t magic; std::vector<uint8_t> d; };

uint32_t R32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }
uint16_t R16(const uint8_t* p) { return (uint16_t)((p[0] << 8) | p[1]); }
void W32(std::vector<uint8_t>& v, size_t o, uint32_t x) { if (v.size() < o + 4) v.resize(o + 4); v[o] = x >> 24; v[o + 1] = x >> 16; v[o + 2] = x >> 8; v[o + 3] = x; }
void P32(std::vector<uint8_t>& v, uint32_t x) { v.push_back(x >> 24); v.push_back(x >> 16); v.push_back(x >> 8); v.push_back(x); }
void W16(uint8_t* p, uint16_t x) { p[0] = x >> 8; p[1] = x; }
void WW32(uint8_t* p, uint32_t x) { p[0] = x >> 24; p[1] = x >> 16; p[2] = x >> 8; p[3] = x; }

constexpr uint32_t M_PSIN = 0x5053494E, M_PMAP = 0x504D4150, M_PSCH = 0x50534348, M_PSIG = 0x50534947, M_STRE = 0x53545245, M_CHKS = 0x43484B53;

int ScalarSA(uint8_t t, size_t& sz, size_t& al) {
    switch (t) {
    case 0: case 1: case 2: sz = al = 1; return 1;
    case 3: case 4: case 0x1e: sz = al = 2; return 1;
    case 5: case 6: case 7: case 0x0e: case 0x0f: sz = al = 4; return 1;
    case 8: sz = 8; al = 4; return 1;
    case 9: case 0x0a: case 0x14: case 0x15: sz = al = 16; return 1;
    case 0x20: sz = al = 8; return 1;
    }
    return 0;
}

struct Conv {
    bool srcG8, dstG8;
    std::vector<Info> src, dst; std::map<uint32_t, int> idx;
    std::vector<Blk> blocks; uint32_t rootId = 0;
    std::vector<int> state;
    std::vector<std::string> warns;
    struct BI { int kind = 0; int si = -1; size_t ss = 0, ds = 0; };
    std::vector<BI> bi;
    size_t PS() const { return srcG8 ? 8 : 4; }
    size_t PD() const { return dstG8 ? 8 : 4; }

    int Find(uint32_t n) const { auto it = idx.find(n); return it == idx.end() ? -1 : it->second; }

    void FieldSA(const Info& s, const Ent& e, size_t P, bool dstSide, size_t& sz, size_t& al) {
        if (ScalarSA(e.type, sz, al)) return;
        switch (e.type) {
        case 0x0d: sz = 2 * P; al = P;
            if (e.unk != 0) throw std::runtime_error("PSO: pointer array not supported");
            return;
        case 0x0b:
            if (e.unk == 0) { sz = e.ref >> 16; al = 1; return; }
            if (e.unk == 2 || e.unk == 7) { sz = al = 4; return; }
            throw std::runtime_error("PSO: unsupported string subtype (" + std::to_string(e.unk) + ")");
        case 0x0c: {
            int i = Find(e.ref); if (i < 0) throw std::runtime_error("PSO: nested structure without schema");
            if (dstSide) { Build(i); sz = dst[(size_t)i].size; al = (size_t)dst[(size_t)i].align; }
            else { sz = src[(size_t)i].size; al = (size_t)src[(size_t)i].align; }
            return;
        }
        }
        char b[64]; snprintf(b, sizeof b, "PSO: unsupported field type 0x%02x", e.type); throw std::runtime_error(b);
    }

    void Build(int i) {
        if (state[(size_t)i] == 2) return;
        if (state[(size_t)i] == 1) throw std::runtime_error("PSO: recursive structure");
        state[(size_t)i] = 1;
        const Info& s = src[(size_t)i]; Info d = s;
        if (!s.isEnum) {
            size_t P = PD();
            std::set<int> desc; for (auto& e : s.e) if (e.type == 0x0d) desc.insert((int)e.ref);
            int minoff = 1 << 30; for (size_t k = 0; k < s.e.size(); k++) if (!desc.count((int)k)) minoff = std::min(minoff, (int)s.e[k].off);
            bool vft = minoff != (1 << 30) && minoff > 0;
            size_t off = vft ? P : 0, mx = vft ? P : 1;
            for (size_t k = 0; k < d.e.size(); k++) {
                if (desc.count((int)k)) { d.e[k].off = 0; continue; }
                size_t sz, al; FieldSA(s, s.e[k], P, true, sz, al);
                off = (off + al - 1) / al * al; d.e[k].off = (uint16_t)off; off += sz; mx = std::max(mx, al);
            }
            d.size = (uint32_t)((off + mx - 1) / mx * mx); d.align = (int)mx;
        }
        dst[(size_t)i] = d; state[(size_t)i] = 2;
    }
    // alignment/size of the SOURCE structure (for element size)
    void SrcAlign() {
        for (size_t i = 0; i < src.size(); i++) {
            Info& s = src[i]; if (s.isEnum) continue;
            size_t P = PS(); std::set<int> desc; for (auto& e : s.e) if (e.type == 0x0d) desc.insert((int)e.ref);
            int minoff = 1 << 30; for (size_t k = 0; k < s.e.size(); k++) if (!desc.count((int)k)) minoff = std::min(minoff, (int)s.e[k].off);
            size_t mx = (minoff != (1 << 30) && minoff > 0) ? P : 1;
            for (size_t k = 0; k < s.e.size(); k++) {
                if (desc.count((int)k)) continue;
                const Ent& e = s.e[k]; size_t sz = 1, al = 1;
                if (e.type == 0x0c) { int j = Find(e.ref); if (j >= 0 && j < (int)i) al = (size_t)src[(size_t)j].align; else al = 4; }
                else if (e.type == 0x0d) al = P;
                else if (e.type == 0x0b) al = e.unk == 0 ? 1 : 4;
                else ScalarSA(e.type, sz, al);
                mx = std::max(mx, al);
            }
            s.align = (int)mx;
        }
    }

    uint32_t Remap(uint32_t p) {
        if (!p) return 0;
        uint32_t b = p & 0xFFF, off = p >> 12;
        if (!b || b > bi.size()) throw std::runtime_error("PSO: pointer to nonexistent block");
        const BI& k = bi[b - 1];
        if (!k.ss) return p;
        uint64_t idx = off / k.ss; uint64_t rem = off % k.ss;
        if (rem) throw std::runtime_error("PSO: interior pointer not supported");
        uint64_t no = idx * k.ds;
        if (no >= (1u << 20)) throw std::runtime_error("PSO: block too large");
        return (uint32_t)(no << 12) | b;
    }

    size_t ElemSrc(const Info& s, const Ent& e) {
        size_t sz = 0, al = 0;
        if (ScalarSA(e.type, sz, al)) return sz;
        if (e.type == 0x0c) { int i = Find(e.ref); if (i < 0) throw std::runtime_error("PSO: element without schema"); return src[(size_t)i].size; }
        throw std::runtime_error("PSO: unsupported array element type");
    }

    void ConvStruct(int si, const uint8_t* s, uint8_t* d) {
        Build(si);
        const Info& ss = src[(size_t)si]; const Info& ds = dst[(size_t)si];
        std::set<int> desc; for (auto& e : ss.e) if (e.type == 0x0d) desc.insert((int)e.ref);
        for (size_t k = 0; k < ss.e.size(); k++) {
            if (desc.count((int)k)) continue;
            const Ent& se = ss.e[k]; const Ent& de = ds.e[k];
            switch (se.type) {
            case 0x0b: memcpy(d + de.off, s + se.off, se.unk == 0 ? (se.ref >> 16) : 4); break;
            case 0x0c: { int j = Find(se.ref); ConvStruct(j, s + se.off, d + de.off); break; }
            case 0x0d: {
                uint32_t p = R32(s + se.off); size_t so = srcG8 ? 8 : 4, dof = dstG8 ? 8 : 4;
                WW32(d + de.off, Remap(p));
                memcpy(d + de.off + dof, s + se.off + so, 4);        // count + cap
                break;
            }
            default: { size_t sz, al; ScalarSA(se.type, sz, al); memcpy(d + de.off, s + se.off, sz); }
            }
        }
    }
};

} // namespace

bool LooksLikePsoBytes(const std::vector<uint8_t>& b) { return b.size() >= 8 && b[0] == 'P' && b[1] == 'S' && b[2] == 'I' && b[3] == 'N'; }

bool ConvertPso(const std::vector<uint8_t>& in, bool srcG8, bool dstG8, std::vector<uint8_t>& out, std::vector<std::string>& warnings, std::string& err) {
    try {
        // sections
        std::vector<Sec> secs; size_t o = 0;
        while (o + 8 <= in.size()) {
            uint32_t m = R32(&in[o]), l = R32(&in[o + 4]);
            if (l < 8 || o + l > in.size()) throw std::runtime_error("PSO: invalid section");
            secs.push_back({ m, std::vector<uint8_t>(in.begin() + o, in.begin() + o + l) }); o += l;
        }
        const Sec *psin = nullptr, *pmap = nullptr, *psch = nullptr, *psig = nullptr, *stre = nullptr;
        for (auto& s : secs) { if (s.magic == M_PSIN) psin = &s; else if (s.magic == M_PMAP) pmap = &s; else if (s.magic == M_PSCH) psch = &s; else if (s.magic == M_PSIG) psig = &s; else if (s.magic == M_STRE) stre = &s; }
        if (!psin || !pmap || !psch) throw std::runtime_error("PSO: PSIN/PMAP/PSCH sections missing");
        Conv c; c.srcG8 = srcG8; c.dstG8 = dstG8;
        // schema
        {
            const auto& d = psch->d; if (d.size() < 12) throw std::runtime_error("PSO: PSCH corto");
            uint32_t n = R32(&d[8]);
            if (12 + (size_t)n * 8 > d.size()) throw std::runtime_error("PSO: PSCH corto");
            for (uint32_t i = 0; i < n; i++) {
                uint32_t h = R32(&d[12 + i * 8]), off = R32(&d[16 + i * 8]);
                if (off + 4 > d.size()) throw std::runtime_error("PSO: schema out of range");
                uint32_t x = R32(&d[off]); Info e; e.name = h;
                if ((x >> 24) == 0) {
                    uint32_t cnt = x & 0xFFFF; e.unk = (uint8_t)((x >> 16) & 0xFF);
                    if (off + 12 + (size_t)cnt * 12 > d.size()) throw std::runtime_error("PSO: schema out of range");
                    e.size = R32(&d[off + 4]); e.unkC = R32(&d[off + 8]);
                    for (uint32_t k = 0; k < cnt; k++) {
                        const uint8_t* p = &d[off + 12 + k * 12]; Ent t; t.name = R32(p); t.type = p[4]; t.unk = p[5]; t.off = R16(p + 6); t.ref = R32(p + 8); e.e.push_back(t);
                    }
                } else {
                    e.isEnum = true; uint32_t cnt = x & 0xFFFFFF;
                    if (off + 4 + (size_t)cnt * 8 > d.size()) throw std::runtime_error("PSO: schema out of range");
                    for (uint32_t k = 0; k < cnt; k++) e.en.push_back({ R32(&d[off + 4 + k * 8]), R32(&d[off + 8 + k * 8]) });
                }
                c.idx[h] = (int)c.src.size(); c.src.push_back(std::move(e));
            }
            c.dst.resize(c.src.size()); c.state.assign(c.src.size(), 0);
            // source alignments in order (nested ones are defined before their use in the real files)
            c.SrcAlign();
            // second pass in case a nested one appears later
            c.SrcAlign();
        }
        // blocks
        {
            const auto& d = pmap->d; if (d.size() < 16) throw std::runtime_error("PSO: PMAP corto");
            c.rootId = R32(&d[8]); uint32_t n = R16(&d[12]);
            if (n == 0 || 16 + (size_t)n * 16 > d.size()) throw std::runtime_error("PSO: unsupported PMAP variant");
            for (uint32_t i = 0; i < n; i++) {
                const uint8_t* p = &d[16 + i * 16]; Blk b; b.name = R32(p); uint32_t off = R32(p + 4), len = R32(p + 12);
                if ((size_t)off + len > psin->d.size()) throw std::runtime_error("PSO: block outside PSIN");
                b.d.assign(psin->d.begin() + off, psin->d.begin() + off + len); c.blocks.push_back(std::move(b));
            }
        }
        for (size_t i = 0; i < c.src.size(); i++) c.Build((int)i);
        c.bi.assign(c.blocks.size(), Conv::BI());
        for (size_t i = 0; i < c.blocks.size(); i++) {
            uint32_t n = c.blocks[i].name; int si = c.Find(n);
            if (si >= 0 && !c.src[(size_t)si].isEnum) { c.bi[i].kind = 1; c.bi[i].si = si; c.bi[i].ss = c.src[(size_t)si].size; c.bi[i].ds = c.dst[(size_t)si].size; }
            else if (n < 0x100) { size_t sz, al; if (!ScalarSA((uint8_t)n, sz, al)) throw std::runtime_error("PSO: scalar block of unsupported type"); c.bi[i].kind = 2; c.bi[i].ss = c.bi[i].ds = sz; }
            else throw std::runtime_error("PSO: block without schema");
        }
        // converted data
        std::vector<Blk> nb(c.blocks.size());
        for (size_t i = 0; i < c.blocks.size(); i++) {
            const auto& k = c.bi[i]; nb[i].name = c.blocks[i].name;
            size_t n = c.blocks[i].d.size() / k.ss;
            if (c.blocks[i].d.size() % k.ss) warnings.push_back("PSO: block not a multiple of the element size");
            nb[i].d.assign(n * k.ds, 0);
            for (size_t e = 0; e < n; e++) {
                if (k.kind == 1) c.ConvStruct(k.si, &c.blocks[i].d[e * k.ss], &nb[i].d[e * k.ds]);
                else memcpy(&nb[i].d[e * k.ds], &c.blocks[i].d[e * k.ss], k.ds);
            }
        }
        // PSIN
        std::vector<uint8_t> psinOut; P32(psinOut, M_PSIN); P32(psinOut, 0); P32(psinOut, 0x70707070); P32(psinOut, 0x70707070);
        std::vector<uint32_t> offs;
        for (auto& b : nb) {
            while (psinOut.size() % 16) psinOut.push_back(0x70);
            offs.push_back((uint32_t)psinOut.size()); psinOut.insert(psinOut.end(), b.d.begin(), b.d.end());
        }
        while (psinOut.size() % 4) psinOut.push_back(0);
        W32(psinOut, 4, (uint32_t)psinOut.size());
        // PMAP
        std::vector<uint8_t> pm; P32(pm, M_PMAP); P32(pm, 16 + 16 * (uint32_t)nb.size()); P32(pm, c.rootId);
        pm.push_back(0); pm.push_back((uint8_t)nb.size()); pm.push_back(0x70); pm.push_back(0x70);
        if (nb.size() > 255) { pm[pm.size() - 4] = (uint8_t)(nb.size() >> 8); }
        for (size_t i = 0; i < nb.size(); i++) { P32(pm, nb[i].name); P32(pm, offs[i]); P32(pm, 0); P32(pm, (uint32_t)nb[i].d.size()); }
        // PSCH
        std::vector<uint8_t> bodies; std::vector<uint32_t> boff;
        size_t n = c.dst.size();
        for (size_t i = 0; i < n; i++) {
            const Info& d = c.dst[i]; boff.push_back((uint32_t)(12 + 8 * n + bodies.size()));
            if (!d.isEnum) {
                P32(bodies, ((uint32_t)d.unk << 16) | (uint32_t)d.e.size()); P32(bodies, d.size); P32(bodies, d.unkC);
                for (auto& e : d.e) { P32(bodies, e.name); bodies.push_back(e.type); bodies.push_back(e.unk); bodies.push_back(e.off >> 8); bodies.push_back((uint8_t)e.off); P32(bodies, e.ref); }
            } else {
                P32(bodies, (1u << 24) | (uint32_t)d.en.size());
                for (auto& e : d.en) { P32(bodies, e.first); P32(bodies, e.second); }
            }
        }
        std::vector<uint8_t> ps; P32(ps, M_PSCH); P32(ps, (uint32_t)(12 + 8 * n + bodies.size())); P32(ps, (uint32_t)n);
        for (size_t i = 0; i < n; i++) { P32(ps, c.dst[i].name); P32(ps, boff[i]); }
        ps.insert(ps.end(), bodies.begin(), bodies.end());
        // assembly
        out = psinOut; out.insert(out.end(), pm.begin(), pm.end()); out.insert(out.end(), ps.begin(), ps.end());
        // PSIG: one signature per schema entry; if the layout changes, the signature is invalidated
        if (psig) {
            std::vector<uint8_t> g = psig->d;
            size_t cnt = (g.size() - 8) / 4;
            if (cnt == n) for (size_t i = 0; i < n; i++) {
                bool same = c.src[i].isEnum ? true : (c.src[i].size == c.dst[i].size);
                if (same && !c.src[i].isEnum) for (size_t k = 0; k < c.src[i].e.size(); k++) if (c.src[i].e[k].off != c.dst[i].e[k].off) same = false;
                if (!same) { uint32_t v = R32(&g[8 + i * 4]) ^ 0xA5A5A5A5u; WW32(&g[8 + i * 4], v); }
            }
            out.insert(out.end(), g.begin(), g.end());
        }
        if (stre) out.insert(out.end(), stre->d.begin(), stre->d.end());
        for (auto& s : secs) if (s.magic != M_PSIN && s.magic != M_PMAP && s.magic != M_PSCH && s.magic != M_PSIG && s.magic != M_STRE && s.magic != M_CHKS) out.insert(out.end(), s.d.begin(), s.d.end());
        if (dstG8 && stre) {         // PC .ymt files carry CHKS (joaat of the whole file with FileSize=0 and Checksum=0)
            std::vector<uint8_t> ck; P32(ck, M_CHKS); P32(ck, 0x14); P32(ck, 0); P32(ck, 0); P32(ck, 0x79707070);
            std::vector<uint8_t> all = out; all.insert(all.end(), ck.begin(), ck.end());
            uint32_t h = 0x3FAC7125u;
            for (uint8_t b : all) { h += (uint32_t)(int32_t)(int8_t)b; h += h << 10; h ^= h >> 6; }
            h += h << 3; h ^= h >> 11; h += h << 15;
            W32(ck, 8, (uint32_t)(out.size() + ck.size())); W32(ck, 12, h);
            out.insert(out.end(), ck.begin(), ck.end());
        }
        for (auto& w : c.warns) warnings.push_back(w);
        return true;
    } catch (const std::exception& e) { err = e.what(); return false; }
}

} // namespace gtac::gen8
