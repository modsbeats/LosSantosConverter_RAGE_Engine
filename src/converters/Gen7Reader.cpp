// Gen7Reader.cpp - GTAConverter
#include "Gen7Reader.h"
#include "VertexDecl.h"
#include "LightConv.h"
#include "VertexXenos.h"
#include "TextureDict.h"
#include "BoundsConv.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <map>
#include <algorithm>

namespace gtac::gen8 {

namespace {

struct M7 {
    const std::vector<uint8_t>& phys;
    const std::vector<uint8_t>& virt;
    bool be;

    const uint8_t* At(uint32_t ptr, size_t need, size_t* avail = nullptr) const {
        if (!ptr) return nullptr;
        uint32_t base = ptr & 0xF0000000u, off = ptr & 0x0FFFFFFFu;
        const std::vector<uint8_t>* b = base == 0x50000000u ? &phys : base == 0x60000000u ? &virt : nullptr;
        if (!b || (uint64_t)off + need > b->size()) return nullptr;
        if (avail) *avail = b->size() - off;
        return b->data() + off;
    }
    uint16_t U16(const uint8_t* p, size_t o = 0) const {
        uint16_t v; memcpy(&v, p + o, 2); return be ? Swap16(v) : v;
    }
    int16_t S16(const uint8_t* p, size_t o = 0) const { return (int16_t)U16(p, o); }
    uint32_t U32(const uint8_t* p, size_t o = 0) const {
        uint32_t v; memcpy(&v, p + o, 4); return be ? Swap32(v) : v;
    }
    float F32(const uint8_t* p, size_t o = 0) const {
        uint32_t u = U32(p, o); float f; memcpy(&f, &u, 4); return f;
    }
    std::string Str(uint32_t ptr, size_t maxLen = 256) const {
        size_t av = 0; const uint8_t* p = At(ptr, 1, &av);
        if (!p) return {};
        size_t n = 0; while (n < av && n < maxLen && p[n]) n++;
        return std::string((const char*)p, n);
    }
};

float DecodeSnorm10(uint32_t v) { int r = (int)(v & 0x3FF); if (r & 0x200) r -= 0x400; return std::max(-1.0f, r / 511.0f); }

bool ReadSkeleton7(const M7& m, const uint8_t* sk, Gen8Skeleton& out, ReadReport& rep) {
    uint16_t n = m.U16(sk, 0x3A), childN = m.U16(sk, 0x3C);
    memcpy(&out.flags1C, sk + 0x10, 4);   // 4 raw bytes (no swap)
    out.hash50 = m.U32(sk, 0x2C); out.hash54 = m.U32(sk, 0x30); out.hash58 = m.U32(sk, 0x34);
    out.unknown5C = m.U16(sk, 0x38); out.unknown62 = m.U16(sk, 0x3E);
    if (n == 0 || n > 1024) { rep.error = "Skeleton with invalid number of bones (" + std::to_string(n) + ")."; return false; }
    const uint8_t* bones = m.At(m.U32(sk, 0x14), (size_t)n * 0x40);
    if (!bones) { rep.error = "Bone block out of range."; return false; }
    out.bones.resize(n);
    for (uint16_t i = 0; i < n; i++) {
        const uint8_t* b = bones + (size_t)i * 0x40;
        Gen8Bone& o = out.bones[i];
        for (int k = 0; k < 4; k++) o.rotation[k] = m.F32(b, 0x00 + k * 4);
        for (int k = 0; k < 3; k++) o.translation[k] = m.F32(b, 0x10 + k * 4);
        o.unknown1C = m.U32(b, 0x1C);
        for (int k = 0; k < 3; k++) o.scale[k] = m.F32(b, 0x20 + k * 4);
        o.unknown2C = m.F32(b, 0x2C);
        o.nextSibling = m.S16(b, 0x30); o.parent = m.S16(b, 0x32);
        o.name = m.Str(m.U32(b, 0x34));
        o.flags = m.U16(b, 0x38); o.index = m.S16(b, 0x3A); o.tag = m.U16(b, 0x3C);
    }
    auto readMat = [&](uint32_t ptr, std::vector<float>& dst) {
        if (const uint8_t* mp = m.At(ptr, (size_t)n * 64)) {
            dst.resize((size_t)n * 16);
            for (size_t k = 0; k < dst.size(); k++) dst[k] = m.F32(mp, k * 4);
        }
    };
    readMat(m.U32(sk, 0x18), out.transformationsInv);
    readMat(m.U32(sk, 0x1C), out.transformations);
    if (const uint8_t* pi = m.At(m.U32(sk, 0x20), (size_t)n * 2)) {
        out.parentIndices.resize(n);
        for (uint16_t i = 0; i < n; i++) out.parentIndices[i] = m.S16(pi, i * 2);
    }
    if (childN && childN < 8192) if (const uint8_t* ci = m.At(m.U32(sk, 0x24), (size_t)childN * 2)) {
        out.childIndices.resize(childN);
        for (uint16_t i = 0; i < childN; i++) out.childIndices[i] = m.S16(ci, i * 2);
    }
    // Bone-tags table: capacity pointers to 16-byte entries
    // (tag, index, next, 0), chained.
    uint16_t cap = m.U16(sk, 0x0C);
    if (cap && cap <= 4096) if (const uint8_t* th = m.At(m.U32(sk, 0x08), (size_t)cap * 4)) {
        out.tagCapacity = cap; out.tagCount = m.U16(sk, 0x0E);
        out.tagHeads.assign(cap, -1);
        std::map<uint32_t, int32_t> seen;
        for (uint16_t i = 0; i < cap; i++) {
            uint32_t e = m.U32(th, (size_t)i * 4);
            int32_t prev = -1; int guard = 0;
            while (e && guard++ < 4096) {
                auto it = seen.find(e);
                if (it != seen.end()) { if (prev >= 0) out.tagEntries[prev].next = it->second; else out.tagHeads[i] = it->second; break; }
                const uint8_t* en = m.At(e, 16);
                if (!en) break;
                Gen8BoneTag t; t.tag = m.U32(en, 0); t.index = m.U32(en, 4);
                int32_t idx = (int32_t)out.tagEntries.size();
                out.tagEntries.push_back(t); seen[e] = idx;
                if (prev >= 0) out.tagEntries[prev].next = idx; else out.tagHeads[i] = idx;
                prev = idx;
                e = m.U32(en, 8);
            }
        }
    }
    return true;
}

bool ReadGeometry7(const M7& m, const uint8_t* g, Gen8Geometry& geo, ReadReport& rep, const std::string& label) {
    const uint8_t* vb = m.At(m.U32(g, 0x0C), 0x20);
    const uint8_t* ib = m.At(m.U32(g, 0x1C), 0x0C);
    if (!vb || !ib) { rep.error = label + ": VertexBuffer/IndexBuffer out of range."; return false; }
    uint32_t stride = m.U32(vb, 0x04) >> 16;
    uint32_t vcount = m.U32(vb, 0x0C);
    uint32_t icount = m.U32(ib, 0x04);
    const uint8_t* declRaw = m.At(m.U32(vb, 0x18), 0x10);
    if (!declRaw) { rep.error = label + ": VertexDeclaration out of range."; return false; }
    VertexDecl d = ParseVertexDecl(declRaw, m.be);
    if (!d.Valid || d.Stride != stride) {
        rep.error = label + ": VertexDeclaration invalid or with a stride different from the buffer (declared " +
                    std::to_string(d.Stride) + ", buffer " + std::to_string(stride) +
                    "). PS3 Drawables use SPU geometry, which is not supported.";
        return false;
    }
    if (vcount > 65535 || icount > 4 * 1000 * 1000) { rep.error = label + ": absurd vertex/index count."; return false; }
    const uint8_t* vdata = vcount ? m.At(m.U32(vb, 0x08), (size_t)vcount * stride) : nullptr;
    const uint8_t* idata = icount ? m.At(m.U32(ib, 0x08), (size_t)icount * 2) : nullptr;
    if (vcount && !vdata) { rep.error = label + ": vertex data out of range."; return false; }
    if (icount && !idata) { rep.error = label + ": index data out of range."; return false; }

    geo.hasColour0 = geo.hasColour1 = geo.hasTangent = geo.hasBlend = false;
    geo.numUV = 0;
    for (auto& e : d.Elements) {
        if (e.Semantic == 4) geo.hasColour0 = true;
        else if (e.Semantic == 5) geo.hasColour1 = true;
        else if (e.Semantic == 14) geo.hasTangent = true;
        else if (e.Semantic == 1 || e.Semantic == 2) geo.hasBlend = true;
        else if (e.Semantic >= 6 && e.Semantic <= 9) geo.numUV = (uint8_t)std::max<int>(geo.numUV, e.Semantic - 6 + 1);
        else if (e.Semantic >= 10 && e.Semantic <= 13) rep.warnings.push_back(label + ": Texcoord4-7 channel ignored.");
        else if (e.Semantic == 15) rep.warnings.push_back(label + ": Tangent1 channel ignored.");
    }

    geo.vertices.assign(vcount, Gen8Vertex{});
    for (uint32_t v = 0; v < vcount; v++) {
        const uint8_t* vp = vdata + (size_t)v * stride;
        Gen8Vertex& gv = geo.vertices[v];
        for (auto& e : d.Elements) {
            const uint8_t* f = vp + e.Offset;
            switch (e.Semantic) {
            case 0:
                gv.px = m.F32(f, 0); gv.py = m.F32(f, 4); gv.pz = m.F32(f, 8);
                break;
            case 1: gv.weightsRaw = m.U32(f, 0); break;
            case 2: gv.indicesRaw = m.U32(f, 0); break;
            case 3:
                if (e.Type == VComp::Dec3N) { Dec3N n = DecodeDec3N(m.U32(f, 0)); gv.nx = n.x; gv.ny = n.y; gv.nz = n.z; }
                else if (e.Type == VComp::Float3 || e.Type == VComp::Float4) { gv.nx = m.F32(f, 0); gv.ny = m.F32(f, 4); gv.nz = m.F32(f, 8); }
                break;
            case 4: gv.colour0Raw = m.U32(f, 0); break;
            case 5: gv.colour1Raw = m.U32(f, 0); break;
            case 6: case 7: case 8: case 9: {
                int c = e.Semantic - 6;
                if (e.Type == VComp::Half2 || e.Type == VComp::Half4) {
                    gv.uv[c][0] = DecodeHalf(m.U16(f, 0)); gv.uv[c][1] = DecodeHalf(m.U16(f, 2));
                } else if (e.Type == VComp::Float2 || e.Type == VComp::Float4 || e.Type == VComp::Float3) {
                    gv.uv[c][0] = m.F32(f, 0); gv.uv[c][1] = m.F32(f, 4);
                }
                break; }
            case 14:
                if (e.Type == VComp::Dec3N) {
                    uint32_t raw = m.U32(f, 0);
                    Dec3N t = DecodeDec3N(raw);
                    gv.tx = t.x; gv.ty = t.y; gv.tz = t.z; gv.tw = t.w < 0 ? -1.0f : 1.0f;
                } else if (e.Type == VComp::Float4) {
                    gv.tx = m.F32(f, 0); gv.ty = m.F32(f, 4); gv.tz = m.F32(f, 8); gv.tw = m.F32(f, 12);
                } else if (e.Type == VComp::Float3) {
                    gv.tx = m.F32(f, 0); gv.ty = m.F32(f, 4); gv.tz = m.F32(f, 8); gv.tw = 1.0f;
                }
                break;
            default: break;
            }
        }
    }
    geo.indices.resize(icount);
    for (uint32_t i = 0; i < icount; i++) {
        geo.indices[i] = m.U16(idata, (size_t)i * 2);
        if (geo.indices[i] >= vcount) { rep.error = label + ": an index points outside the vertex buffer."; return false; }
    }
    // Bone ids (map of the mesh's local bones)
    uint16_t nb = m.U16(g, 0x3E);
    if (nb) {
        const uint8_t* bp = m.At(m.U32(g, 0x38), (size_t)nb * 2);
        if (!bp) { rep.error = label + ": bone-ids out of range."; return false; }
        geo.boneIds.resize(nb);
        for (uint16_t i = 0; i < nb; i++) geo.boneIds[i] = m.U16(bp, (size_t)i * 2);
    }
    rep.vertices += vcount; rep.indices += icount; rep.geometries++;
    return true;
}

// ---------------------------------------------------------------------------
// PS3 (Cell): SPU/EDGE geometry. Each grmGeometryGCM contains N sub-geometries
// (grmSpuGeometry, 0x90 bytes) with EDGE-compressed indices, positions in
// "relative" fixed point and a secondary buffer (normal/color/UV/tangent).
// Format according to cdr2ydr (DecompressIndexes_C_Standalone / DecompressVtxFmt).
// Validated with prop_test_bed.cdr: indices within range and positions within the AABB.
// ---------------------------------------------------------------------------
static bool EdgeDecompressIndexes(const uint8_t* buf, size_t sz, uint32_t nIdx, std::vector<uint16_t>& out) {
    auto u16 = [&](size_t o) -> uint32_t { return o + 1 < sz ? (uint32_t)((buf[o] << 8) | buf[o + 1]) : 0u; };
    uint32_t nt = nIdx / 3;
    if (sz < 8 || nIdx % 3) return false;
    uint32_t num1 = u16(4) << 3;
    size_t b2 = 8 + ((num1 + 7) >> 3);
    size_t n2 = ((size_t)nt * 2 + 7) >> 3;
    size_t bn = b2 + n2;
    uint32_t cnt = u16(0), base = u16(2), n = buf[6];
    if (n > 16 || bn > sz) return false;      // n == 0: all deltas are 0 (pbus)
    uint32_t rc = (cnt + 31) & ~31u;
    std::vector<uint16_t> nb(rc);
    for (uint32_t i = 0; i < rc; i++) {
        size_t off = (size_t)i * n, b = bn + (off >> 3);
        uint32_t v = 0;
        for (int k = 0; k < 3; k++) v |= (b + k < sz ? (uint32_t)buf[b + k] : 0u) << (24 - 8 * k);
        v <<= (off & 7);
        nb[i] = n ? (uint16_t)(v >> (32 - n)) : (uint16_t)0;
    }
    uint16_t lane[8] = {0};
    for (uint32_t i = 0; i < rc / 8; i++)
        for (int k = 0; k < 8; k++) { lane[k] = (uint16_t)(nb[8 * i + k] - base + lane[k]); nb[8 * i + k] = lane[k]; }
    std::vector<uint16_t> seq;
    uint32_t nxt = 0, k = 0;   // only the real num1 bits (a_m_m_mexlabor_01 / pbus bring odd bytes1: the padding bits belong to the control flow)
    for (uint32_t i = 0; i < num1; i++) {
        size_t bi = 8 + (i >> 3);
        int bit = bi < sz ? (buf[bi] >> (7 - (i & 7))) & 1 : 0;
        if (bit) { if (k >= nb.size()) return false; seq.push_back(nb[k++]); }
        else seq.push_back((uint16_t)nxt++);
    }
    out.clear(); size_t si = 0;
    uint32_t loops = ((nt + 7) & ~7u) >> 2;
    for (uint32_t i = 0; i < loops; i++) {
        uint8_t c = (b2 + i < sz && i < n2) ? buf[b2 + i] : 0;
        for (int j = 0; j < 4 && out.size() < nIdx; j++) {
            uint8_t code = c & 0xC0; uint16_t t[3];
            size_t L = out.size();
            if (code == 0xC0) { if (si + 3 > seq.size()) return false; t[0] = seq[si]; t[1] = seq[si + 1]; t[2] = seq[si + 2]; si += 3; }
            else {
                if (L < 3 || si >= seq.size()) return false;
                if (code == 0x80) { t[0] = out[L - 2]; t[1] = out[L - 3]; }
                else if (code == 0x40) { t[0] = out[L - 1]; t[1] = out[L - 2]; }
                else { t[0] = out[L - 3]; t[1] = out[L - 1]; }
                t[2] = seq[si++];
            }
            out.insert(out.end(), t, t + 3);
            c = (uint8_t)(c << 2);
        }
    }
    out.resize(nIdx);
    return true;
}

static float UnpackCellNormal(uint32_t v, int size, int shift) {
    int sh = 32 - size - shift;
    int sv = ((int)(v << sh)) >> (32 - size);
    return sv / (float)((1 << (size - 1)) - 1);
}

// 24-bit unit vector of the PS3 primary buffer (encoding 9; normals and tangents of skinned meshes).
// Verified with a_m_m_mexlabor_01.cdd: bits 23..14 = A, 13..4 = B (10 bits, range +-1/sqrt2), bits 3..2 = omitted component (the largest one:
// 0 = x -> A=y,B=z; 1 = y -> A=x,B=z; 2 = z -> A=x,B=y), bit 1 = sign of w (tangent; 1 in normals), bit 0 = sign of the omitted component.
// The omitted one is sqrt(1-a^2-b^2). Mean correlation with the geometric normal 0.965; |N.T| = 0.002.
static void UnpackUnitVec24(uint32_t v, float out[3], float& w) {
    const float R = 0.70710678f;
    float a = ((float)((v >> 14) & 0x3FF) / 1023.0f * 2.0f - 1.0f) * R, b = ((float)((v >> 4) & 0x3FF) / 1023.0f * 2.0f - 1.0f) * R;
    float d = std::sqrt(std::max(0.0f, 1.0f - a * a - b * b)); if (!(v & 1)) d = -d;
    uint32_t idx = (v >> 2) & 3;
    if (idx == 0) { out[0] = d; out[1] = a; out[2] = b; }
    else if (idx == 1) { out[0] = a; out[1] = d; out[2] = b; }
    else { out[0] = a; out[1] = b; out[2] = d; }
    w = (v & 2) ? 1.0f : -1.0f;
}

static bool ReadGeometryCell(const M7& m, const uint8_t* g, Gen8Geometry& geo, ReadReport& rep, const std::string& label) {
    uint32_t nsub = m.U32(g, 0x20);
    const uint8_t* subs = m.At(m.U32(g, 0x0C), (size_t)nsub * 0x90);
    if (!nsub || nsub > 64 || !subs) { rep.error = label + ": SPU sub-geometries out of range."; return false; }
    geo.hasColour0 = geo.hasColour1 = geo.hasTangent = geo.hasBlend = false;
    geo.numUV = 0;
    bool anyCol = false, anyTan = false, anyUV = false;
    for (uint32_t si = 0; si < nsub; si++) {
        const uint8_t* s = subs + (size_t)si * 0x90;
        uint32_t vcount = m.U16(s, 8), icount = m.U16(s, 0xA);
        uint32_t base = (uint32_t)geo.vertices.size();
        if (base + vcount > 65535) { rep.error = label + ": too many vertices when joining sub-geometries."; return false; }
        // --- indices
        size_t isz = m.U16(s, 0x14), iav = 0;
        const uint8_t* ip = m.At(m.U32(s, 0x10), isz, &iav);
        if (!ip) { rep.error = label + ": EDGE indices out of range."; return false; }
        std::vector<uint16_t> idx;
        if (icount) {
            if (!EdgeDecompressIndexes(ip, std::min(iav, isz), icount, idx)) { rep.error = label + ": invalid EDGE indices."; return false; }
            for (uint16_t v : idx) if (v >= vcount) { rep.error = label + ": EDGE index outside the vertex buffer (" + std::to_string(v) + " >= " + std::to_string(vcount) + ", n=" + std::to_string(icount) + ")."; return false; }
        }
        // --- positions (primary decl 0)
        const uint8_t* decl = m.At(m.U32(s, 0x68), 8);
        const uint8_t* posb = m.At(m.U32(s, 0x18), 1);
        const uint8_t* offb = m.At(m.U32(s, 0x60), 12);
        if (!decl || !posb || !offb) { rep.error = label + ": primary positions buffer out of range."; return false; }
        uint32_t stride = decl[1], nsem = decl[0];
        const uint8_t* blocks = decl + 8;
        if (!m.At(m.U32(s, 0x68), 8 + (size_t)nsem * 8 + 8)) { rep.error = label + ": primary declaration out of range."; return false; }
        if (!m.At(m.U32(s, 0x18), (size_t)stride * vcount)) { rep.error = label + ": positions out of range."; return false; }
        std::vector<Gen8Vertex> vs(vcount);
        bool gotPos = false;
        for (uint32_t k = 0; k < nsem; k++) {
            const uint8_t* e = blocks + k * 8;
            if (e[3] != 1) continue;               // POS only
            if (e[1] != 8) { rep.error = label + ": unknown position encoding (" + std::to_string(e[1]) + ")."; return false; }
            const uint8_t* bits = blocks + e[6];
            uint32_t ib[3], mb[3];
            for (int c = 0; c < 3; c++) { ib[c] = bits[c * 2]; mb[c] = bits[c * 2 + 1]; }
            if (ib[0] + mb[0] + ib[1] + mb[1] + ib[2] + mb[2] > 64) { rep.error = label + ": invalid position bit widths."; return false; }
            int32_t off[3]; for (int c = 0; c < 3; c++) off[c] = (int32_t)m.U32(offb, c * 4);
            for (uint32_t v = 0; v < vcount; v++) {
                const uint8_t* pv = posb + (size_t)v * stride + e[0];
                uint64_t raw = 0; for (int q = 0; q < 8; q++) raw = (raw << 8) | (q < (int)(stride - e[0]) ? pv[q] : 0);
                uint32_t tot = ib[0] + mb[0] + ib[1] + mb[1] + ib[2] + mb[2];
                int sh = 64; float* pf[3] = { &vs[v].px, &vs[v].py, &vs[v].pz };
                (void)tot;
                for (int c = 0; c < 3; c++) {
                    uint32_t w = ib[c] + mb[c]; sh -= (int)w;
                    int64_t x = (int64_t)((raw >> sh) & ((w >= 64) ? ~0ull : ((1ull << w) - 1)));
                    *pf[c] = (float)((double)(x + off[c]) / (double)(1ull << mb[c]));
                }
            }
            gotPos = true;
        }
        if (!gotPos) { rep.error = label + ": no position semantic."; return false; }
        // --- secondary buffer
        const uint8_t* sd = m.At(m.U32(s, 0x74), 8);
        uint32_t secSz = m.U32(s, 0x30);
        const uint8_t* sec = m.At(m.U32(s, 0x2C), 1);
        if (sd && sec && vcount) {
            uint32_t sstride = secSz / vcount, sn = sd[0];
            const uint8_t* sb = sd + 8;
            if (!m.At(m.U32(s, 0x74), 8 + (size_t)sn * 8) || !m.At(m.U32(s, 0x2C), (size_t)sstride * vcount)) { rep.error = label + ": secondary buffer out of range."; return false; }
            for (uint32_t v = 0; v < vcount; v++) {
                const uint8_t* vp = sec + (size_t)v * sstride;
                Gen8Vertex& gv = vs[v];
                for (uint32_t k = 0; k < sn; k++) {
                    const uint8_t* e = sb + k * 8; const uint8_t* f = vp + e[0];
                    if (e[0] + 4 > sstride) continue;
                    switch (e[3]) {
                    case 2: { uint32_t r = m.U32(f); gv.nx = UnpackCellNormal(r, 11, 0); gv.ny = UnpackCellNormal(r, 11, 11); gv.nz = UnpackCellNormal(r, 10, 22); break; }
                    case 9: { uint8_t R = f[0], G = f[1], B = f[2], A = f[3]; gv.colour0Raw = (uint32_t)B | ((uint32_t)G << 8) | ((uint32_t)R << 16) | ((uint32_t)A << 24); anyCol = true; break; }
                    case 5: gv.uv[0][0] = DecodeHalf(m.U16(f, 0)); gv.uv[0][1] = DecodeHalf(m.U16(f, 2)); anyUV = true;
                        if (e[2] == 4 && e[0] + 8 <= sstride) { gv.uv[1][0] = DecodeHalf(m.U16(f, 4)); gv.uv[1][1] = DecodeHalf(m.U16(f, 6)); geo.numUV = std::max<uint8_t>(geo.numUV, 2); }
                        break;
                    case 6: gv.uv[1][0] = DecodeHalf(m.U16(f, 0)); gv.uv[1][1] = DecodeHalf(m.U16(f, 2)); geo.numUV = std::max<uint8_t>(geo.numUV, 2); break;
                    case 3: if (e[0] + 8 <= sstride) {
                        const float k2 = 2.0f / 65535.0f, k1 = 1.0f / 65535.0f;
                        gv.tx = m.S16(f, 0) * k2 + k1; gv.ty = m.S16(f, 2) * k2 + k1; gv.tz = m.S16(f, 4) * k2 + k1;
                        gv.tw = (m.S16(f, 6) * k2 + k1) < 0 ? -1.0f : 1.0f; anyTan = true; }
                        break;
                    default: break;
                    }
                }
            }
        } else rep.warnings.push_back(label + ": no secondary buffer (normals/UV)");
        // --- second primary buffer (+0x6C decl, +0x1C data): normals / tangents (encoding 9, 3 bytes) and colors (4 bytes) of the real meshes
        {
            uint32_t d1p = m.U32(s, 0x6C), b1p = m.U32(s, 0x1C), d1sz = m.U16(s, 0x7A);
            const uint8_t* d1 = d1p && d1sz ? m.At(d1p, 8) : nullptr;
            if (d1 && b1p && vcount) {
                uint32_t st1 = d1[1], n1 = d1[0];
                const uint8_t* buf1 = m.At(b1p, (size_t)st1 * vcount);
                if (buf1 && st1 && m.At(d1p, 8 + (size_t)n1 * 8)) {
                    for (uint32_t v = 0; v < vcount; v++) {
                        const uint8_t* vp = buf1 + (size_t)v * st1; Gen8Vertex& gv = vs[v];
                        for (uint32_t k = 0; k < n1; k++) {
                            const uint8_t* e = d1 + 8 + k * 8;
                            if (e[1] == 9 && e[0] + 3 <= st1 && (e[3] == 2 || e[3] == 3)) {
                                uint32_t r = ((uint32_t)vp[e[0]] << 16) | ((uint32_t)vp[e[0] + 1] << 8) | vp[e[0] + 2]; float u[3], w;
                                UnpackUnitVec24(r, u, w);
                                if (e[3] == 2) { gv.nx = u[0]; gv.ny = u[1]; gv.nz = u[2]; }
                                else { gv.tx = u[0]; gv.ty = u[1]; gv.tz = u[2]; gv.tw = w; anyTan = true; }
                            } else if (e[1] == 4 && e[3] == 9 && e[0] + 4 <= st1) {
                                const uint8_t* f = vp + e[0];
                                gv.colour0Raw = (uint32_t)f[2] | ((uint32_t)f[1] << 8) | ((uint32_t)f[0] << 16) | ((uint32_t)f[3] << 24); anyCol = true;
                            }
                        }
                    }
                }
            }
        }
        // --- PS3 skinning: 8-byte-per-vertex buffer = 4 pairs (weight u8, local index u8) that add up to 255 (+0x3C = 8*vcount, +0x40 = pointer).
        // Palette: 2 ranges of 48-byte matrices of the skeleton: [0, nA) and [offB/48, offB/48 + nB) with +0x34 = offB, +0x38 = {sizeA, sizeB} (u16).
        // Verified with head_000_u (indices 28/29/30 -> bones 76/77/78 = L_Lid/L_Eye/L_Cheek, 42 -> 90 = Jaw; same symmetric pattern on the R side).
        if (m.U32(s, 0x40) && m.U16(s, 0x3C) == vcount * 8u && vcount) {
            const uint8_t* sk = m.At(m.U32(s, 0x40), (size_t)vcount * 8);
            if (sk) {
                std::vector<uint16_t> pal;
                uint32_t offB = m.U32(s, 0x34) / 48, nA = m.U16(s, 0x38) / 48, nB = m.U16(s, 0x3A) / 48;
                for (uint32_t i = 0; i < nA; i++) pal.push_back((uint16_t)i);
                for (uint32_t i = 0; i < nB; i++) pal.push_back((uint16_t)(offB + i));
                if (!pal.empty()) {
                    auto localOf = [&](uint16_t bone) -> uint8_t {
                        for (size_t k = 0; k < geo.boneIds.size(); k++) if (geo.boneIds[k] == bone) return (uint8_t)k;
                        geo.boneIds.push_back(bone); return (uint8_t)(geo.boneIds.size() - 1);
                    };
                    bool okPal = true;
                    for (uint32_t v = 0; v < vcount && okPal; v++) {
                        uint32_t wr = 0, ir = 0;
                        for (int k = 0; k < 4; k++) {
                            uint8_t w = sk[v * 8 + k * 2], bi = sk[v * 8 + k * 2 + 1];
                            uint16_t bone = bi < pal.size() ? pal[bi] : (uint16_t)0;
                            if (w && bi >= pal.size()) okPal = false;
                            uint8_t li = w ? localOf(bone) : 0;
                            wr |= (uint32_t)w << (8 * k); ir |= (uint32_t)li << (8 * k);
                        }
                        vs[v].weightsRaw = wr; vs[v].indicesRaw = ir;
                    }
                    if (okPal && geo.boneIds.size() <= 255) geo.hasBlend = true;
                    else rep.warnings.push_back(label + ": inconsistent PS3 bone palette; the mesh is imported without skin.");
                }
            }
        }
        // --- idxType 0x34 (vehicles/props with one bone per vertex, like pbus.cft): 1 byte of palette index per vertex, weight 255.
        else if (m.U32(s, 0x40) && vcount && m.U16(s, 0x3C) == ((vcount + 15u) & ~15u) && m.U16(s, 0x3C) != vcount * 8u) {
            const uint8_t* sk = m.At(m.U32(s, 0x40), vcount);
            if (sk) {
                std::vector<uint16_t> pal;
                uint32_t offB = m.U32(s, 0x34) / 48, nA = m.U16(s, 0x38) / 48, nB = m.U16(s, 0x3A) / 48;
                for (uint32_t i = 0; i < nA; i++) pal.push_back((uint16_t)i);
                for (uint32_t i = 0; i < nB; i++) pal.push_back((uint16_t)(offB + i));
                bool okPal = !pal.empty();
                for (uint32_t v = 0; v < vcount && okPal; v++) if (sk[v] >= pal.size()) okPal = false;
                if (okPal) {
                    for (uint32_t v = 0; v < vcount; v++) {
                        uint16_t bone = pal[sk[v]];
                        size_t li = 0;
                        for (; li < geo.boneIds.size(); li++) if (geo.boneIds[li] == bone) break;
                        if (li == geo.boneIds.size()) geo.boneIds.push_back(bone);
                        vs[v].weightsRaw = 0xFFu; vs[v].indicesRaw = (uint32_t)li;
                    }
                    if (geo.boneIds.size() <= 255) geo.hasBlend = true;
                } else rep.warnings.push_back(label + ": inconsistent PS3 bone palette (0x34); the mesh is imported without skin.");
            }
        }
        if (getenv("GTAC_DBG")) fprintf(stderr, "SKINDBG v=%u sk3C=%u ptr40=%x blend=%d idxType=%02x\n", vcount, (unsigned)m.U16(s, 0x3C), m.U32(s, 0x40), (int)geo.hasBlend, (unsigned)(m.U16(s, 6) >> 8));
        for (auto& v : vs) geo.vertices.push_back(v);
        for (uint16_t v : idx) geo.indices.push_back((uint16_t)(v + base));
    }
    geo.hasColour0 = anyCol; geo.hasTangent = anyTan;
    if (anyUV) geo.numUV = std::max<uint8_t>(geo.numUV, 1);
    rep.vertices += (uint32_t)geo.vertices.size(); rep.indices += (uint32_t)geo.indices.size(); rep.geometries++;
    return true;
}

} // namespace

static bool ReadGen7DrawableImpl(const gtac::Rsc7File& file, size_t rootOffset, Gen8Drawable& out, ReadReport& rep, bool frag) {
    out = Gen8Drawable{};
    rep = ReadReport{};
    M7 m{ file.Physical, file.Virtual, IsBigEndian(file.SourcePlatform) };

    if (rootOffset + 0x90 > file.Physical.size()) { rep.error = "Physical block too small for a Drawable."; return false; }
    const uint8_t* root = file.Physical.data() + rootOffset;

    // Sanity: in 2013 the pointers carry base 0x5 / 0x6 in the high nibble.
    auto plausible = [&](uint32_t p) { return p == 0 || (p >> 28) == 5 || (p >> 28) == 6; };
    uint32_t shaderGroupPtr = m.U32(root, 0x08), skeletonPtr = m.U32(root, 0x0C);
    if (!plausible(shaderGroupPtr) || !plausible(skeletonPtr) || !plausible(m.U32(root, 0x40))) {
        rep.error = "The physical block does not look like a 2013 Drawable (invalid 32-bit pointers). "
                    "If it is a Gen8 (modern PC ydr) it does not need conversion to Gen8.";
        return false;
    }

    out.bboxMin = { m.F32(root, 0x20), m.F32(root, 0x24), m.F32(root, 0x28) };
    out.bboxMax = { m.F32(root, 0x30), m.F32(root, 0x34), m.F32(root, 0x38) };
    if (!frag) out.name = m.Str(m.U32(root, 0x7C));
    for (int i = 0; i < 4; i++) {
        out.lodDistance[i] = m.F32(root, 0x50 + i * 4);
        out.renderMask[i] = m.U32(root, 0x60 + i * 4);
    }
    if (!frag) {
        uint16_t ln = m.U16(root, 0x84);
        if (ln) {
            const uint8_t* lb = m.At(m.U32(root, 0x80), (size_t)ln * kLight7Size);
            if (!lb) rep.warnings.push_back("Lights (CLightAttr) out of range: not imported.");
            else for (uint16_t i = 0; i < ln; i++) {
                std::vector<uint8_t> L(kLightSize);
                ConvertLight(lb + (size_t)i * kLight7Size, L.data(), true);
                out.lights.push_back(std::move(L));
            }
        }
    }

    // ---------------- ShaderGroup ----------------
    if (shaderGroupPtr) {
        const uint8_t* sg = m.At(shaderGroupPtr, 16);
        if (!sg) { rep.error = "ShaderGroup out of range."; return false; }
        if (uint32_t tdp = m.U32(sg, 4)) {
            ReadReport tr;
            if (ReadGen7TexDictAt(file, tdp, out.textures, tr)) {
                for (auto& w : tr.warnings) rep.warnings.push_back("Embedded textures: " + w);
            } else if (!tr.error.empty() && m.At(tdp, 0x20) && m.U16(m.At(tdp, 0x20), 0x1C))
                rep.warnings.push_back("Embedded textures not imported: " + tr.error);
        }
        uint16_t shCount = m.U16(sg, 0x0C);
        const uint8_t* arr = shCount ? m.At(m.U32(sg, 8), (size_t)shCount * 4) : nullptr;
        if (shCount && !arr) { rep.error = "Shader array out of range."; return false; }
        for (uint16_t i = 0; i < shCount; i++) {
            const uint8_t* sh = m.At(m.U32(arr, (size_t)i * 4), 32);
            if (!sh) { rep.error = "Shader " + std::to_string(i) + " out of range."; return false; }
            Gen8Shader s;
            s.nameHash = m.U32(sh, 4);
            s.fileHash = m.U32(sh, 0x10);
            uint8_t pcount = sh[8];
            uint16_t sizeBlock = m.U16(sh, 0x0C);
            uint16_t mask = m.U16(sh, 0x16);
            s.renderBucket = 0;
            for (int b = 0; b < 8; b++) if (mask & (1u << b)) { s.renderBucket = (uint8_t)b; break; }
            if (!(mask & 0xFF)) s.renderBucket = sh[9];
            if (pcount) {
                const uint8_t* pb = m.At(m.U32(sh, 0), (size_t)sizeBlock + (size_t)pcount * 4);
                if (!pb || sizeBlock < (size_t)pcount * 8) { rep.error = "Shader parameter block " + std::to_string(i) + " out of range."; return false; }
                for (uint8_t k = 0; k < pcount; k++) {
                    const uint8_t* e = pb + (size_t)k * 8;
                    Gen8ShaderParam p;
                    p.hasHash = true; p.hash = m.U32(pb, (size_t)sizeBlock + (size_t)k * 4);
                    uint8_t type = e[0];
                    uint32_t dptr = m.U32(e, 4);
                    if (type == 0) {
                        p.isTexture = true;
                        if (const uint8_t* tex = m.At(dptr, 0x24)) p.textureName = m.Str(m.U32(tex, 0x20));
                    } else if (type <= 16) {
                        const uint8_t* vd = m.At(dptr, (size_t)type * 16);
                        if (!vd) { rep.error = "Vec4 data of a parameter out of range (shader " + std::to_string(i) + ")."; return false; }
                        for (int c = 0; c < 4; c++) p.vec4[c] = m.F32(vd, (size_t)c * 4);
                        for (int v = 1; v < type; v++)
                            for (int c = 0; c < 4; c++) p.extraVec4.push_back(m.F32(vd, (size_t)v * 16 + c * 4));
                    } else { rep.error = "Unknown parameter type (" + std::to_string(type) + ")."; return false; }
                    s.params.push_back(std::move(p));
                }
            }
            out.shaders.push_back(std::move(s));
        }
        rep.shaders = shCount;
    }

    // ---------------- Skeleton ----------------
    if (skeletonPtr) {
        const uint8_t* sk = m.At(skeletonPtr, 0x40);
        if (!sk) { rep.error = "Skeleton out of range."; return false; }
        out.hadSkeleton = true;
        if (!ReadSkeleton7(m, sk, out.skeleton, rep)) return false;
    }

    // ---------------- Models (4 LODs) ----------------
    std::vector<Gen8Model>* lodOut[4] = { &out.modelsHigh, &out.modelsMed, &out.modelsLow, &out.modelsVLow };
    for (int lod = 0; lod < 4; lod++) {
        uint32_t lodPtr = m.U32(root, 0x40 + lod * 4);
        if (!lodPtr) { if (lod == 0 && !frag) { rep.error = "The drawable has no HIGH LOD."; return false; } continue; }
        const uint8_t* lh = m.At(lodPtr, 8);
        if (!lh) { rep.error = "LOD header " + std::to_string(lod) + " out of range."; return false; }
        uint16_t mc = m.U16(lh, 4);
        const uint8_t* marr = mc ? m.At(m.U32(lh, 0), (size_t)mc * 4) : nullptr;
        if (mc && !marr) { rep.error = "Model array out of range."; return false; }
        for (uint16_t mi = 0; mi < mc; mi++) {
            const uint8_t* md = m.At(m.U32(marr, (size_t)mi * 4), 0x1C);
            if (!md) { rep.error = "Model " + std::to_string(mi) + " out of range."; return false; }
            Gen8Model model;
            memcpy(model.skeletonBinding, md + 0x14, 4);
            model.renderMaskFlags = (uint16_t)(md[0x18] | (md[0x19] << 8)); // two bytes (mask, flags), no swap
            uint16_t gc = m.U16(md, 0x08);
            const uint8_t* garr = gc ? m.At(m.U32(md, 0x04), (size_t)gc * 4) : nullptr;
            if (gc && !garr) { rep.error = "Geometry array out of range."; return false; }
            const uint8_t* smap = gc ? m.At(m.U32(md, 0x10), (size_t)gc * 2) : nullptr;
            for (uint16_t gi = 0; gi < gc; gi++) {
                const uint8_t* g = m.At(m.U32(garr, (size_t)gi * 4), 0x40);
                std::string label = "LOD" + std::to_string(lod) + " model " + std::to_string(mi) + " geo " + std::to_string(gi);
                if (!g) { rep.error = label + ": geometry out of range."; return false; }
                Gen8Geometry geo;
                geo.shaderIndex = smap ? m.U16(smap, (size_t)gi * 2) : 0;
                // Child drawable of a fragment without its own ShaderGroup: the shader indices refer to that of the main drawable (copied as-is)
                if (geo.shaderIndex >= out.shaders.size() && !(frag && shaderGroupPtr == 0))
                    rep.warnings.push_back(label + ": shader index out of range.");
                // PS3: the normal geometry is SPU (vt 0x0cb78a00), but dynamic meshes (cloth) use Xenon's grmGeometryQB (vt 0xa4b78a00, Float3 vertices).
                const bool cellSpu = file.SourcePlatform == Platform::Cell && m.U32(g, 0) != 0xa4b78a00u;
                if (!(cellSpu ? ReadGeometryCell(m, g, geo, rep, label) : ReadGeometry7(m, g, geo, rep, label))) return false;
                model.geometries.push_back(std::move(geo));
            }
            lodOut[lod]->push_back(std::move(model));
            rep.models++;
        }
    }
    if (uint32_t bp = frag ? 0 : m.U32(root, 0x8C)) {
        ReadReport br;
        out.bound = ReadGen7BoundAt(file, bp, br);
        for (auto& w : br.warnings) rep.warnings.push_back("Bound: " + w);
        if (!out.bound) rep.warnings.push_back("Drawable bound not imported.");
    }
    return true;
}


bool ReadGen7Drawable(const gtac::Rsc7File& file, size_t rootOffset, Gen8Drawable& out, ReadReport& rep) {
    return ReadGen7DrawableImpl(file, rootOffset, out, rep, false);
}
bool ReadGen7FragDrawable(const gtac::Rsc7File& file, size_t rootOffset, Gen8Drawable& out, ReadReport& rep) {
    return ReadGen7DrawableImpl(file, rootOffset, out, rep, true);
}

bool ReadGen7Dictionary(const gtac::Rsc7File& file, std::vector<Gen8DictEntry>& out, ReadReport& rep) {
    rep = ReadReport{};
    out.clear();
    M7 m{ file.Physical, file.Virtual, IsBigEndian(file.SourcePlatform) };
    if (file.Physical.size() < 0x20) { rep.error = "Physical block too small for a Drawable Dictionary."; return false; }
    const uint8_t* root = file.Physical.data();
    uint16_t hn = m.U16(root, 0x14), dn = m.U16(root, 0x1C);
    const uint8_t* hashes = hn ? m.At(m.U32(root, 0x10), (size_t)hn * 4) : nullptr;
    const uint8_t* ptrs = dn ? m.At(m.U32(root, 0x18), (size_t)dn * 4) : nullptr;
    if (!dn || hn != dn || !hashes || !ptrs) { rep.error = "Does not look like a 2013 Drawable Dictionary."; return false; }
    for (uint16_t i = 0; i < dn; i++) {
        Gen8DictEntry e; e.hash = m.U32(hashes, (size_t)i * 4);
        uint32_t ptr = m.U32(ptrs, (size_t)i * 4);
        if ((ptr >> 28) != 5) { rep.error = "Drawable pointer #" + std::to_string(i) + " invalid."; return false; }
        ReadReport sub;
        if (!ReadGen7Drawable(file, ptr & 0x0FFFFFFFu, e.drawable, sub)) { rep.error = "Drawable #" + std::to_string(i) + ": " + sub.error; return false; }
        rep.models += sub.models; rep.geometries += sub.geometries; rep.shaders += sub.shaders;
        rep.vertices += sub.vertices; rep.indices += sub.indices;
        for (auto& w : sub.warnings) if (std::find(rep.warnings.begin(), rep.warnings.end(), w) == rep.warnings.end()) rep.warnings.push_back(w);
        out.push_back(std::move(e));
    }
    return true;
}

} // namespace gtac::gen8
