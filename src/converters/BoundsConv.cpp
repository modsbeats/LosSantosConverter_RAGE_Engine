// BoundsConv.cpp - GTAConverter
//
// Layouts (Gen7 big endian / Gen8 little endian offsets), deduced from real
// files: v_apart_midspaz.xbn, ped_props.xbd, w_ar_carbinerifle.xdr, csb_bride.xld,
// ap1_02_3.cbn (2013) and apa_ch2_04_mansion_furniture_1.ybn, ped_props.ybd,
// uppr_000_u.yld (Gen8), cross-checked with CodeWalker (Bounds.cs).
//
// Common header    Gen7   Gen8
//   VFT              +0     +0
//   pgBase ptr       +4     +8   (root only; children 0)
//   type             +8     +0x10 ; +9/+0xA = u11/u12 ; radius +0xC / +0x14
//   BoxMax          +0x10  +0x20 ; margin +0x1C/+0x2C ; BoxMin +0x20/+0x30
//   unk3C           +0x2C  +0x3C ; BoxCenter +0x30/+0x40 ; mat/proc/room/flags +0x3C/+0x4C
//   SphereCenter    +0x40  +0x50 ; polyFlags,matColour,u16 +0x4C/+0x5C
//   inertia         +0x50  +0x60 ; volume +0x5C/+0x6C ; size 0x60 / 0x70
// Box = header ; Capsule = header + 16 bytes (0x70 / 0x80).
// BVH geometry (type 8): Gen7 0xE0, Gen8 0x150 (offsets in the code).
// Composite: Gen7 0x80, Gen8 0xB0.
#include <cstdio>
#include "BoundsConv.h"
#include "Gen8Resource.h"
#include "Gen7Builder.h"
#include "../Endian.h"
#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace gtac::gen8 {

