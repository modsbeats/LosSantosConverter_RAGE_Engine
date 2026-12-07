// NavConv.cpp - GTAConverter. See NavConv.h.
// NavMesh (CodeWalker: Nav.cs). Gen8 verified against navmesh[195][27].ynv and CodeWalker's NavMesh class; Gen7 verified
// against navmesh[162][42].xnv (Xbox 360; the TotalBytes matches exactly with Gen7 sizes -> verts 6, indices 2, edges 8, polygons 40,
// sector 64 + data 16 + ids*2 + points*8, portals 28).
//   Gen7 root 0x130: 00 vft | 04 pgBase | 08 flags | 0C ver | 10 matrix(64) | 50 AABBSize(12)+NaN | 60 verts | 68 indices | 6C edges
//        70 nIdx | 74 AdjAreaIDs{count,32 u32} | F8 polys | FC sector | 100 portals | 104 links | 108 nVert | 10C nPoly | 110 areaID
//        114 totalBytes | 118 nPoints | 11C nPortals | 120 nLinks | 128 version2
//   Gen8 root 0x170: 00 vft | 08 pgBase | 10 flags | 14 ver | 20 matrix | 60 AABBSize | 70 verts | 80 indices | 88 edges | 90 nIdx
//        94 AdjAreaIDs | 118 polys | 120 sector | 128 portals | 130 links | 138 nVert | 13C nPoly | 140 areaID | 144 total | 148 nPoints
//        14C nPortals | 150 nLinks | 160 version2
//   List (vft, count, parts{ptr,count}, offsets): Gen7 0x20 / Gen8 0x30; Gen7 part 8 bytes / Gen8 16 bytes.
//   Gen7 polygon (40): IndexFlags u16 | PolyFlags0 u16 | AreaID u16 | IndexID u16 | 8 zeros | AABB 6xs16 | Flags1 u32 | Flags2 4 raw bytes | PartFlags u32
//   Gen8 polygon (48): PolyFlags0 | IndexFlags | IndexID | AreaID | 16 zeros | AABB | Flags1 | Flags2 | PartFlags
#include "NavConv.h"
#include "Gen8Resource.h"
#include "Gen7Builder.h"
#include <cstring>
#include <functional>
#include <memory>
#include <stdexcept>