namespace {

constexpr size_t NPOS = (size_t)-1;

// ---- Known VFTs ------------------------------------------------------------
const uint8_t V7_COMPOSITE[4] = { 0x04, 0x20, 0x8b, 0x00 };
const uint8_t V7_BVHGEOM[4]   = { 0x7c, 0x4a, 0x8b, 0x00 };
const uint8_t V7_BOX_CHILD[4] = { 0x24, 0x3f, 0x8b, 0x00 };   // box inside a composite
const uint8_t V7_BOX_TOP[4]   = { 0x8c, 0xf8, 0x89, 0x00 };   // standalone box (ped_props.xbd)
const uint8_t V7_CAPSULE[4]   = { 0xac, 0x3f, 0x8b, 0x00 };
const uint8_t V7_DICT[4]      = { 0x18, 0x45, 0x80, 0x00 };
constexpr uint32_t V8_COMPOSITE = 0x4062bac8u, V8_BVHGEOM = 0x4062fae8u, V8_BOX = 0x4062bd48u,
                   V8_CAPSULE = 0x4062dea8u, V8_DICT = 0x405715a0u;

bool Supported(uint8_t t, bool g8src = false) {
    // Sphere (0) and cylinder (13): their Gen7 VFT is not known -> they are not written on Xbox 360.
    if (t == 0 || t == 13) return !g8src;
    return t == 1 || t == 3 || t == 4 || t == 8 || t == 10 || t == 12;
}
bool HasExt(uint8_t t) { return t == 1 || t == 12 || t == 13; }
bool IsGeom(uint8_t t) { return t == 4 || t == 8; }
const char* TypeName(uint8_t t) {
    switch (t) { case 0: return "Sphere"; case 1: return "Capsule"; case 3: return "Box"; case 4: return "Geometry";
        case 8: return "GeometryBVH"; case 10: return "Composite"; case 12: return "Disc"; case 13: return "Cylinder"; case 15: return "Cloth"; }
    return "?";
}

// ---- Polygons: Gen7 (BE) <-> Gen8 (LE) ------------------------------------
// Triangle: f32, 6 x u16. Sphere: u16,u16,f32,u32,u32. Capsule/Cylinder:
// u16,u16,f32,u16,u16,u32. Box: u32, 4 x s16, u32.
// The type is the 3 low bits of the first LE byte (in BE: byte 3 for triangle and
// box, byte 1 for sphere/capsule/cylinder).
struct Fld { int off, size; };
const Fld* Layout(int type, int& n) {
    static const Fld tri[] = { {0,4},{4,2},{6,2},{8,2},{10,2},{12,2},{14,2} };
    // The first word (type in the 3 low bits + index in the high half for
    // sphere/capsule/cylinder) is ALWAYS a u32: OpenIV (Xbox 360) reads the type from
    // byte 3 and the index from the u16 at +0 (verified with OpenIV's error when opening a
    // cylinder written as u16+u16).
    static const Fld sph[] = { {0,4},{4,4},{8,4},{12,4} };
    static const Fld cap[] = { {0,4},{4,4},{8,2},{10,2},{12,4} };
    static const Fld box[] = { {0,4},{4,2},{6,2},{8,2},{10,2},{12,4} };
    switch (type) {
        case 1: n = 4; return sph;
        case 2: case 4: n = 5; return cap;
        case 3: n = 6; return box;
        default: n = 7; return tri;
    }
}
int PolyTypeBE(const uint8_t* b) {
    int t = b[3] & 7;          // type = 3 low bits of the u32 at +0 (BE: byte 3), for all types
    return t <= 4 ? t : 0;
}
void SwapFields(const uint8_t* src, uint8_t* dst, int type) {
    int n; const Fld* f = Layout(type, n);
    for (int i = 0; i < n; i++) for (int k = 0; k < f[i].size; k++) dst[f[i].off + k] = src[f[i].off + f[i].size - 1 - k];
}

// ---- Gen7 reading ----------------------------------------------------------
struct M7 {
    const std::vector<uint8_t>& phys; const std::vector<uint8_t>& virt;
    const uint8_t* At(uint32_t ptr, size_t need) const {
        if (!ptr) return nullptr;
        uint32_t base = ptr & 0xF0000000u, off = ptr & 0x0FFFFFFFu;
        const std::vector<uint8_t>* b = base == 0x50000000u ? &phys : base == 0x60000000u ? &virt : nullptr;
        if (!b || (uint64_t)off + need > b->size()) return nullptr;
        return b->data() + off;
    }
    static uint16_t U16(const uint8_t* p, size_t o) { uint16_t v; memcpy(&v, p + o, 2); return Swap16(v); }
    static uint32_t U32(const uint8_t* p, size_t o) { uint32_t v; memcpy(&v, p + o, 4); return Swap32(v); }
};

bool ReadBvh7(const M7& m, uint32_t ptr, BndBvh& out, ReadReport& rep) {
    const uint8_t* b = m.At(ptr, 0x68);
    if (!b) { rep.warnings.push_back("BVH out of range; skipped."); return false; }
    uint32_t cnt = M7::U32(b, 4), cap = M7::U32(b, 8);
    const uint8_t* nd = cnt ? m.At(M7::U32(b, 0), (size_t)cnt * 16) : nullptr;
    uint16_t tc = M7::U16(b, 0x64), tcap = M7::U16(b, 0x66);
    const uint8_t* tr = tc ? m.At(M7::U32(b, 0x60), (size_t)tc * 16) : nullptr;
    if ((cnt && !nd) || (tc && !tr)) { rep.warnings.push_back("BVH nodes/trees out of range; BVH skipped."); return false; }
    out.present = true; out.nodeCap = cap; out.treeCap = tcap;
    for (int i = 0; i < 5; i++) for (int k = 0; k < 4; k++) out.bb[i][k] = M7::U32(b, 0x10 + i * 16 + k * 4);
    out.nodes.assign((size_t)cnt * 16, 0);
    for (uint32_t i = 0; i < cnt; i++) {
        for (int k = 0; k < 7; k++) { out.nodes[i * 16 + k * 2] = nd[i * 16 + k * 2 + 1]; out.nodes[i * 16 + k * 2 + 1] = nd[i * 16 + k * 2]; }
        out.nodes[i * 16 + 14] = nd[i * 16 + 14]; out.nodes[i * 16 + 15] = nd[i * 16 + 15];   // counter: 2 raw bytes
    }
    out.trees.assign((size_t)tc * 16, 0);
    for (uint32_t i = 0; i < tc; i++) for (int k = 0; k < 8; k++) { out.trees[i * 16 + k * 2] = tr[i * 16 + k * 2 + 1]; out.trees[i * 16 + k * 2 + 1] = tr[i * 16 + k * 2]; }
    return true;
}

BoundCache* g_bc = nullptr;   // active cache (identity of shared pointers)
std::shared_ptr<BndNode> ReadBound7Impl(const M7& m, uint32_t ptr, ReadReport& rep, int depth);
std::shared_ptr<BndNode> ReadBound7(const M7& m, uint32_t ptr, ReadReport& rep, int depth) {
    if (g_bc && ptr) { auto it = g_bc->rd.find(ptr); if (it != g_bc->rd.end()) return it->second; }
    auto r = ReadBound7Impl(m, ptr, rep, depth);
    if (g_bc && ptr && r) g_bc->rd[ptr] = r;
    return r;
}
std::shared_ptr<BndNode> ReadBound7Impl(const M7& m, uint32_t ptr, ReadReport& rep, int depth) {
    if (!ptr) return nullptr;
    const uint8_t* p = m.At(ptr, 0x60);
    if (p && HasExt(p[8])) p = m.At(ptr, 0x70);
    if (!p || depth > 8) { rep.warnings.push_back("Bound out of range; skipped."); return nullptr; }
    auto n = std::make_shared<BndNode>();
    n->type = p[8];
    if (!Supported(n->type)) {
        rep.warnings.push_back(std::string("Bound type ") + TypeName(n->type) + " (" + std::to_string(n->type) + ") sin VFT/layout conocido en Gen8; omitido.");
        return nullptr;
    }
    n->u11 = p[9]; n->u12 = M7::U16(p, 0xA);
    n->radius = M7::U32(p, 0xC);
    for (int k = 0; k < 3; k++) {
        n->boxMax[k] = M7::U32(p, 0x10 + 4 * k); n->boxMin[k] = M7::U32(p, 0x20 + 4 * k);
        n->boxCenter[k] = M7::U32(p, 0x30 + 4 * k); n->sphereCenter[k] = M7::U32(p, 0x40 + 4 * k);
        n->inertia[k] = M7::U32(p, 0x50 + 4 * k);
    }
    n->margin = M7::U32(p, 0x1C); n->unk3C = M7::U32(p, 0x2C);
    n->material = p[0x3C]; n->procId = p[0x3D]; n->roomId = p[0x3E]; n->unkFlags = p[0x3F];
    n->polyFlags = p[0x4C]; n->matColour = p[0x4D]; n->u5E = M7::U16(p, 0x4E);
    n->volume = M7::U32(p, 0x5C);
    if (HasExt(n->type)) for (int k = 0; k < 4; k++) n->ext[k] = M7::U32(p, 0x60 + 4 * k);
    if (!IsGeom(n->type) && n->type != 10) return n;
    if (IsGeom(n->type)) {
        const uint8_t* g = m.At(ptr, n->type == 8 ? 0xE0 : 0xD0);
        if (!g) { rep.warnings.push_back("Truncated geometry; skipped."); return nullptr; }
        n->u80 = 0; n->u82 = 0;   // in Gen7 +0x64 is the pointer to the "shrunk" vertices (not two u16)
        uint32_t shrunkPtr = M7::U32(g, 0x64), shrunkCount = M7::U32(g, 0x68), polyPtr = M7::U32(g, 0x6C);
        for (int k = 0; k < 3; k++) { n->quantum[k] = M7::U32(g, 0x70 + 4 * k); n->centerGeom[k] = M7::U32(g, 0x80 + 4 * k); }
        n->unk9C = M7::U32(g, 0x7C); n->unkAC = M7::U32(g, 0x8C);
        uint32_t vp = M7::U32(g, 0x90), vcp = M7::U32(g, 0x94), vc = M7::U32(g, 0x9C), pc = M7::U32(g, 0xA0);
        uint32_t mp = M7::U32(g, 0xB0), mcp = M7::U32(g, 0xB4), pmp = M7::U32(g, 0xC4);
        uint8_t mcount = g[0xC8], mccount = g[0xC9]; n->u122 = M7::U16(g, 0xCA);
        uint32_t bvhp = n->type == 8 ? M7::U32(g, 0xD0) : 0; if (n->type == 8) n->bvhU140 = M7::U16(g, 0xD8);
        if (vc > 0x100000 || pc > 0x400000) { rep.warnings.push_back("Geometry with absurd counts; skipped."); return nullptr; }
        const uint8_t* vs = vc ? m.At(vp, (size_t)vc * 6) : nullptr;
        if (vc && !vs) { rep.warnings.push_back("Bound vertices out of range; geometry skipped."); return nullptr; }
        n->verts.resize((size_t)vc * 3);
        for (size_t i = 0; i < n->verts.size(); i++) n->verts[i] = (int16_t)M7::U16(vs, i * 2);
        if (shrunkPtr) {
            const uint8_t* sv = shrunkCount ? m.At(shrunkPtr, (size_t)shrunkCount * 6) : nullptr;
            if (sv) { n->shrunk.resize((size_t)shrunkCount * 3); for (size_t i = 0; i < n->shrunk.size(); i++) n->shrunk[i] = (int16_t)M7::U16(sv, i * 2); }
        }
        const uint8_t* ps = pc ? m.At(polyPtr, (size_t)pc * 16) : nullptr;
        if (pc && !ps) { rep.warnings.push_back("Bound polygons out of range; geometry skipped."); return nullptr; }
        n->polys.resize(pc);
        for (uint32_t i = 0; i < pc; i++) SwapFields(ps + i * 16, n->polys[i].data(), PolyTypeBE(ps + i * 16));
        {   // octants: +0x94 -> 8 u32 counters, +0x98 -> 8 pointers to u32 index lists
            uint32_t cp = vcp, ip = M7::U32(g, 0x98);
            const uint8_t* cs = cp ? m.At(cp, 32) : nullptr; const uint8_t* is = ip ? m.At(ip, 32) : nullptr;
            if (cs && is) {
                bool ok = true;
                for (int k = 0; k < 8 && ok; k++) {
                    uint32_t cnt = M7::U32(cs, k * 4), lp = M7::U32(is, k * 4);
                    if (cnt > 0x400000) { ok = false; break; }
                    if (cnt) { const uint8_t* ls = lp ? m.At(lp, (size_t)cnt * 4) : nullptr; if (!ls) { ok = false; break; }
                        n->oct[k].resize(cnt); for (uint32_t q = 0; q < cnt; q++) n->oct[k][q] = M7::U32(ls, q * 4); }
                }
                if (ok) n->hasOct = true; else for (auto& v : n->oct) v.clear();
            }
        }
        if (mp && mcount) {
            const uint8_t* ms = m.At(mp, (size_t)mcount * 8);
            if (!ms) { rep.warnings.push_back("Bound materials out of range; geometry skipped."); return nullptr; }
            n->mats.resize(mcount);
            for (int i = 0; i < mcount; i++) for (int k = 0; k < 8; k++) n->mats[i][k] = ms[i * 8 + 7 - k];
        }
        if (mcp && mccount) if (const uint8_t* mc = m.At(mcp, (size_t)mccount * 4)) n->matColours.assign(mc, mc + (size_t)mccount * 4);
        if (pmp && pc) if (const uint8_t* pm = m.At(pmp, pc)) n->polyMat.assign(pm, pm + pc);
        if (n->polyMat.size() != pc) n->polyMat.assign(pc, 0);
        n->mats.resize(mcount);
        if (bvhp) ReadBvh7(m, bvhp, n->bvh, rep);
        return n;
    }
    // Composite
    const uint8_t* c = m.At(ptr, 0x80);
    if (!c) { rep.warnings.push_back("Truncated composite; skipped."); return nullptr; }
    uint32_t cp = M7::U32(c, 0x60), t1 = M7::U32(c, 0x64), t2 = M7::U32(c, 0x68), bbp = M7::U32(c, 0x6C), f1 = M7::U32(c, 0x70), f2 = M7::U32(c, 0x74);
    uint16_t cnt = M7::U16(c, 0x78), bvhp = 0; (void)bvhp;
    uint32_t bvhPtr = M7::U32(c, 0x7C);
    const uint8_t* ch = cnt ? m.At(cp, (size_t)cnt * 4) : nullptr;
    if (cnt && !ch) { rep.warnings.push_back("Composite children out of range; composite skipped."); return nullptr; }
    const uint8_t* mt = cnt ? m.At(t1 ? t1 : t2, (size_t)cnt * 64) : nullptr;
    const uint8_t* bb = cnt ? m.At(bbp, (size_t)cnt * 32) : nullptr;
    const uint8_t* fl = cnt ? m.At(f1 ? f1 : f2, (size_t)cnt * 8) : nullptr;
    bool dropped = false;
    if (cnt && !fl) n->hasFlags = false;
    for (uint16_t i = 0; i < cnt; i++) {
        BndChild k;
        k.bound = ReadBound7(m, M7::U32(ch, (size_t)i * 4), rep, depth + 1);
        if (!k.bound) { dropped = true; continue; }
        for (int j = 0; j < 16; j++) k.m[j] = mt ? M7::U32(mt, (size_t)i * 64 + j * 4) : (j % 5 == 0 ? 0x3f800000u : 0u);
        if (fl) { k.flags1 = M7::U32(fl, (size_t)i * 8); k.flags2 = M7::U32(fl, (size_t)i * 8 + 4); }
        if (bb) for (int j = 0; j < 8; j++) k.bb[j] = M7::U32(bb, (size_t)i * 32 + j * 4);
        n->children.push_back(std::move(k));
    }
    if (bvhPtr && !dropped) ReadBvh7(m, bvhPtr, n->compBvh, rep);
    else if (bvhPtr && dropped) rep.warnings.push_back("Composite BVH discarded (children were skipped).");
    return n;
}

// ---- Gen8 reading ----------------------------------------------------------
struct M8 {
    const std::vector<uint8_t>& sys; const std::vector<uint8_t>& gfx;
    const uint8_t* At(uint64_t ptr, size_t need) const {
        if (!ptr) return nullptr;
        uint64_t base = ptr & 0xF0000000ull, off = ptr & 0x0FFFFFFFull;
        const std::vector<uint8_t>* b = base == 0x50000000ull ? &sys : base == 0x60000000ull ? &gfx : nullptr;
        if (!b || off + need > b->size()) return nullptr;
        return b->data() + off;
    }
    template<class T> static T R(const uint8_t* p, size_t o) { T v; memcpy(&v, p + o, sizeof(T)); return v; }
};

bool ReadBvh8(const M8& m, uint64_t ptr, BndBvh& out, ReadReport& rep) {
    const uint8_t* b = m.At(ptr, 0x80);
    if (!b) { rep.warnings.push_back("BVH out of range; skipped."); return false; }
    uint32_t cnt = M8::R<uint32_t>(b, 8), cap = M8::R<uint32_t>(b, 0xC);
    const uint8_t* nd = cnt ? m.At(M8::R<uint64_t>(b, 0), (size_t)cnt * 16) : nullptr;
    uint16_t tc = M8::R<uint16_t>(b, 0x78), tcap = M8::R<uint16_t>(b, 0x7A);
    const uint8_t* tr = tc ? m.At(M8::R<uint64_t>(b, 0x70), (size_t)tc * 16) : nullptr;
    if ((cnt && !nd) || (tc && !tr)) { rep.warnings.push_back("BVH nodes/trees out of range; BVH skipped."); return false; }
    out.present = true; out.nodeCap = cap; out.treeCap = tcap;
    for (int i = 0; i < 5; i++) for (int k = 0; k < 4; k++) out.bb[i][k] = M8::R<uint32_t>(b, 0x20 + i * 16 + k * 4);
    out.nodes.assign(nd ? nd : (const uint8_t*)"", nd ? nd + (size_t)cnt * 16 : (const uint8_t*)"");
    out.trees.assign(tr ? tr : (const uint8_t*)"", tr ? tr + (size_t)tc * 16 : (const uint8_t*)"");
    return true;
}

std::shared_ptr<BndNode> ReadBound8Impl(const M8& m, uint64_t ptr, ReadReport& rep, int depth);
std::shared_ptr<BndNode> ReadBound8(const M8& m, uint64_t ptr, ReadReport& rep, int depth) {
    if (g_bc && ptr) { auto it = g_bc->rd.find(ptr); if (it != g_bc->rd.end()) return it->second; }
    auto r = ReadBound8Impl(m, ptr, rep, depth);
    if (g_bc && ptr && r) g_bc->rd[ptr] = r;
    return r;
}
std::shared_ptr<BndNode> ReadBound8Impl(const M8& m, uint64_t ptr, ReadReport& rep, int depth) {
    if (!ptr) return nullptr;      // empty slot of a composite: not an error
    const uint8_t* p = m.At(ptr, 0x70);
    if (p && HasExt(p[0x10])) p = m.At(ptr, 0x80);
    if (!p || depth > 8) { char bb[96]; snprintf(bb, sizeof bb, "Bound out of range (pointer 0x%llx); skipped.", (unsigned long long)ptr); rep.warnings.push_back(bb); return nullptr; }
    auto n = std::make_shared<BndNode>();
    n->type = p[0x10];
    if (!Supported(n->type, true)) {
        rep.warnings.push_back(std::string("Bound type ") + TypeName(n->type) + " (" + std::to_string(n->type) + ") without known VFT/layout in 2013; skipped.");
        return nullptr;
    }
    n->u11 = p[0x11]; n->u12 = M8::R<uint16_t>(p, 0x12);
    n->radius = M8::R<uint32_t>(p, 0x14);
    for (int k = 0; k < 3; k++) {
        n->boxMax[k] = M8::R<uint32_t>(p, 0x20 + 4 * k); n->boxMin[k] = M8::R<uint32_t>(p, 0x30 + 4 * k);
        n->boxCenter[k] = M8::R<uint32_t>(p, 0x40 + 4 * k); n->sphereCenter[k] = M8::R<uint32_t>(p, 0x50 + 4 * k);
        n->inertia[k] = M8::R<uint32_t>(p, 0x60 + 4 * k);
    }
    n->margin = M8::R<uint32_t>(p, 0x2C); n->unk3C = M8::R<uint32_t>(p, 0x3C);
    n->material = p[0x4C]; n->procId = p[0x4D]; n->roomId = p[0x4E]; n->unkFlags = p[0x4F];
    n->polyFlags = p[0x5C]; n->matColour = p[0x5D]; n->u5E = M8::R<uint16_t>(p, 0x5E);
    n->volume = M8::R<uint32_t>(p, 0x6C);
    if (HasExt(n->type)) for (int k = 0; k < 4; k++) n->ext[k] = M8::R<uint32_t>(p, 0x70 + 4 * k);
    if (!IsGeom(n->type) && n->type != 10) return n;
    if (IsGeom(n->type)) {
        const uint8_t* g = m.At(ptr, n->type == 8 ? 0x150 : 0x130);
        if (!g) { rep.warnings.push_back("Truncated geometry; skipped."); return nullptr; }
        n->u80 = M8::R<uint16_t>(g, 0x80); n->u82 = M8::R<uint16_t>(g, 0x82);
        uint64_t shrunkPtr = M8::R<uint64_t>(g, 0x78), polyPtr = M8::R<uint64_t>(g, 0x88);
        uint32_t shrunkCount = M8::R<uint32_t>(g, 0x84);
        for (int k = 0; k < 3; k++) { n->quantum[k] = M8::R<uint32_t>(g, 0x90 + 4 * k); n->centerGeom[k] = M8::R<uint32_t>(g, 0xA0 + 4 * k); }
        n->unk9C = M8::R<uint32_t>(g, 0x9C); n->unkAC = M8::R<uint32_t>(g, 0xAC);
        uint64_t vp = M8::R<uint64_t>(g, 0xB0), vcp = M8::R<uint64_t>(g, 0xB8);
        uint32_t vc = M8::R<uint32_t>(g, 0xD0), pc = M8::R<uint32_t>(g, 0xD4);
        uint64_t mp = M8::R<uint64_t>(g, 0xF0), mcp = M8::R<uint64_t>(g, 0xF8), pmp = M8::R<uint64_t>(g, 0x118);
        uint8_t mcount = g[0x120], mccount = g[0x121]; n->u122 = M8::R<uint16_t>(g, 0x122);
        uint64_t bvhp = 0; if (n->type == 8) { bvhp = M8::R<uint64_t>(g, 0x130); n->bvhU140 = M8::R<uint16_t>(g, 0x140); }
        if (vc > 0x100000 || pc > 0x400000) { rep.warnings.push_back("Geometry with absurd counts; skipped."); return nullptr; }
        const uint8_t* vs = vc ? m.At(vp, (size_t)vc * 6) : nullptr;
        if (vc && !vs) { rep.warnings.push_back("Bound vertices out of range; geometry skipped."); return nullptr; }
        n->verts.resize((size_t)vc * 3);
        if (vc) memcpy(n->verts.data(), vs, (size_t)vc * 6);
        if (shrunkPtr && shrunkCount) if (const uint8_t* sv = m.At(shrunkPtr, (size_t)shrunkCount * 6)) { n->shrunk.resize((size_t)shrunkCount * 3); memcpy(n->shrunk.data(), sv, (size_t)shrunkCount * 6); }
        const uint8_t* ps = pc ? m.At(polyPtr, (size_t)pc * 16) : nullptr;
        if (pc && !ps) { rep.warnings.push_back("Bound polygons out of range; geometry skipped."); return nullptr; }
        n->polys.resize(pc);
        for (uint32_t i = 0; i < pc; i++) memcpy(n->polys[i].data(), ps + i * 16, 16);
        if (vcp) if (const uint8_t* vcs = m.At(vcp, (size_t)vc * 4)) n->vcol.assign(vcs, vcs + (size_t)vc * 4);
        {   // octants: +0xC0 -> 8 u32 counters, +0xC8 -> 8 u64 pointers
            uint64_t cp = M8::R<uint64_t>(g, 0xC0), ip = M8::R<uint64_t>(g, 0xC8);
            const uint8_t* cs = cp ? m.At(cp, 32) : nullptr; const uint8_t* is = ip ? m.At(ip, 64) : nullptr;
            if (cs && is) {
                bool ok = true;
                for (int k = 0; k < 8 && ok; k++) {
                    uint32_t cnt = M8::R<uint32_t>(cs, k * 4); uint64_t lp = M8::R<uint64_t>(is, k * 8);
                    if (cnt > 0x400000) { ok = false; break; }
                    if (cnt) { const uint8_t* ls = lp ? m.At(lp, (size_t)cnt * 4) : nullptr; if (!ls) { ok = false; break; }
                        n->oct[k].resize(cnt); memcpy(n->oct[k].data(), ls, (size_t)cnt * 4); }
                }
                if (ok) n->hasOct = true; else for (auto& v : n->oct) v.clear();
            }
        }
        if (mp && mcount) {
            const uint8_t* ms = m.At(mp, (size_t)mcount * 8);
            if (!ms) { rep.warnings.push_back("Bound materials out of range; geometry skipped."); return nullptr; }
            n->mats.resize(mcount);
            for (int i = 0; i < mcount; i++) memcpy(n->mats[i].data(), ms + i * 8, 8);
        }
        n->mats.resize(mcount);
        if (mcp && mccount) if (const uint8_t* mc = m.At(mcp, (size_t)mccount * 4)) n->matColours.assign(mc, mc + (size_t)mccount * 4);
        if (pmp && pc) if (const uint8_t* pm = m.At(pmp, pc)) n->polyMat.assign(pm, pm + pc);
        if (n->polyMat.size() != pc) n->polyMat.assign(pc, 0);
        if (bvhp > 65535) ReadBvh8(m, bvhp, n->bvh, rep);
        return n;
    }
    const uint8_t* c = m.At(ptr, 0xB0);
    if (!c) { rep.warnings.push_back("Truncated composite; skipped."); return nullptr; }
    uint64_t cp = M8::R<uint64_t>(c, 0x70), t1 = M8::R<uint64_t>(c, 0x78), t2 = M8::R<uint64_t>(c, 0x80), bbp = M8::R<uint64_t>(c, 0x88),
             f1 = M8::R<uint64_t>(c, 0x90), f2 = M8::R<uint64_t>(c, 0x98), bvhPtr = M8::R<uint64_t>(c, 0xA8);
    uint16_t cnt = M8::R<uint16_t>(c, 0xA0);
    const uint8_t* ch = cnt ? m.At(cp, (size_t)cnt * 8) : nullptr;
    if (cnt && !ch) { rep.warnings.push_back("Composite children out of range; composite skipped."); return nullptr; }
    const uint8_t* mt = cnt ? m.At(t1 ? t1 : t2, (size_t)cnt * 64) : nullptr;
    const uint8_t* bb = cnt ? m.At(bbp, (size_t)cnt * 32) : nullptr;
    const uint8_t* fl = cnt ? m.At(f1 ? f1 : f2, (size_t)cnt * 8) : nullptr;
    bool dropped = false;
    if (cnt && !fl) n->hasFlags = false;
    for (uint16_t i = 0; i < cnt; i++) {
        BndChild k;
        k.bound = ReadBound8(m, M8::R<uint64_t>(ch, (size_t)i * 8), rep, depth + 1);
        if (!k.bound) { dropped = true; continue; }
        for (int j = 0; j < 16; j++) k.m[j] = mt ? M8::R<uint32_t>(mt, (size_t)i * 64 + j * 4) : (j % 5 == 0 ? 0x3f800000u : 0u);
        if (fl) { k.flags1 = M8::R<uint32_t>(fl, (size_t)i * 8); k.flags2 = M8::R<uint32_t>(fl, (size_t)i * 8 + 4); }
        if (bb) for (int j = 0; j < 8; j++) k.bb[j] = M8::R<uint32_t>(bb, (size_t)i * 32 + j * 4);
        n->children.push_back(std::move(k));
    }
    if (bvhPtr && !dropped) ReadBvh8(m, bvhPtr, n->compBvh, rep);
    else if (bvhPtr && dropped) rep.warnings.push_back("Composite BVH discarded (children were skipped).");
    return n;
}

} // namespace

std::shared_ptr<BndNode> ReadGen7BoundAt(const Rsc7File& f, uint32_t ptr, ReadReport& rep, BoundCache* bc) {
    BoundCache* prev = g_bc; if (bc) g_bc = bc;
    struct R { BoundCache* p; ~R() { g_bc = p; } } restore{ prev };
    M7 m{ f.Physical, f.Virtual };
    return ReadBound7(m, ptr, rep, 0);
}
std::shared_ptr<BndNode> ReadGen8BoundAt(const std::vector<uint8_t>& sys, const std::vector<uint8_t>& gfx, uint64_t ptr, ReadReport& rep, BoundCache* bc) {
    BoundCache* prev = g_bc; if (bc) g_bc = bc;
    struct R { BoundCache* p; ~R() { g_bc = p; } } restore{ prev };
    M8 m{ sys, gfx };
    return ReadBound8(m, ptr, rep, 0);
}

bool ReadGen7Bounds(const Rsc7File& f, bool dict, BndFile& out, ReadReport& rep) {
    rep = ReadReport{}; out = BndFile{};
    if (f.SourcePlatform == Platform::PC) { rep.error = "2013 little-endian (PC) Bounds not supported."; return false; }
    M7 m{ f.Physical, f.Virtual };
    out.isDict = dict;
    if (!dict) {
        auto n = ReadBound7(m, 0x50000000u, rep, 0);
        if (!n) { rep.error = "The root bound could not be converted (unsupported type or invalid data)."; return false; }
        out.items.push_back(n); return true;
    }
    const uint8_t* root = m.At(0x50000000u, 0x20);
    if (!root) { rep.error = "Physical block too small."; return false; }
    uint32_t hp = M7::U32(root, 0x10), tp = M7::U32(root, 0x18);
    uint16_t hn = M7::U16(root, 0x14), tn = M7::U16(root, 0x1C);
    const uint8_t* hs = hn ? m.At(hp, (size_t)hn * 4) : nullptr;
    const uint8_t* ts = tn ? m.At(tp, (size_t)tn * 4) : nullptr;
    if (!tn || !hs || !ts || hn != tn) { rep.error = "Does not look like a 2013 Bounds Dictionary."; return false; }
    for (uint16_t i = 0; i < tn; i++) {
        auto n = ReadBound7(m, M7::U32(ts, (size_t)i * 4), rep, 0);
        if (!n) { rep.warnings.push_back("Dictionary entry #" + std::to_string(i) + " skipped."); continue; }
        out.hashes.push_back(M7::U32(hs, (size_t)i * 4)); out.items.push_back(n);
    }
    if (out.items.empty()) { rep.error = "No convertible bound in the dictionary."; return false; }
    return true;
}