namespace gtac::gen8 {
namespace {

struct Src {
    const std::vector<uint8_t>& s; bool be;
    void chk(size_t o, size_t n) const { if (o + n > s.size() || o + n < o) throw std::runtime_error("NavMesh: read out of range"); }
    uint8_t u8(size_t o) const { chk(o, 1); return s[o]; }
    uint16_t u16(size_t o) const { chk(o, 2); const uint8_t* p = &s[o]; return be ? (uint16_t)((p[0] << 8) | p[1]) : (uint16_t)((p[1] << 8) | p[0]); }
    uint32_t u32(size_t o) const { chk(o, 4); const uint8_t* p = &s[o]; return be ? ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3] : ((uint32_t)p[3] << 24) | (p[2] << 16) | (p[1] << 8) | p[0]; }
    size_t ptr(size_t o) const {
        uint32_t v = u32(o);
        if (!be && u32(o + 4)) throw std::runtime_error("NavMesh: Gen8 pointer with high bits");
        if (!v) return 0;
        if ((v >> 28) != 5) throw std::runtime_error("NavMesh: pointer outside the system block");
        return v & 0x0FFFFFFF;
    }
};

struct Poly { uint16_t flags0 = 0, indexFlags = 0, indexID = 0, areaID = 0; int16_t aabb[6] = {}; uint32_t flags1 = 0, partFlags = 0; uint8_t flags2[4] = {}; };
struct Node {
    float mn[3] = {}, mx[3] = {}; int16_t cell[6] = {};
    bool hasData = false; uint32_t startID = 0; std::vector<uint16_t> polyIDs; std::vector<uint16_t> pts;   // pts: 4 u16 per point (x,y,z,raw angle|type<<8)
    std::unique_ptr<Node> sub[4];
};
struct Portal { uint8_t type = 0, angle = 0; uint16_t w[12] = {}; uint32_t area = 0; };
struct Nav {
    uint32_t flags = 0, ver1 = 0x10011, ver2 = 0, areaID = 0;
    float matrix[16] = {}; float aabbSize[3] = {}; uint32_t adj[33] = {};
    std::vector<uint16_t> verts;                    // 3 per vertex
    std::vector<uint16_t> idx;
    std::vector<uint32_t> edges;                    // 2 per edge
    std::vector<Poly> polys;
    std::unique_ptr<Node> root;
    std::vector<Portal> portals; std::vector<uint16_t> links;
};

float F(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
uint32_t U(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

struct ListRd { std::vector<uint8_t> raw; size_t n = 0; };

// Reads a list (all the parts concatenated) of elements of `esz` bytes into a raw vector (without swapping).
std::vector<uint8_t> ReadList(const Src& r, size_t L, size_t esz, size_t& count) {
    std::vector<uint8_t> out;
    if (!L) { count = 0; return out; }
    size_t k = r.be ? 4 : 8;
    size_t n = r.u32(L + (r.be ? 4 : 8)), pp = r.ptr(L + (r.be ? 8 : 0x10)), pc = r.u32(L + (r.be ? 0x10 : 0x20));
    size_t got = 0;
    if (pc > 4096) throw std::runtime_error("NavMesh: too many list parts");
    for (size_t i = 0; i < pc; i++) {
        size_t pe = pp + i * (k * 2 + (r.be ? 0 : 0));
        size_t stride = r.be ? 8 : 16;
        pe = pp + i * stride;
        size_t ptr = r.ptr(pe), c = r.u32(pe + (r.be ? 4 : 8));
        if (c && !ptr) throw std::runtime_error("NavMesh: part without pointer");
        r.chk(ptr, c * esz);
        out.insert(out.end(), r.s.begin() + ptr, r.s.begin() + ptr + c * esz);
        got += c;
    }
    if (got != n) throw std::runtime_error("NavMesh: the sum of the parts does not match the list count");
    count = n; return out;
}

void ReadNode(const Src& r, size_t o, Node& nd, int depth) {
    if (depth > 24) throw std::runtime_error("NavMesh: sector tree too deep");
    for (int i = 0; i < 3; i++) { nd.mn[i] = F(r.u32(o + i * 4)); nd.mx[i] = F(r.u32(o + 16 + i * 4)); }
    for (int i = 0; i < 6; i++) nd.cell[i] = (int16_t)r.u16(o + 32 + i * 2);
    size_t k = r.be ? 4 : 8;
    size_t dp = r.ptr(o + 44);
    size_t sp[4]; for (int i = 0; i < 4; i++) sp[i] = r.ptr(o + 44 + k * (1 + i));
    if (dp) {
        nd.hasData = true;
        size_t np, nq, pidp, ptp;
        if (r.be) { nd.startID = r.u32(dp); pidp = r.ptr(dp + 4); ptp = r.ptr(dp + 8); np = r.u16(dp + 0xC); nq = r.u16(dp + 0xE); }
        else { nd.startID = r.u32(dp); pidp = r.ptr(dp + 8); ptp = r.ptr(dp + 0x10); np = r.u16(dp + 0x18); nq = r.u16(dp + 0x1A); }
        if (np) { if (!pidp) throw std::runtime_error("NavMesh: sector without PolyIDs"); r.chk(pidp, np * 2); for (size_t i = 0; i < np; i++) nd.polyIDs.push_back(r.u16(pidp + i * 2)); }
        if (nq) { if (!ptp) throw std::runtime_error("NavMesh: sector without points"); r.chk(ptp, nq * 8); for (size_t i = 0; i < nq; i++) { for (int c = 0; c < 3; c++) nd.pts.push_back(r.u16(ptp + i * 8 + c * 2)); nd.pts.push_back((uint16_t)(r.u8(ptp + i * 8 + 6) | (r.u8(ptp + i * 8 + 7) << 8))); } }
    }
    for (int i = 0; i < 4; i++) if (sp[i]) { nd.sub[i].reset(new Node()); ReadNode(r, sp[i], *nd.sub[i], depth + 1); }
}

void Read(const std::vector<uint8_t>& sys, bool be, Nav& n) {
    Src r{ sys, be };
    auto H = [&](size_t g7, size_t g8) { return be ? g7 : g8; };
    n.flags = r.u32(H(8, 0x10)); n.ver1 = r.u32(H(0xC, 0x14));
    size_t mo = H(0x10, 0x20); for (int i = 0; i < 16; i++) n.matrix[i] = F(r.u32(mo + i * 4));
    size_t ao = H(0x50, 0x60); for (int i = 0; i < 3; i++) n.aabbSize[i] = F(r.u32(ao + i * 4));
    size_t adj = H(0x74, 0x94); for (int i = 0; i < 33; i++) n.adj[i] = r.u32(adj + i * 4);
    size_t cnt = H(0x108, 0x138);
    size_t nv = r.u32(cnt), np = r.u32(cnt + 4);
    n.areaID = r.u32(cnt + 8);
    n.ver2 = r.u32(H(0x128, 0x160));
    size_t pv = r.ptr(H(0x60, 0x70)), pi = r.ptr(H(0x68, 0x80)), pe = r.ptr(H(0x6C, 0x88)), pp = r.ptr(H(0xF8, 0x118)), ps = r.ptr(H(0xFC, 0x120));
    size_t ppo = r.ptr(H(0x100, 0x128)), pl = r.ptr(H(0x104, 0x130));
    size_t nportals = r.u32(cnt + 0x14), nlinks = r.u32(cnt + 0x18);
    size_t c;
    { auto raw = ReadList(r, pv, 6, c); if (c != nv) throw std::runtime_error("NavMesh: inconsistent vertex count"); for (size_t i = 0; i < c * 3; i++) n.verts.push_back(r.be ? (uint16_t)((raw[i * 2] << 8) | raw[i * 2 + 1]) : (uint16_t)((raw[i * 2 + 1] << 8) | raw[i * 2])); }
    { auto raw = ReadList(r, pi, 2, c); for (size_t i = 0; i < c; i++) n.idx.push_back(r.be ? (uint16_t)((raw[i * 2] << 8) | raw[i * 2 + 1]) : (uint16_t)((raw[i * 2 + 1] << 8) | raw[i * 2])); }
    { auto raw = ReadList(r, pe, 8, c); Src t{ raw, be }; for (size_t i = 0; i < c * 2; i++) n.edges.push_back(t.u32(i * 4)); }
    { size_t esz = be ? 40 : 48; auto raw = ReadList(r, pp, esz, c); if (c != np) throw std::runtime_error("NavMesh: inconsistent polygon count"); Src t{ raw, be };
      for (size_t i = 0; i < c; i++) {
          size_t o = i * esz; Poly p;
          if (be) { p.indexFlags = t.u16(o); p.flags0 = t.u16(o + 2); p.areaID = t.u16(o + 4); p.indexID = t.u16(o + 6); o += 8 - 8; for (int k = 0; k < 6; k++) p.aabb[k] = (int16_t)t.u16(o + 16 + k * 2); p.flags1 = t.u32(o + 28); memcpy(p.flags2, &raw[o + 32], 4); p.partFlags = t.u32(o + 36); }
          else { p.flags0 = t.u16(o); p.indexFlags = t.u16(o + 2); p.indexID = t.u16(o + 4); p.areaID = t.u16(o + 6); for (int k = 0; k < 6; k++) p.aabb[k] = (int16_t)t.u16(o + 0x18 + k * 2); p.flags1 = t.u32(o + 0x24); memcpy(p.flags2, &raw[o + 0x28], 4); p.partFlags = t.u32(o + 0x2C); }
          n.polys.push_back(p);
      } }
    if (ps) { n.root.reset(new Node()); ReadNode(r, ps, *n.root, 0); }
    if (nportals) {
        if (!ppo) throw std::runtime_error("NavMesh: portals without pointer");
        r.chk(ppo, nportals * 28);
        for (size_t i = 0; i < nportals; i++) { Portal p; size_t o = ppo + i * 28; p.type = r.u8(o); p.angle = r.u8(o + 1); p.w[0] = r.u16(o + 2); for (int k = 0; k < 6; k++) p.w[1 + k] = r.u16(o + 4 + k * 2); for (int k = 0; k < 4; k++) p.w[7 + k] = r.u16(o + 16 + k * 2); p.area = r.u32(o + 24); n.portals.push_back(p); }
    }
    if (nlinks) { if (!pl) throw std::runtime_error("NavMesh: links without pointer"); r.chk(pl, nlinks * 2); for (size_t i = 0; i < nlinks; i++) n.links.push_back(r.u16(pl + i * 2)); }
}

// ---- consistency validation (indices within range) ----
void Validate(const Nav& n, std::vector<std::string>& w) {
    for (const Poly& p : n.polys) {
        size_t cnt = p.indexFlags >> 5;
        if ((size_t)p.indexID + cnt > n.idx.size()) { w.push_back("NavMesh: a polygon points outside the index list."); break; }
    }
    for (uint16_t i : n.idx) if ((size_t)i * 1 >= n.verts.size() / 3) { w.push_back("NavMesh: an index points to a nonexistent vertex."); break; }
}

// byte count as in NavMesh.UpdateCounts (with sizes of the target platform)
void Counts(const Nav& n, bool g8, uint32_t& total, uint32_t& points) {
    uint64_t t = 0; uint32_t pc = 0;
    std::vector<const Node*> st; if (n.root) st.push_back(n.root.get());
    while (!st.empty()) {
        const Node* s = st.back(); st.pop_back();
        t += g8 ? 96 : 64;
        if (s->hasData) { t += (g8 ? 32 : 16) + s->polyIDs.size() * 2 + (s->pts.size() / 4) * 8; pc += (uint32_t)(s->pts.size() / 4); }
        for (int i = 0; i < 4; i++) if (s->sub[i]) st.push_back(s->sub[i].get());
    }
    t += n.verts.size() / 3 * 6 + n.idx.size() * 2 + n.edges.size() / 2 * 8 + n.polys.size() * (g8 ? 48 : 40) + n.portals.size() * 28;
    total = (uint32_t)t; points = pc;
}

// ---- generic writer: abstracts Gen7 Builder / Gen8 Gen8Writer ----
struct Out {
    virtual ~Out() {}
    virtual int Alloc(size_t n) = 0;
    virtual void U8(int h, size_t o, uint8_t v) = 0;
    virtual void U16(int h, size_t o, uint16_t v) = 0;
    virtual void U32(int h, size_t o, uint32_t v) = 0;
    virtual void P(int h, size_t o, int t) = 0;
};
struct Out7 : Out {
    Builder& B; Out7(Builder& b) : B(b) {}
    int Alloc(size_t n) override { return B.New(false, n, 16); }
    void U8(int h, size_t o, uint8_t v) override { B.U8(h, o, v); }
    void U16(int h, size_t o, uint16_t v) override { B.U16(h, o, v); }
    void U32(int h, size_t o, uint32_t v) override { B.U32(h, o, v); }
    void P(int h, size_t o, int t) override { B.P(h, o, t); }
};
struct Out8 : Out {
    Gen8Writer& W; std::vector<size_t> off; Out8(Gen8Writer& w) : W(w) {}
    int Alloc(size_t n) override { off.push_back(W.Alloc(n, 16)); return (int)off.size() - 1; }
    void U8(int h, size_t o, uint8_t v) override { W.PackU8(off[h] + o, v); }
    void U16(int h, size_t o, uint16_t v) override { W.PackU16(off[h] + o, v); }
    void U32(int h, size_t o, uint32_t v) override { W.PackU32(off[h] + o, v); }
    void P(int h, size_t o, int t) override { W.PackU64(off[h] + o, Gen8Writer::SYS_TAG | off[t]); }
};

struct Lists { int h; };

int WriteList(Out& o, bool g8, uint32_t vft, size_t esz, size_t count, const std::function<void(int blk, size_t pos, size_t i)>& put) {
    int L = o.Alloc(g8 ? 0x30 : 0x20);
    o.U32(L, 0, vft);
    if (g8) { o.U32(L, 4, 1); o.U32(L, 8, (uint32_t)count); } else o.U32(L, 4, (uint32_t)count);
    size_t per = std::max<size_t>(1, 16384 / esz);
    size_t parts = count ? (count + per - 1) / per : 0;
    if (!parts) return L;
    int pa = o.Alloc(parts * (g8 ? 16 : 8)), oa = o.Alloc(parts * 4);
    for (size_t p = 0; p < parts; p++) {
        size_t first = p * per, c = std::min(per, count - first);
        int blk = o.Alloc(c * esz);
        for (size_t i = 0; i < c; i++) put(blk, i * esz, first + i);
        o.P(pa, p * (g8 ? 16 : 8), blk); o.U32(pa, p * (g8 ? 16 : 8) + (g8 ? 8 : 4), (uint32_t)c);
        o.U32(oa, p * 4, (uint32_t)first);
    }
    if (g8) { o.P(L, 0x10, pa); o.P(L, 0x18, oa); o.U32(L, 0x20, (uint32_t)parts); }
    else { o.P(L, 8, pa); o.P(L, 0xC, oa); o.U32(L, 0x10, (uint32_t)parts); }
    return L;
}

int WriteNode(Out& o, bool g8, const Node& nd) {
    int s = o.Alloc(g8 ? 96 : 64);
    for (int i = 0; i < 3; i++) { o.U32(s, i * 4, U(nd.mn[i])); o.U32(s, 16 + i * 4, U(nd.mx[i])); }
    o.U32(s, 12, 0x7F800001u); o.U32(s, 28, 0x7F800001u);
    for (int i = 0; i < 6; i++) o.U16(s, 32 + i * 2, (uint16_t)nd.cell[i]);
    size_t k = g8 ? 8 : 4;
    if (nd.hasData) {
        int d = o.Alloc(g8 ? 32 : 16);
        o.U32(d, 0, nd.startID);
        size_t np = nd.polyIDs.size(), nq = nd.pts.size() / 4;
        if (np) { int b = o.Alloc(np * 2); for (size_t i = 0; i < np; i++) o.U16(b, i * 2, nd.polyIDs[i]); o.P(d, g8 ? 8 : 4, b); }
        if (nq) { int b = o.Alloc(nq * 8); for (size_t i = 0; i < nq; i++) { for (int c = 0; c < 3; c++) o.U16(b, i * 8 + c * 2, nd.pts[i * 4 + c]); o.U8(b, i * 8 + 6, nd.pts[i * 4 + 3] & 0xFF); o.U8(b, i * 8 + 7, nd.pts[i * 4 + 3] >> 8); } o.P(d, g8 ? 0x10 : 8, b); }
        o.U16(d, g8 ? 0x18 : 0xC, (uint16_t)np); o.U16(d, g8 ? 0x1A : 0xE, (uint16_t)nq);
        o.P(s, 44, d);
    }
    for (int i = 0; i < 4; i++) if (nd.sub[i]) { int c = WriteNode(o, g8, *nd.sub[i]); o.P(s, 44 + k * (1 + i), c); }
    return s;
}

// Returns the handle of the root and the one of the pgBase block.
void WriteNav(Out& o, bool g8, const Nav& n, int& root, int& pages, std::vector<std::string>& warnings) {
    auto H = [&](size_t g7, size_t g78) { return g8 ? g78 : g7; };
    // root and pgBase first (the root must be the first block)
    root = o.Alloc(g8 ? 0x170 : 0x130);
    pages = o.Alloc(0x10);
    o.U32(root, 0, g8 ? 0x4061e7e8u : 0x287e8400u); if (g8) o.U32(root, 4, 1);
    o.P(root, g8 ? 8 : 4, pages);
    o.U32(root, H(8, 0x10), n.flags); o.U32(root, H(0xC, 0x14), n.ver1);
    for (int i = 0; i < 16; i++) o.U32(root, H(0x10, 0x20) + i * 4, U(n.matrix[i]));
    for (int i = 0; i < 3; i++) o.U32(root, H(0x50, 0x60) + i * 4, U(n.aabbSize[i]));
    o.U32(root, H(0x5C, 0x6C), g8 ? 0x7F800001u : 0x7FC00001u);   // Xbox 360 stores the "quiet" NaN
    for (int i = 0; i < 33; i++) o.U32(root, H(0x74, 0x94) + i * 4, n.adj[i]);
    size_t nv = n.verts.size() / 3, ne = n.edges.size() / 2;
    static const uint32_t V7[4] = { 0xf87e8400u, 0xe87e8400u, 0xf07e8400u, 0xe07e8400u }, V8[4] = { 0x4061e8f8u, 0x4061e8d8u, 0x4061e8e8u, 0x4061e8c8u };
    const uint32_t* V = g8 ? V8 : V7;
    int lv = WriteList(o, g8, V[0], 6, nv, [&](int b, size_t p, size_t i) { for (int c = 0; c < 3; c++) o.U16(b, p + c * 2, n.verts[i * 3 + c]); });
    int li = WriteList(o, g8, V[1], 2, n.idx.size(), [&](int b, size_t p, size_t i) { o.U16(b, p, n.idx[i]); });
    int le = WriteList(o, g8, V[2], 8, ne, [&](int b, size_t p, size_t i) { o.U32(b, p, n.edges[i * 2]); o.U32(b, p + 4, n.edges[i * 2 + 1]); });
    size_t pz = g8 ? 48 : 40;
    int lp = WriteList(o, g8, V[3], pz, n.polys.size(), [&](int b, size_t p, size_t i) {
        const Poly& q = n.polys[i];
        if (g8) { o.U16(b, p, q.flags0); o.U16(b, p + 2, q.indexFlags); o.U16(b, p + 4, q.indexID); o.U16(b, p + 6, q.areaID); }
        else { o.U16(b, p, q.indexFlags); o.U16(b, p + 2, q.flags0); o.U16(b, p + 4, q.areaID); o.U16(b, p + 6, q.indexID); }
        size_t a = g8 ? 0x18 : 16; for (int c = 0; c < 6; c++) o.U16(b, p + a + c * 2, (uint16_t)q.aabb[c]);
        size_t f = g8 ? 0x24 : 28; o.U32(b, p + f, q.flags1); for (int c = 0; c < 4; c++) o.U8(b, p + f + 4 + c, q.flags2[c]); o.U32(b, p + f + 8, q.partFlags);
    });
    o.P(root, H(0x60, 0x70), lv); o.P(root, H(0x68, 0x80), li); o.P(root, H(0x6C, 0x88), le); o.P(root, H(0xF8, 0x118), lp);
    o.U32(root, H(0x70, 0x90), (uint32_t)n.idx.size());
    if (n.root) o.P(root, H(0xFC, 0x120), WriteNode(o, g8, *n.root));
    if (!n.portals.empty()) {
        int b = o.Alloc(n.portals.size() * 28);
        for (size_t i = 0; i < n.portals.size(); i++) { const Portal& p = n.portals[i]; size_t q = i * 28; o.U8(b, q, p.type); o.U8(b, q + 1, p.angle); o.U16(b, q + 2, p.w[0]); for (int k = 0; k < 6; k++) o.U16(b, q + 4 + k * 2, p.w[1 + k]); for (int k = 0; k < 4; k++) o.U16(b, q + 16 + k * 2, p.w[7 + k]); o.U32(b, q + 24, p.area); }
        o.P(root, H(0x100, 0x128), b);
    }
    if (!n.links.empty()) { int b = o.Alloc(n.links.size() * 2); for (size_t i = 0; i < n.links.size(); i++) o.U16(b, i * 2, n.links[i]); o.P(root, H(0x104, 0x130), b); }
    uint32_t total, points; Counts(n, g8, total, points);
    size_t c = H(0x108, 0x138);
    o.U32(root, c, (uint32_t)nv); o.U32(root, c + 4, (uint32_t)n.polys.size()); o.U32(root, c + 8, n.areaID); o.U32(root, c + 12, total);
    o.U32(root, c + 16, points); o.U32(root, c + 20, (uint32_t)n.portals.size()); o.U32(root, c + 24, (uint32_t)n.links.size());
    o.U32(root, H(0x128, 0x160), n.ver2);
    (void)warnings;
}

} // namespace

bool ConvertNavGen7ToGen8(const gtac::Rsc7File& f, std::vector<uint8_t>& outFile, std::vector<std::string>& warnings, std::string& err) {
    try {
        Nav n; Read(f.Physical, true, n); Validate(n, warnings);
        Gen8Writer w(0);
        Out8 o(w);
        int root, pages; WriteNav(o, true, n, root, pages, warnings);
        Gen8Writer::Paged pg; std::string e2;
        if (!w.Finalize(pg, o.off[pages], e2)) { err = "Gen8: " + e2; return false; }
        outFile = BuildRsc7Gen8Paged(pg, 2);
        return true;
    } catch (const std::exception& e) { err = e.what(); return false; }
}

bool ConvertNavGen8ToGen7(const gtac::Rsc7File& f, bool ps3, gtac::Rsc7File& out, std::vector<std::string>& warnings, std::string& err) {
    try {
        Nav n; Read(f.Physical, false, n); Validate(n, warnings);
        Builder B(true);
        Out7 o(B);
        int root, pages; WriteNav(o, false, n, root, pages, warnings);
        B.pageInfoBlk = pages;
        uint32_t fp = 0, fv = 0; std::string e2;
        if (!B.Layout(8192, fp, fv, e2)) { err = "Gen7: " + e2; return false; }
        out = gtac::Rsc7File{};
        out.SourcePlatform = ps3 ? gtac::Platform::Cell : gtac::Platform::Xenon;
        B.Emit(out.Physical, out.Virtual);
        out.Header.Version = 2;
        out.Header.FlagsPhys = fp;
        out.Header.FlagsVirt = fv | (2u << 28);
        return true;
    } catch (const std::exception& e) { err = e.what(); return false; }
}

} // namespace gtac::gen8