bool ReadGen8Bounds(const std::vector<uint8_t>& sys, const std::vector<uint8_t>& gfx, bool dict, BndFile& out, ReadReport& rep) {
    rep = ReadReport{}; out = BndFile{};
    M8 m{ sys, gfx };
    out.isDict = dict;
    if (!dict) {
        auto n = ReadBound8(m, 0x50000000ull, rep, 0);
        if (!n) { rep.error = "The root bound could not be converted (unsupported type or invalid data)."; return false; }
        out.items.push_back(n); return true;
    }
    const uint8_t* root = m.At(0x50000000ull, 0x40);
    if (!root) { rep.error = "System block too small."; return false; }
    uint64_t hp = M8::R<uint64_t>(root, 0x20), tp = M8::R<uint64_t>(root, 0x30);
    uint16_t hn = M8::R<uint16_t>(root, 0x28), tn = M8::R<uint16_t>(root, 0x38);
    const uint8_t* hs = hn ? m.At(hp, (size_t)hn * 4) : nullptr;
    const uint8_t* ts = tn ? m.At(tp, (size_t)tn * 8) : nullptr;
    if (!tn || !hs || !ts || hn != tn) { rep.error = "Does not look like a Gen8 Bounds Dictionary."; return false; }
    for (uint16_t i = 0; i < tn; i++) {
        auto n = ReadBound8(m, M8::R<uint64_t>(ts, (size_t)i * 8), rep, 0);
        if (!n) { rep.warnings.push_back("Dictionary entry #" + std::to_string(i) + " skipped."); continue; }
        out.hashes.push_back(M8::R<uint32_t>(hs, (size_t)i * 4)); out.items.push_back(n);
    }
    if (out.items.empty()) { rep.error = "No convertible bound in the dictionary."; return false; }
    return true;
}

// ============================== Gen8 Writer ==============================
namespace {

size_t Size8(uint8_t t) { return t == 10 ? 0xB0 : t == 8 ? 0x150 : t == 4 ? 0x130 : HasExt(t) ? 0x80 : 0x70; }
constexpr uint32_t V8_GEOMETRY = 0x4062f268u, V8_DISC = 0x40630048u, V8_SPHERE = 0x4062e108u, V8_CYLINDER = 0x40629678u;

size_t WriteBvh8(Gen8Writer& w, const BndBvh& b) {
    size_t off = w.Alloc(0x80, 16);
    size_t cnt = b.nodes.size() / 16, tc = b.trees.size() / 16;
    if (cnt) { size_t no = w.Alloc(b.nodes.size(), 16); w.Write(no, b.nodes.data(), b.nodes.size()); w.PackU64(off, Gen8Writer::SystemPtr(no)); }
    w.PackU32(off + 8, (uint32_t)cnt); w.PackU32(off + 0xC, std::max<uint32_t>(b.nodeCap, (uint32_t)cnt));
    for (int i = 0; i < 5; i++) for (int k = 0; k < 4; k++) w.PackU32(off + 0x20 + i * 16 + k * 4, b.bb[i][k]);
    if (tc) { size_t to = w.Alloc(b.trees.size(), 16); w.Write(to, b.trees.data(), b.trees.size()); w.PackU64(off + 0x70, Gen8Writer::SystemPtr(to)); }
    w.PackU16(off + 0x78, (uint16_t)tc); w.PackU16(off + 0x7A, std::max<uint16_t>(b.treeCap, (uint16_t)tc));
    return off;
}

size_t WriteBound8Impl(Gen8Writer& w, const BndNode& n, size_t off, size_t pagesOff);
size_t WriteBound8(Gen8Writer& w, const BndNode& n, size_t off, size_t pagesOff) {
    if (g_bc && off == NPOS) { auto it = g_bc->w8.find(&n); if (it != g_bc->w8.end()) return it->second; }
    size_t r = WriteBound8Impl(w, n, off, pagesOff);
    if (g_bc && off == NPOS) g_bc->w8[&n] = r;
    return r;
}
size_t WriteBound8Impl(Gen8Writer& w, const BndNode& n, size_t off, size_t pagesOff) {
    if (off == NPOS) off = w.Alloc(Size8(n.type), 16);
    uint32_t vft = n.type == 10 ? V8_COMPOSITE : n.type == 8 ? V8_BVHGEOM : n.type == 4 ? V8_GEOMETRY : n.type == 1 ? V8_CAPSULE
        : n.type == 12 ? V8_DISC : n.type == 13 ? V8_CYLINDER : n.type == 0 ? V8_SPHERE : V8_BOX;
    w.PackU32(off, vft); w.PackU32(off + 4, 1);
    if (pagesOff != NPOS) w.PackU64(off + 8, Gen8Writer::SystemPtr(pagesOff));
    w.PackU8(off + 0x10, n.type); w.PackU8(off + 0x11, n.u11); w.PackU16(off + 0x12, n.u12);
    w.PackU32(off + 0x14, n.radius);
    for (int k = 0; k < 3; k++) {
        w.PackU32(off + 0x20 + 4 * k, n.boxMax[k]); w.PackU32(off + 0x30 + 4 * k, n.boxMin[k]);
        w.PackU32(off + 0x40 + 4 * k, n.boxCenter[k]); w.PackU32(off + 0x50 + 4 * k, n.sphereCenter[k]);
        w.PackU32(off + 0x60 + 4 * k, n.inertia[k]);
    }
    w.PackU32(off + 0x2C, n.margin); w.PackU32(off + 0x3C, n.unk3C);
    w.PackU8(off + 0x4C, n.material); w.PackU8(off + 0x4D, n.procId); w.PackU8(off + 0x4E, n.roomId); w.PackU8(off + 0x4F, n.unkFlags);
    w.PackU8(off + 0x5C, n.polyFlags); w.PackU8(off + 0x5D, n.matColour); w.PackU16(off + 0x5E, n.u5E);
    w.PackU32(off + 0x6C, n.volume);
    if (HasExt(n.type)) for (int k = 0; k < 4; k++) w.PackU32(off + 0x70 + 4 * k, n.ext[k]);
    if (IsGeom(n.type)) {
        const size_t vc = n.verts.size() / 3, pc = n.polys.size();
        w.PackU16(off + 0x80, n.u80); w.PackU16(off + 0x82, n.u82);
        // Geometry (4): Gen8 always carries "shrunk" vertices; if Gen7 does not have them (margin 0) they equal the vertices.
        const std::vector<int16_t>& shr = (n.type == 4 && n.shrunk.empty()) ? n.verts : n.shrunk;
        if (!shr.empty()) {
            size_t so = w.Alloc(shr.size() * 2, 16); w.Write(so, (const uint8_t*)shr.data(), shr.size() * 2);
            w.PackU64(off + 0x78, Gen8Writer::SystemPtr(so));
        }
        w.PackU32(off + 0x84, (uint32_t)vc);
        if (pc) {
            size_t po = w.Alloc(pc * 16, 16);
            for (size_t i = 0; i < pc; i++) w.Write(po + i * 16, n.polys[i].data(), 16);
            w.PackU64(off + 0x88, Gen8Writer::SystemPtr(po));
        }
        for (int k = 0; k < 3; k++) { w.PackU32(off + 0x90 + 4 * k, n.quantum[k]); w.PackU32(off + 0xA0 + 4 * k, n.centerGeom[k]); }
        w.PackU32(off + 0x9C, n.unk9C); w.PackU32(off + 0xAC, n.unkAC);
        if (vc) {
            size_t vo = w.Alloc(vc * 6, 16); w.Write(vo, (const uint8_t*)n.verts.data(), vc * 6);
            w.PackU64(off + 0xB0, Gen8Writer::SystemPtr(vo));
        }
        if (!n.vcol.empty()) { size_t co = w.Alloc(n.vcol.size(), 16); w.Write(co, n.vcol.data(), n.vcol.size()); w.PackU64(off + 0xB8, Gen8Writer::SystemPtr(co)); }
        if (n.hasOct) {
            size_t co = w.Alloc(32, 16), io = w.Alloc(64, 16);
            for (int k = 0; k < 8; k++) {
                w.PackU32(co + k * 4, (uint32_t)n.oct[k].size());
                if (!n.oct[k].empty()) { size_t lo = w.Alloc(n.oct[k].size() * 4, 16); w.Write(lo, (const uint8_t*)n.oct[k].data(), n.oct[k].size() * 4); w.PackU64(io + k * 8, Gen8Writer::SystemPtr(lo)); }
            }
            w.PackU64(off + 0xC0, Gen8Writer::SystemPtr(co)); w.PackU64(off + 0xC8, Gen8Writer::SystemPtr(io));
        }
        w.PackU32(off + 0xD0, (uint32_t)vc); w.PackU32(off + 0xD4, (uint32_t)pc);
        if (!n.mats.empty()) {
            size_t cnt = std::max<size_t>(4, n.mats.size());
            size_t mo = w.Alloc(cnt * 8, 16);
            for (size_t i = 0; i < n.mats.size(); i++) w.Write(mo + i * 8, n.mats[i].data(), 8);
            w.PackU64(off + 0xF0, Gen8Writer::SystemPtr(mo));
        }
        if (!n.matColours.empty()) { size_t co = w.Alloc(n.matColours.size(), 16); w.Write(co, n.matColours.data(), n.matColours.size()); w.PackU64(off + 0xF8, Gen8Writer::SystemPtr(co)); }
        if (pc) { size_t io = w.Alloc(pc, 16); w.Write(io, n.polyMat.data(), pc); w.PackU64(off + 0x118, Gen8Writer::SystemPtr(io)); }
        w.PackU8(off + 0x120, (uint8_t)n.mats.size()); w.PackU8(off + 0x121, (uint8_t)(n.matColours.size() / 4)); w.PackU16(off + 0x122, n.u122);
        if (n.type == 8) {
            if (n.bvh.present) w.PackU64(off + 0x130, Gen8Writer::SystemPtr(WriteBvh8(w, n.bvh)));
            w.PackU16(off + 0x140, n.bvhU140);
        }
    } else if (n.type == 10) {
        size_t cnt = n.children.size();
        if (cnt) {
            size_t ca = w.Alloc(cnt * 8, 16), mo = w.Alloc(cnt * 64, 16), bo = w.Alloc(cnt * 32, 16), fo = w.Alloc(cnt * 8, 16);   // the game (Gen8) always expects the per-child flags array (real carbonizzare.yft: array of zeros)
            for (size_t i = 0; i < cnt; i++) {
                const BndChild& c = n.children[i];
                size_t co = WriteBound8(w, *c.bound, NPOS, NPOS);
                w.PackU64(ca + i * 8, Gen8Writer::SystemPtr(co));
                for (int j = 0; j < 16; j++) w.PackU32(mo + i * 64 + j * 4, c.m[j]);
                for (int j = 0; j < 8; j++) w.PackU32(bo + i * 32 + j * 4, c.bb[j]);
                if (n.hasFlags) { w.PackU32(fo + i * 8, c.flags1); w.PackU32(fo + i * 8 + 4, c.flags2); }   // if there is no data: zeros
            }
            w.PackU64(off + 0x70, Gen8Writer::SystemPtr(ca));
            w.PackU64(off + 0x78, Gen8Writer::SystemPtr(mo)); w.PackU64(off + 0x80, Gen8Writer::SystemPtr(mo));
            w.PackU64(off + 0x88, Gen8Writer::SystemPtr(bo));
            w.PackU64(off + 0x90, Gen8Writer::SystemPtr(fo)); w.PackU64(off + 0x98, Gen8Writer::SystemPtr(fo));
        }
        w.PackU16(off + 0xA0, (uint16_t)cnt); w.PackU16(off + 0xA2, (uint16_t)cnt);
        if (n.compBvh.present) w.PackU64(off + 0xA8, Gen8Writer::SystemPtr(WriteBvh8(w, n.compBvh)));
    }
    return off;
}

} // namespace

std::vector<uint8_t> BuildGen8BoundsFile(const BndFile& b, WriteReport& rep) {
    (void)rep;
    Gen8Writer::Paged pg; std::string err;
    if (!b.isDict) {
        const BndNode& n = *b.items[0];
        Gen8Writer w(Size8(n.type));
        size_t pagesOff = w.Alloc(0x10, 16);
        WriteBound8(w, n, 0, pagesOff);
        if (!w.Finalize(pg, pagesOff, err)) throw std::runtime_error("Gen8: " + err);
        return BuildRsc7Gen8Paged(pg, 0x2B);
    }
    // Dictionary: hashes sorted in ascending order.
    std::vector<size_t> idx(b.items.size());
    for (size_t i = 0; i < idx.size(); i++) idx[i] = i;
    std::stable_sort(idx.begin(), idx.end(), [&](size_t a, size_t c) { return b.hashes[a] < b.hashes[c]; });
    const size_t n = idx.size();
    Gen8Writer w(0x40);
    size_t pagesOff = w.Alloc(0x10, 16);
    size_t hashesOff = w.Alloc(n * 4, 16), ptrsOff = w.Alloc(n * 8, 16);
    for (size_t i = 0; i < n; i++) {
        w.PackU32(hashesOff + i * 4, b.hashes[idx[i]]);
        w.PackU64(ptrsOff + i * 8, Gen8Writer::SystemPtr(WriteBound8(w, *b.items[idx[i]], NPOS, NPOS)));
    }
    w.PackU32(0, V8_DICT); w.PackU32(4, 1);
    w.PackU64(8, Gen8Writer::SystemPtr(pagesOff));
    w.PackU64(0x18, 1);
    w.PackU64(0x20, Gen8Writer::SystemPtr(hashesOff)); w.PackU16(0x28, (uint16_t)n); w.PackU16(0x2A, (uint16_t)n);
    w.PackU64(0x30, Gen8Writer::SystemPtr(ptrsOff)); w.PackU16(0x38, (uint16_t)n); w.PackU16(0x3A, (uint16_t)n);
    if (!w.Finalize(pg, pagesOff, err)) throw std::runtime_error("Gen8: " + err);
    return BuildRsc7Gen8Paged(pg, 0x2B);
}

// ============================== Gen7 Writer ==============================
namespace {

size_t Size7(uint8_t t) { return t == 10 ? 0x80 : t == 8 ? 0xE0 : t == 4 ? 0xD0 : HasExt(t) ? 0x70 : 0x60; }
const uint8_t V7_GEOMETRY[4] = { 0xac, 0x4c, 0x8b, 0x00 };
const uint8_t V7_DISC[4]     = { 0x34, 0x57, 0x8b, 0x00 };

int WriteBvh7(Builder& B, const BndBvh& b) {
    int blk = B.New(false, 0x70, 16);
    size_t cnt = b.nodes.size() / 16, tc = b.trees.size() / 16;
    if (cnt) {
        int nb = B.New(false, b.nodes.size(), 16);
        for (size_t i = 0; i < cnt; i++) {
            for (int k = 0; k < 7; k++) { B.U8(nb, i * 16 + k * 2, b.nodes[i * 16 + k * 2 + 1]); B.U8(nb, i * 16 + k * 2 + 1, b.nodes[i * 16 + k * 2]); }
            B.U8(nb, i * 16 + 14, b.nodes[i * 16 + 14]); B.U8(nb, i * 16 + 15, b.nodes[i * 16 + 15]);
        }
        B.P(blk, 0, nb);
    }
    B.U32(blk, 4, (uint32_t)cnt); B.U32(blk, 8, std::max<uint32_t>(b.nodeCap, (uint32_t)cnt));
    for (int i = 0; i < 5; i++) for (int k = 0; k < 4; k++) B.U32(blk, 0x10 + i * 16 + k * 4, b.bb[i][k]);
    if (tc) {
        int tb = B.New(false, b.trees.size(), 16);
        for (size_t i = 0; i < tc; i++) for (int k = 0; k < 8; k++) { B.U8(tb, i * 16 + k * 2, b.trees[i * 16 + k * 2 + 1]); B.U8(tb, i * 16 + k * 2 + 1, b.trees[i * 16 + k * 2]); }
        B.P(blk, 0x60, tb);
    }
    B.U16(blk, 0x64, (uint16_t)tc); B.U16(blk, 0x66, std::max<uint16_t>(b.treeCap, (uint16_t)tc));
    return blk;
}

// Returns the root block of the bound. `first` = block already reserved as the root (or -1).
int WriteBound7Impl(Builder& B, const BndNode& n, bool top, int pagesBlk, int first);
int WriteBound7(Builder& B, const BndNode& n, bool top, int pagesBlk, int first = -1) {
    if (g_bc && !top && first < 0) { auto it = g_bc->w7.find(&n); if (it != g_bc->w7.end()) return it->second; }
    int r = WriteBound7Impl(B, n, top, pagesBlk, first);
    if (g_bc && !top && first < 0) g_bc->w7[&n] = r;
    return r;
}
int WriteBound7Impl(Builder& B, const BndNode& n, bool top, int pagesBlk, int first) {
    // Gen7: the vftables of sphere (0) and cylinder (13) are not known. A sphere is a capsule of length 0 (the Gen7 capsule
    // derives its length from the bounding box, which in a sphere is 2r on all axes) and a cylinder is approximated by its box.
    if (n.type == 0 || n.type == 13) {
        static bool warned0 = false, warned13 = false;
        bool& w = n.type == 0 ? warned0 : warned13;
        if (!w) { w = true; fprintf(stderr, n.type == 0 ? "WARNING: sphere bound -> capsule of length 0 in Gen7 (no known sphere vftable).\n"
                                                         : "WARNING: cylinder bound -> box in Gen7 (no known cylinder vftable; approximation).\n"); }
        BndNode c = n; c.type = n.type == 0 ? 1 : 3;
        if (c.type == 3) for (int k = 0; k < 4; k++) c.ext[k] = 0;
        return WriteBound7Impl(B, c, top, pagesBlk, first);
    }
    int blk = first >= 0 ? first : B.New(false, Size7(n.type), 16);
    const uint8_t* vft = n.type == 10 ? V7_COMPOSITE : n.type == 8 ? V7_BVHGEOM : n.type == 1 ? V7_CAPSULE : n.type == 4 ? V7_GEOMETRY : n.type == 12 ? V7_DISC : (top ? V7_BOX_TOP : V7_BOX_CHILD);
    B.Raw(blk, 0, vft, 4);
    if (pagesBlk >= 0) B.P(blk, 4, pagesBlk);
    B.U8(blk, 8, n.type); B.U8(blk, 9, n.u11); B.U16(blk, 0xA, n.u12);
    B.U32(blk, 0xC, n.radius);
    for (int k = 0; k < 3; k++) {
        B.U32(blk, 0x10 + 4 * k, n.boxMax[k]); B.U32(blk, 0x20 + 4 * k, n.boxMin[k]);
        B.U32(blk, 0x30 + 4 * k, n.boxCenter[k]); B.U32(blk, 0x40 + 4 * k, n.sphereCenter[k]);
        B.U32(blk, 0x50 + 4 * k, n.inertia[k]);
    }
    B.U32(blk, 0x1C, n.margin); B.U32(blk, 0x2C, n.unk3C);
    B.U8(blk, 0x3C, n.material); B.U8(blk, 0x3D, n.procId); B.U8(blk, 0x3E, n.roomId); B.U8(blk, 0x3F, n.unkFlags);
    B.U8(blk, 0x4C, n.polyFlags); B.U8(blk, 0x4D, n.matColour); B.U16(blk, 0x4E, n.u5E);
    B.U32(blk, 0x5C, n.volume);
    if (HasExt(n.type)) for (int k = 0; k < 4; k++) B.U32(blk, 0x60 + 4 * k, n.ext[k]);
    if (IsGeom(n.type)) {
        const size_t vc = n.verts.size() / 3, pc = n.polys.size();
        if (!n.shrunk.empty()) {
            int sb = B.New(false, n.shrunk.size() * 2, 16);
            for (size_t i = 0; i < n.shrunk.size(); i++) B.U16(sb, i * 2, (uint16_t)n.shrunk[i]);
            B.P(blk, 0x64, sb);
        }
        B.U32(blk, 0x68, (uint32_t)vc);
        if (pc) {
            int pb = B.New(false, pc * 16, 16);
            for (size_t i = 0; i < pc; i++) {
                uint8_t le[16]; memcpy(le, n.polys[i].data(), 16);
                int t = le[0] & 7; if (t > 4) t = 0;
                uint8_t be[16]; SwapFields(le, be, t);
                B.Raw(pb, i * 16, be, 16);
            }
            B.P(blk, 0x6C, pb);
        }
        for (int k = 0; k < 3; k++) { B.U32(blk, 0x70 + 4 * k, n.quantum[k]); B.U32(blk, 0x80 + 4 * k, n.centerGeom[k]); }
        B.U32(blk, 0x7C, n.unk9C); B.U32(blk, 0x8C, n.unkAC);
        if (vc) {
            int vb = B.New(false, vc * 6, 16);
            for (size_t i = 0; i < vc * 3; i++) B.U16(vb, i * 2, (uint16_t)n.verts[i]);
            B.P(blk, 0x90, vb);
        }
        if (n.hasOct) {   // octants: block [8 counters][8 pointers]; +0x94 -> start, +0x98 -> +0x20
            int cb = B.New(false, 0x40, 16);
            for (int k = 0; k < 8; k++) {
                B.U32(cb, k * 4, (uint32_t)n.oct[k].size());
                if (!n.oct[k].empty()) { int lb = B.New(false, n.oct[k].size() * 4, 16); for (size_t q = 0; q < n.oct[k].size(); q++) B.U32(lb, q * 4, n.oct[k][q]); B.P(cb, 0x20 + k * 4, lb); }
            }
            B.P(blk, 0x94, cb); B.P(blk, 0x98, cb, 0x20);
        }
        B.U32(blk, 0x9C, (uint32_t)vc); B.U32(blk, 0xA0, (uint32_t)pc);
        if (!n.mats.empty()) {
            int mb = B.New(false, std::max<size_t>(4, n.mats.size()) * 8, 16);
            for (size_t i = 0; i < n.mats.size(); i++) for (int k = 0; k < 8; k++) B.U8(mb, i * 8 + k, n.mats[i][7 - k]);
            B.P(blk, 0xB0, mb);
        }
        if (!n.matColours.empty()) { int cb = B.New(false, n.matColours.size(), 16); B.Raw(cb, 0, n.matColours.data(), n.matColours.size()); B.P(blk, 0xB4, cb); }
        if (pc) { int ib = B.New(false, pc, 16); B.Raw(ib, 0, n.polyMat.data(), pc); B.P(blk, 0xC4, ib); }
        B.U8(blk, 0xC8, (uint8_t)n.mats.size()); B.U8(blk, 0xC9, (uint8_t)(n.matColours.size() / 4)); B.U16(blk, 0xCA, n.u122);
        if (n.type == 8) {
            if (n.bvh.present) B.P(blk, 0xD0, WriteBvh7(B, n.bvh));
            B.U16(blk, 0xD8, n.bvhU140);
        }
    } else if (n.type == 10) {
        size_t cnt = n.children.size();
        if (cnt) {
            int ca = B.New(false, cnt * 4, 16), mo = B.New(false, cnt * 64, 16), bo = B.New(false, cnt * 32, 16), fo = n.hasFlags ? B.New(false, cnt * 8, 16) : -1;
            for (size_t i = 0; i < cnt; i++) {
                const BndChild& c = n.children[i];
                B.P(ca, i * 4, WriteBound7(B, *c.bound, false, -1));
                for (int j = 0; j < 16; j++) B.U32(mo, i * 64 + j * 4, (j % 4 == 3 && c.m[j] == 0) ? 0x7F800001u : c.m[j]);   // Xbox 360: w = NaN (like the real xft files)
                for (int j = 0; j < 8; j++) B.U32(bo, i * 32 + j * 4, c.bb[j]);
                if (n.hasFlags) { B.U32(fo, i * 8, c.flags1); B.U32(fo, i * 8 + 4, c.flags2); }
            }
            B.P(blk, 0x60, ca); B.P(blk, 0x64, mo); B.P(blk, 0x68, mo); B.P(blk, 0x6C, bo); if (n.hasFlags) { B.P(blk, 0x70, fo); B.P(blk, 0x74, fo); }
        }
        B.U16(blk, 0x78, (uint16_t)cnt); B.U16(blk, 0x7A, (uint16_t)cnt);
        if (n.compBvh.present) B.P(blk, 0x7C, WriteBvh7(B, n.compBvh));
    }
    return blk;
}

} // namespace

size_t WriteGen8BoundInto(Gen8Writer& w, const BndNode& n, BoundCache* bc) {
    BoundCache* prev = g_bc; if (bc) g_bc = bc;
    size_t r = WriteBound8(w, n, NPOS, NPOS); g_bc = prev; return r;
}
int WriteGen7BoundInto(Builder& B, const BndNode& n, BoundCache* bc) {
    BoundCache* prev = g_bc; if (bc) g_bc = bc;
    int r = WriteBound7(B, n, false, -1); g_bc = prev; return r;
}

bool BuildGen7BoundsFile(const BndFile& b, gtac::Platform target, gtac::Rsc7File& out, WriteReport& rep) {
    rep = WriteReport{};
    if (target == gtac::Platform::PC) { rep.error = "PC target is not 2013."; return false; }
    if (b.items.empty()) { rep.error = "No bounds."; return false; }
    Builder B(true);
    if (!b.isDict) {
        const BndNode& n = *b.items[0];
    int root = B.New(false, Size7(n.type == 0 ? 1 : n.type == 13 ? 3 : n.type), 16);        // the root must be the first physical block
        int pages = B.New(false, 0x10, 16);
        B.pageInfoBlk = pages;
        WriteBound7(B, n, true, pages, root);
    } else {
        std::vector<size_t> idx(b.items.size());
        for (size_t i = 0; i < idx.size(); i++) idx[i] = i;
        std::stable_sort(idx.begin(), idx.end(), [&](size_t a, size_t c) { return b.hashes[a] < b.hashes[c]; });
        const size_t n = idx.size();
        if (n > 0xFFFF) { rep.error = "Dictionary too large."; return false; }
        int dict = B.New(false, 0x20, 16);
        int pages = B.New(false, 0x10, 16);
        B.pageInfoBlk = pages;
        int hashes = B.New(false, Align(n * 4, 16), 16), ptrs = B.New(false, Align(n * 4, 16), 16);
        B.Raw(dict, 0, V7_DICT, 4);
        B.P(dict, 4, pages);
        B.U32(dict, 0x0C, 1);
        B.P(dict, 0x10, hashes); B.U16(dict, 0x14, (uint16_t)n); B.U16(dict, 0x16, (uint16_t)n);
        B.P(dict, 0x18, ptrs);   B.U16(dict, 0x1C, (uint16_t)n); B.U16(dict, 0x1E, (uint16_t)n);
        for (size_t i = 0; i < n; i++) {
            B.U32(hashes, i * 4, b.hashes[idx[i]]);
            B.P(ptrs, i * 4, WriteBound7(B, *b.items[idx[i]], true, -1));
        }
    }
    uint32_t fp = 0, fv = 0; std::string err;
    if (!B.Layout(8192, fp, fv, err)) { rep.error = err; return false; }
    out = gtac::Rsc7File{};
    out.SourcePlatform = target;
    B.Emit(out.Physical, out.Virtual);
    out.Header.Version = 0x2A;
    out.Header.FlagsPhys = fp | (0x2u << 28);
    out.Header.FlagsVirt = fv | (0xAu << 28);
    rep.physicalSize = out.Physical.size(); rep.virtualSize = out.Virtual.size();
    return true;
}

} // namespace gtac::gen8
