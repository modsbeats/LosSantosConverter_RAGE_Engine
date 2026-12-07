// Gen7Writer.cpp - GTAConverter  (see Gen7Writer.h for the layouts)
#include "Gen7Writer.h"
#include "LightConv.h"
#include "ShaderRegs.h"
#include "Gen7Builder.h"
#include "TextureDict.h"
#include <map>
#include <set>
#include "BoundsConv.h"
#include <algorithm>
#include <cmath>
#include "MeshDecimate.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace gtac::gen8 {

namespace {

// Raw type tags (VT), as they are on disk (Xbox 360).
const uint8_t VT_DRAWABLE[4]    = {0x4c, 0x5b, 0x81, 0x00};
const uint8_t VT_FRAGDRAWABLE[4] = {0xec, 0xe1, 0x89, 0x00};   // FragDrawable (children of real xft files)
const uint8_t VT_SHADERGROUP[4] = {0x34, 0x72, 0x8a, 0x00};
const uint8_t VT_TEXREF[4]      = {0x9c, 0xd8, 0x8a, 0x00};
const uint8_t VT_MODEL[4]       = {0x14, 0x4f, 0x8a, 0x00};
const uint8_t VT_GEOMETRY[4]    = {0xa4, 0xb7, 0x8a, 0x00};
const uint8_t VT_VBDESC[4]      = {0x1c, 0xee, 0x8a, 0x00};
const uint8_t VT_IBDESC[4]      = {0x34, 0xed, 0x8a, 0x00};
const uint8_t VT_SKELETON[4]    = {0x78, 0x75, 0x8a, 0x00};


// ---------------------------------------------------------------------
// Vertex encoding (Xbox 360)
// ---------------------------------------------------------------------
uint16_t FloatToHalf(float f) {
    uint32_t x; memcpy(&x, &f, 4);
    uint32_t sign = (x >> 16) & 0x8000u;
    int32_t exp = (int32_t)((x >> 23) & 0xFF);
    uint32_t man = x & 0x7FFFFFu;
    if (exp == 0xFF) return (uint16_t)(sign | 0x7C00u | (man ? 0x200u : 0));
    int32_t e = exp - 127 + 15;
    if (e >= 31) return (uint16_t)(sign | 0x7C00u);
    if (e <= 0) {
        if (e < -10) return (uint16_t)sign;
        man |= 0x800000u;
        uint32_t shift = (uint32_t)(14 - e);
        uint32_t h = man >> shift, rem = man & ((1u << shift) - 1), halfway = 1u << (shift - 1);
        if (rem > halfway || (rem == halfway && (h & 1))) h++;
        return (uint16_t)(sign | h);
    }
    uint32_t h = ((uint32_t)e << 10) | (man >> 13);
    uint32_t rem = man & 0x1FFFu;
    if (rem > 0x1000u || (rem == 0x1000u && (h & 1))) h++;
    return (uint16_t)(sign | h);
}

uint32_t EncodeDec3N(float x, float y, float z, uint32_t w2) {
    auto q = [](float v) -> uint32_t {
        if (!(v == v)) v = 0;
        v = std::max(-1.0f, std::min(1.0f, v));
        return (uint32_t)(int32_t)std::lrintf(v * 511.0f) & 0x3FFu;
    };
    return q(x) | (q(y) << 10) | (q(z) << 20) | ((w2 & 3u) << 30);
}

struct VElem { int sem; int type; size_t off; size_t size; };

// Elements of the Xbox 360 vertex according to the channels of the geometry.
std::vector<VElem> BuildLayout(const Gen8Geometry& g, uint32_t& flags, size_t& stride) {
    std::vector<VElem> e; flags = 0; size_t off = 0;
    auto add = [&](int sem, int type, size_t sz) { e.push_back({sem, type, off, sz}); flags |= 1u << sem; off += sz; };
    add(0, 6, 12);                                   // Position Float3
    if (g.hasBlend) { add(1, 9, 4); add(2, 9, 4); }   // BlendWeights/Indices (Colour)
    add(3, 10, 4);                                   // Normal DEC3N
    if (g.hasColour0) add(4, 9, 4);
    if (g.hasColour1) add(5, 9, 4);
    for (int i = 0; i < g.numUV && i < 4; i++) add(6 + i, 1, 4);  // Half2
    if (g.hasTangent) add(14, 10, 4);                // Tangent DEC3N
    stride = off;
    return e;
}

constexpr uint64_t kDeclTypes = 0xAA1111111199A996ull;

} // namespace


// ---------------------------------------------------------------------------
// Bone palettes. On Xbox 360 each skinned geometry carries a palette
// (bone ids, u16) and the blend indices of the vertices are positions
// in THAT palette; the real maximum observed is 48 (a_c_coyote.xdd: 48 and 43 in
// a 72-bone skeleton). The Gen8 ydr/ydd of peds carry palettes of up to
// the whole skeleton (98 bones). Here each geometry is compacted: the
// really used bones (weight != 0) are computed and, if they exceed 48, the
// geometry is split by triangles into several with <= 48 bones each.
// ---------------------------------------------------------------------------
constexpr size_t kMaxPalette = 48;


// ---------------------------------------------------------------------------
// VertexDeclaration compatibility with the 2013 shaders. Each Xbox 360 vertex
// shader only exists for the declarations that Rockstar compiled:
// in ALL the real files (peds, weapons, cars) there are at most 2
// UV channels (masks 0x5F/0x7F/0xDF/0x405F/0x40DF/0x40FF/0x40D9). A Gen8 (PC)
// Drawable may carry 3-4 UVs or a different set of channels for
// the same shader: the 360 finds no technique for that declaration and crashes
// (fatal failure on load). Here the channel set of each known shader is forced
// (observed in the real carbonizzare.xft) and, for the rest, <= 2 UV.
// ---------------------------------------------------------------------------
static void ComputeTangentsFromUV(Gen8Geometry& g) {
    size_t n = g.vertices.size();
    std::vector<float> tan(n * 3, 0.f), bit(n * 3, 0.f);
    for (size_t t = 0; t + 2 < g.indices.size(); t += 3) {
        uint16_t i0 = g.indices[t], i1 = g.indices[t + 1], i2 = g.indices[t + 2];
        if (i0 >= n || i1 >= n || i2 >= n) continue;
        const Gen8Vertex &a = g.vertices[i0], &b = g.vertices[i1], &c = g.vertices[i2];
        float e1[3] = { b.px - a.px, b.py - a.py, b.pz - a.pz }, e2[3] = { c.px - a.px, c.py - a.py, c.pz - a.pz };
        float du1 = b.uv[0][0] - a.uv[0][0], dv1 = b.uv[0][1] - a.uv[0][1], du2 = c.uv[0][0] - a.uv[0][0], dv2 = c.uv[0][1] - a.uv[0][1];
        float det = du1 * dv2 - du2 * dv1;
        if (std::fabs(det) < 1e-12f) continue;
        float r = 1.f / det;
        float T[3], Bt[3];
        for (int k = 0; k < 3; k++) { T[k] = (e1[k] * dv2 - e2[k] * dv1) * r; Bt[k] = (e2[k] * du1 - e1[k] * du2) * r; }
        for (uint16_t i : { i0, i1, i2 }) for (int k = 0; k < 3; k++) { tan[i * 3 + k] += T[k]; bit[i * 3 + k] += Bt[k]; }
    }
    for (size_t i = 0; i < n; i++) {
        Gen8Vertex& v = g.vertices[i];
        float nx = v.nx, ny = v.ny, nz = v.nz;
        float tx = tan[i * 3], ty = tan[i * 3 + 1], tz = tan[i * 3 + 2];
        float d = nx * tx + ny * ty + nz * tz;
        tx -= nx * d; ty -= ny * d; tz -= nz * d;
        float l = std::sqrt(tx * tx + ty * ty + tz * tz);
        if (l < 1e-8f) { v.tx = 1; v.ty = 0; v.tz = 0; v.tw = 1; continue; }
        tx /= l; ty /= l; tz /= l;
        float cx = ny * tz - nz * ty, cy = nz * tx - nx * tz, cz = nx * ty - ny * tx;
        float w = (cx * bit[i * 3] + cy * bit[i * 3 + 1] + cz * bit[i * 3 + 2]) < 0 ? -1.f : 1.f;
        v.tx = tx; v.ty = ty; v.tz = tz; v.tw = w;
    }
}

static void AdaptVertexLayouts(Gen8Drawable& d, WriteReport& rep) {
    std::vector<Gen8Model>* lods[4] = { &d.modelsHigh, &d.modelsMed, &d.modelsLow, &d.modelsVLow };
    size_t capped = 0, forced = 0;
    for (auto* lod : lods) for (auto& m : *lod) for (auto& g : m.geometries) {
        if (g.numUV > 2) { g.numUV = 2; capped++; }
        uint32_t nh = g.shaderIndex < d.shaders.size() ? d.shaders[g.shaderIndex].nameHash : 0;
        bool changed = false;
        if (nh == 0x7c98d207u) {            // vehicle_vehglass: 0xDF (pos, blend, normal, col0, uv0, uv1)
            if (g.numUV < 2) { for (auto& v : g.vertices) { v.uv[1][0] = v.uv[0][0]; v.uv[1][1] = v.uv[0][1]; } g.numUV = 2; changed = true; }
            if (g.hasTangent || g.hasColour1) changed = true;
            g.hasTangent = false; g.hasColour1 = false; g.hasColour0 = true;
        } else if (nh == 0xffe6fbeau) {     // vehicle_badges: 0x405F (pos, blend, normal, col0, uv0, tangent)
            if (g.numUV != 1) { g.numUV = 1; changed = true; }
            if (!g.hasTangent) { ComputeTangentsFromUV(g); g.hasTangent = true; changed = true; }
            if (g.hasColour1) { g.hasColour1 = false; changed = true; }
            g.hasColour0 = true;
        }
        if (changed) forced++;
        { uint32_t fl; size_t st; BuildLayout(g, fl, st);
          static const uint32_t ok[] = { 0x5F, 0x7F, 0xDF, 0x405F, 0x40DF, 0x40FF, 0x40D9 };
          bool known = false; for (uint32_t k : ok) if (k == fl) known = true;
          if (!known) { char b[160]; snprintf(b, sizeof b, "Vertex declaration 0x%X (shader 0x%08X) does not appear in any real 2013 file; the console may have no technique for it.", fl, nh); rep.warnings.push_back(b); } }
    }
    if (capped) rep.warnings.push_back("Vertex declaration: " + std::to_string(capped) + " geometry(ies) with >2 UV channels trimmed to 2 (the Xbox 360 has no declaration for more).");
    if (forced) rep.warnings.push_back("Vertex declaration: " + std::to_string(forced) + " geometry(ies) adjusted to the real 2013 shader declaration (vehicle_vehglass / vehicle_badges).");
}

static void CompactBonePalettes(Gen8Drawable& d, WriteReport& rep) {
    std::vector<Gen8Model>* lods[4] = { &d.modelsHigh, &d.modelsMed, &d.modelsLow, &d.modelsVLow };
    size_t splitGeos = 0, compacted = 0;
    for (auto* lod : lods) {
        for (auto& model : *lod) {
            std::vector<Gen8Geometry> out;
            for (auto& g : model.geometries) {
                bool need = g.hasBlend && !g.vertices.empty() && (g.boneIds.empty() || g.boneIds.size() > kMaxPalette);
                if (!need) { out.push_back(std::move(g)); continue; }
                auto boneOf = [&](uint32_t idx) -> uint16_t {
                    return g.boneIds.empty() ? (uint16_t)idx : (idx < g.boneIds.size() ? g.boneIds[idx] : (uint16_t)idx);
                };
                // bones used per vertex (weight != 0; if all 0, the first one)
                std::vector<std::vector<uint16_t>> vb(g.vertices.size());
                for (size_t i = 0; i < g.vertices.size(); i++) {
                    const Gen8Vertex& v = g.vertices[i];
                    for (int sl = 0; sl < 4; sl++)
                        if ((v.weightsRaw >> (8 * sl)) & 0xFF) vb[i].push_back(boneOf((v.indicesRaw >> (8 * sl)) & 0xFF));
                    if (vb[i].empty()) vb[i].push_back(boneOf(v.indicesRaw & 0xFF));
                }
                // greedy distribution of triangles into groups of <= kMaxPalette bones
                struct Group { std::vector<uint16_t> bones; std::vector<uint8_t> has; std::vector<size_t> tris; };
                std::vector<Group> groups(1);
                groups[0].has.assign(65536, 0);
                size_t ntri = g.indices.size() / 3;
                for (size_t t = 0; t < ntri; t++) {
                    std::vector<uint16_t> tb;
                    for (int k = 0; k < 3; k++) {
                        uint16_t vi = g.indices[t * 3 + k];
                        if (vi >= vb.size()) continue;
                        for (uint16_t b : vb[vi]) if (std::find(tb.begin(), tb.end(), b) == tb.end()) tb.push_back(b);
                    }
                    size_t add = 0;
                    for (uint16_t b : tb) if (!groups.back().has[b]) add++;
                    if (groups.back().bones.size() + add > kMaxPalette) {
                        groups.emplace_back(); groups.back().has.assign(65536, 0);
                    }
                    Group& gr = groups.back();
                    for (uint16_t b : tb) if (!gr.has[b]) { gr.has[b] = 1; gr.bones.push_back(b); }
                    gr.tris.push_back(t);
                }
                if (groups.size() > 1) splitGeos += groups.size() - 1; else compacted++;
                for (auto& gr : groups) {
                    Gen8Geometry ng;
                    ng.hasColour0 = g.hasColour0; ng.hasColour1 = g.hasColour1; ng.hasTangent = g.hasTangent;
                    ng.hasBlend = true; ng.numUV = g.numUV; ng.shaderIndex = g.shaderIndex;
                    std::sort(gr.bones.begin(), gr.bones.end());
                    ng.boneIds = gr.bones;
                    if (ng.boneIds.empty()) ng.boneIds.push_back(0);
                    std::vector<int32_t> posOf(65536, -1);
                    for (size_t i = 0; i < ng.boneIds.size(); i++) posOf[ng.boneIds[i]] = (int32_t)i;
                    std::vector<int32_t> newIdx(g.vertices.size(), -1);
                    std::vector<uint8_t> used(g.vertices.size(), 0);
                    for (size_t t : gr.tris) for (int k = 0; k < 3; k++) { uint16_t vi = g.indices[t * 3 + k]; if (vi < used.size()) used[vi] = 1; }
                    for (size_t i = 0; i < g.vertices.size(); i++) {
                        if (!used[i]) continue;
                        Gen8Vertex v = g.vertices[i];
                        uint32_t ind = 0;
                        for (int sl = 0; sl < 4; sl++) {
                            if (!((v.weightsRaw >> (8 * sl)) & 0xFF)) continue;
                            int32_t pos = posOf[boneOf((g.vertices[i].indicesRaw >> (8 * sl)) & 0xFF)];
                            ind |= (uint32_t)(pos < 0 ? 0 : pos) << (8 * sl);
                        }
                        v.indicesRaw = ind;
                        newIdx[i] = (int32_t)ng.vertices.size();
                        ng.vertices.push_back(v);
                    }
                    for (size_t t : gr.tris) for (int k = 0; k < 3; k++) {
                        uint16_t vi = g.indices[t * 3 + k];
                        ng.indices.push_back((uint16_t)(vi < newIdx.size() && newIdx[vi] >= 0 ? newIdx[vi] : 0));
                    }
                    out.push_back(std::move(ng));
                }
            }
            model.geometries = std::move(out);
        }
    }
    if (splitGeos || compacted)
        rep.warnings.push_back("Bone palettes compacted to <= 48 per geometry (" + std::to_string(compacted) + " compacted, " + std::to_string(splitGeos) + " extra geometries from splitting).");
}

// ---------------------------------------------------------------------------
// PS3 (Cell): grmGeometryGCM geometry (0x30) + N x grmSpuGeometry (0x90).
// Format derived from the real prop_test_bed.cdr and head_000_u.cdd (see Gen7Reader
// ReadGeometryCell, which reads it back). Each sub-geometry: EDGE indices
// (every triangle with code 0xC0 = 3 explicit indices; it is valid but less
// compressed than Rockstar's), positions in relative fixed point with their
// offsets buffer, and secondary buffer (normal X11Y11Z10 / color / UV half2 /
// tangent s16) in the graphics block.
// ---------------------------------------------------------------------------
static bool gCellTarget = false;
static bool gCellHasSkel = false;
constexpr size_t kCellMaxVerts = 1000, kCellMaxTris = 1700;

struct CellChunk { std::vector<uint32_t> verts; std::vector<uint16_t> idx; };   // local idx, already renumbered by first appearance

// Size (in matrices) of the PS3 two-range palette for a set of bones: same split as EmitCellGeometry. The real maximum observed is 76.
static uint32_t CellPaletteSize(const std::set<uint32_t>& bones) {
    if (bones.empty()) return 0;
    std::vector<uint32_t> U(bones.begin(), bones.end());
    uint32_t mx = U.back(), best = mx + 1;
    for (size_t i = 0; i + 1 < U.size(); i++) { uint32_t tot = (U[i] + 1) + (mx - U[i + 1] + 1); if (tot < best) best = tot; }
    return best;
}
constexpr uint32_t kCellMaxPalette = 76;

// PS3 geometry type (real samples: prop_test_bed / mexlabor, head_000_u / pbus.cft, rifle, mexf.cft):
//  0 = prop without skeleton (idxType 0x30, normal X11Y11Z10 in the secondary, no bone buffer)
//  1 = skin with weights (0x31): 8 bytes/vertex (4 weight,index pairs); normal(+tangent) in the 2nd primary buffer
//  2 = one bone per vertex (0x34): 1 byte/vertex (palette index); 2nd primary buffer = normal + color (+ tangent); secondary only UV
struct CellMode { int kind = 0; int rigidBone = -1; uint32_t maxV = 1000, maxT = 1700; };
static CellMode CellModeOf(const Gen8Geometry& g, bool hasSkel, const uint8_t binding[4]) {
    CellMode m;
    const bool skinned = g.hasBlend && !g.vertices.empty();
    bool multi = false;
    if (skinned) for (auto& v : g.vertices) { int n = 0; for (int k = 0; k < 4; k++) if ((v.weightsRaw >> (8 * k)) & 0xFF) n++; if (n > 1) { multi = true; break; } }
    if (skinned) m.kind = multi ? 1 : 2;
    else if (hasSkel && binding && binding[0] > 0) { m.kind = 2; m.rigidBone = binding[3]; }
    if (m.kind == 2) { if (g.hasTangent) { m.maxV = 864; m.maxT = 655; } else { m.maxV = 1080; m.maxT = 959; } }   // real limits of pbus.cft (p44 <= 32256)
    return m;
}

static std::vector<CellChunk> CellSplit(const Gen8Geometry& g, uint32_t maxV = kCellMaxVerts, uint32_t maxT = kCellMaxTris) {
    std::vector<CellChunk> out;
    CellChunk cur; std::map<uint32_t, uint16_t> mp; std::set<uint32_t> bones;
    auto flush = [&]() { if (!cur.idx.empty()) out.push_back(std::move(cur)); cur = CellChunk(); mp.clear(); };
    size_t nt = g.indices.size() / 3;
    for (size_t t = 0; t < nt; t++) {
        uint32_t tri[3] = { g.indices[t * 3], g.indices[t * 3 + 1], g.indices[t * 3 + 2] };
        size_t fresh = 0;
        for (int k = 0; k < 3; k++) if (!mp.count(tri[k])) { bool dup = false; for (int j = 0; j < k; j++) if (tri[j] == tri[k]) dup = true; if (!dup) fresh++; }
        bool boneFlush = false;
        if (g.hasBlend) {
            std::set<uint32_t> nb = bones;
            for (int k = 0; k < 3; k++) {
                const Gen8Vertex& v = g.vertices[tri[k]];
                for (int q = 0; q < 4; q++) if ((v.weightsRaw >> (8 * q)) & 0xFF) { uint8_t li = (uint8_t)(v.indicesRaw >> (8 * q)); nb.insert(li < g.boneIds.size() ? g.boneIds[li] : li); }
            }
            if (nb.size() != bones.size() && !cur.idx.empty() && CellPaletteSize(nb) > kCellMaxPalette) boneFlush = true;
        }
        if (boneFlush || cur.verts.size() + fresh > maxV || cur.idx.size() / 3 + 1 > maxT) { flush(); bones.clear(); fresh = 0; for (int k = 0; k < 3; k++) { bool dup = false; for (int j = 0; j < k; j++) if (tri[j] == tri[k]) dup = true; if (!dup) fresh++; } }
        if (g.hasBlend) for (int k = 0; k < 3; k++) {
            const Gen8Vertex& v = g.vertices[tri[k]];
            for (int q = 0; q < 4; q++) if ((v.weightsRaw >> (8 * q)) & 0xFF) { uint8_t li = (uint8_t)(v.indicesRaw >> (8 * q)); bones.insert(li < g.boneIds.size() ? g.boneIds[li] : li); }
        }
        for (int k = 0; k < 3; k++) {
            auto it = mp.find(tri[k]);
            if (it == mp.end()) { it = mp.emplace(tri[k], (uint16_t)cur.verts.size()).first; cur.verts.push_back(tri[k]); }
            cur.idx.push_back(it->second);
        }
    }
    flush();
    return out;
}

static int BitLen(uint64_t v) { int n = 0; while (v) { n++; v >>= 1; } return n; }

// EDGE indices: 8-byte header {u16 cnt, u16 base, u16 bytes1bit, u8 nbits, 0}, 1-bit sequence,
// 2-bit control per triangle, N-bit stream with deltas of 8 lanes.
// Control codes: 0xC0 = 3 new indices; 0x80/0x40/0x00 = the triangle shares an edge with the previous one
// (out[L-2],out[L-3] / out[L-1],out[L-2] / out[L-3],out[L-1]) and only contributes 1 index. The vertices are renumbered
// by first appearance in the sequence (`order[new] = old`).
static std::vector<uint8_t> EdgeCompressIndexes(const std::vector<uint16_t>& idx, std::vector<uint16_t>& order) {
    size_t nIdx = idx.size(), nt = nIdx / 3;
    std::vector<uint16_t> out; out.reserve(nIdx);
    std::vector<uint8_t> codes(nt);
    std::vector<uint16_t> seq;                              // ids viejos
    for (size_t t = 0; t < nt; t++) {
        uint16_t tri[3] = { idx[t * 3], idx[t * 3 + 1], idx[t * 3 + 2] };
        size_t L = out.size(); bool done = false;
        if (L >= 3) {
            const uint16_t pa[3][2] = { { out[L - 2], out[L - 3] }, { out[L - 1], out[L - 2] }, { out[L - 3], out[L - 1] } };
            const uint8_t cd[3] = { 0x80, 0x40, 0x00 };
            for (int c = 0; c < 3 && !done; c++)
                for (int r = 0; r < 3 && !done; r++) {
                    uint16_t r0 = tri[r], r1 = tri[(r + 1) % 3], r2 = tri[(r + 2) % 3];
                    if (r0 == pa[c][0] && r1 == pa[c][1]) { out.push_back(r0); out.push_back(r1); out.push_back(r2); seq.push_back(r2); codes[t] = cd[c]; done = true; }
                }
        }
        if (!done) { for (int k = 0; k < 3; k++) { out.push_back(tri[k]); seq.push_back(tri[k]); } codes[t] = 0xC0; }
    }
    // renumber by first appearance in the sequence
    std::map<uint16_t, uint16_t> nid; order.clear();
    std::vector<uint16_t> nseq(seq.size()); std::vector<char> isNew(seq.size(), 0);
    for (size_t i = 0; i < seq.size(); i++) {
        auto it = nid.find(seq[i]);
        if (it == nid.end()) { it = nid.emplace(seq[i], (uint16_t)order.size()).first; order.push_back(seq[i]); isNew[i] = 1; }
        nseq[i] = it->second;
    }
    size_t S = seq.size() + 7;                              // + triangle padding (code 0 = 1 entry)
    size_t bytes1 = (S + 15) / 16 * 2;                      // multiple of 16 bits: the decoder rounds the sequence to 16
    std::vector<uint8_t> bits1(bytes1, 0);
    std::vector<uint16_t> rep;
    for (size_t i = 0; i < nseq.size(); i++) if (!isNew[i]) { bits1[i >> 3] |= (uint8_t)(0x80 >> (i & 7)); rep.push_back(nseq[i]); }
    std::vector<int> sd(rep.size());
    int last[8] = {0}; int mn = 0, mx = 0;
    for (size_t j = 0; j < rep.size(); j++) {
        int k = (int)(j & 7);
        sd[j] = (int)(int16_t)(uint16_t)(rep[j] - last[k]);
        last[k] = rep[j];
        if (j == 0 || sd[j] < mn) mn = sd[j];
        if (j == 0 || sd[j] > mx) mx = sd[j];
    }
    int n = std::max(1, BitLen((uint64_t)(mx - mn)));
    uint16_t base = (uint16_t)(-mn);
    size_t n2 = (nt * 2 + 7) >> 3;
    std::vector<uint8_t> ctrl(n2, 0);
    for (size_t t = 0; t < nt; t++) ctrl[t >> 2] |= (uint8_t)(codes[t] >> (2 * (t & 3)));
    size_t nbBytes = (rep.size() * (size_t)n + 7) / 8;
    std::vector<uint8_t> nbs(nbBytes + 4, 0);
    for (size_t j = 0; j < rep.size(); j++) {
        uint32_t v = (uint32_t)(sd[j] - mn);
        size_t bit = j * (size_t)n;
        for (int b = 0; b < n; b++) if (v & (1u << (n - 1 - b))) nbs[(bit + b) >> 3] |= (uint8_t)(0x80 >> ((bit + b) & 7));
    }
    std::vector<uint8_t> o;
    auto p16 = [&](uint32_t v) { o.push_back((uint8_t)(v >> 8)); o.push_back((uint8_t)v); };
    p16((uint32_t)rep.size()); p16(base); p16((uint32_t)bytes1); o.push_back((uint8_t)n); o.push_back(0);
    o.insert(o.end(), bits1.begin(), bits1.end());
    o.insert(o.end(), ctrl.begin(), ctrl.end());
    o.insert(o.end(), nbs.begin(), nbs.begin() + nbBytes);
    o.resize(Align(o.size() + 4, 16), 0);
    return o;
}

static size_t CellGeoSize(const Gen8Geometry& g, bool hasSkel, const uint8_t binding[4]) { CellMode cm = CellModeOf(g, hasSkel, binding); return 0x30 + 0x90 * std::max<size_t>(1, CellSplit(g, cm.maxV, cm.maxT).size()); }

// Inverse of the reader's UnpackUnitVec24 (see Gen7Reader.cpp): 24-bit unit vector, encoding 9 of the PS3 primary buffer.
static uint32_t PackUnitVec24(float x, float y, float z, bool wPos) {
    float l = std::sqrt(x * x + y * y + z * z); if (!(l > 1e-6f)) { x = 0; y = 0; z = 1; l = 1; }
    float c[3] = { x / l, y / l, z / l };
    int mx = 0; for (int k = 1; k < 3; k++) if (std::fabs(c[k]) > std::fabs(c[mx])) mx = k;
    float a = mx == 0 ? c[1] : c[0], b = mx == 2 ? c[1] : c[2];
    const float R = 0.70710678f;
    auto q = [&](float t) { float u = (std::max(-R, std::min(R, t)) / R + 1.0f) * 0.5f * 1023.0f; return (uint32_t)std::lrintf(u) & 0x3FFu; };
    return (q(a) << 14) | (q(b) << 4) | ((uint32_t)mx << 2) | (wPos ? 2u : 0u) | (c[mx] >= 0 ? 1u : 0u);
}

static bool EmitCellGeometry(Builder& B, int mb, size_t goff, const Gen8Geometry& g, bool hasSkel, const uint8_t binding[4], WriteReport& rep) {
    const CellMode cm = CellModeOf(g, hasSkel, binding);
    std::vector<CellChunk> chunks = CellSplit(g, cm.maxV, cm.maxT);
    if (chunks.empty()) { rep.error = "Geometry without triangles: it cannot be written for PS3."; return false; }
    // PS3 palette (per sub-geometry): two ranges of skeleton matrices [0,nA) and [offB, offB+nB); local index = position in the concatenation
    uint32_t palA = 0, palOffB = 0, palB = 0;
    const int kind = cm.kind;
    auto gidOf = [&](uint8_t local) -> uint32_t { return local < g.boneIds.size() ? g.boneIds[local] : local; };
    // dominant bone of a vertex (kind 2)
    auto domBone = [&](const Gen8Vertex& v) -> uint32_t {
        if (cm.rigidBone >= 0 && !g.hasBlend) return (uint32_t)cm.rigidBone;
        int best = 0, bw = -1; for (int k = 0; k < 4; k++) { int w = (v.weightsRaw >> (8 * k)) & 0xFF; if (w > bw) { bw = w; best = k; } }
        return gidOf((uint8_t)(v.indicesRaw >> (8 * best)));
    };
    auto setPalette = [&](const std::vector<uint32_t>& verts) -> bool {
        std::set<uint32_t> bones;
        for (uint32_t gi : verts) {
            const Gen8Vertex& v = g.vertices[gi];
            if (kind == 1) { for (int k = 0; k < 4; k++) if ((v.weightsRaw >> (8 * k)) & 0xFF) bones.insert(gidOf((uint8_t)(v.indicesRaw >> (8 * k)))); }
            else bones.insert(domBone(v));
        }
        palA = palOffB = palB = 0;
        if (bones.empty()) return true;
        std::vector<uint32_t> U(bones.begin(), bones.end());
        uint32_t mx = U.back(), best = mx + 1, split = 0;
        for (size_t i = 0; i + 1 < U.size(); i++) { uint32_t tot = (U[i] + 1) + (mx - U[i + 1] + 1); if (tot < best) { best = tot; split = (uint32_t)i + 1; } }
        if (split) { palA = U[split - 1] + 1; palOffB = U[split]; palB = mx - U[split] + 1; } else { palA = mx + 1; }
        if (palA + palB > 255 || palA * 48 > 0xFFFF || palB * 48 > 0xFFFF) { rep.error = "PS3: bone palette too large for a sub-geometry."; return false; }
        if (palA + palB > 76) rep.warnings.push_back("PS3: palette of " + std::to_string(palA + palB) + " matrices (the real maximum observed is 76); it may not fit in the SPU.");
        return true;
    };
    auto cellIdx = [&](uint32_t gid) -> uint8_t { return (uint8_t)(gid < palA ? gid : palA + (gid - palOffB)); };
    // secondary buffer (shared per declaration)
    struct Sem { uint8_t off, enc, comps, type, size, unk; };
    std::vector<Sem> sem; size_t sstride = 0;
    auto addS = [&](uint8_t enc, uint8_t comps, uint8_t type, uint8_t size, uint8_t unk) { sem.push_back({(uint8_t)sstride, enc, comps, type, size, unk}); sstride += size; };
    // Skinned meshes: like a_m_m_mexlabor_01.cdd / head_000_u.cdd, the normal (and the tangent) go in the SECOND primary buffer
    // (encoding 9, 3 bytes) and the secondary carries color + spec + UV. Without skin: normal X11Y11Z10 in the secondary (prop_test_bed).
    const bool primN = kind >= 1, veh = kind == 2;
    const bool primT = primN && g.hasTangent;
    if (!primN) addS(6, 1, 2, 4, 2);                         // normal X11Y11Z10
    if (kind == 1 || (kind == 0 && g.hasColour0)) addS(4, 4, 9, 4, 3);   // color (in kind 2 it goes in the 2nd primary buffer)
    if (kind == 1) addS(4, 4, 19, 4, 4);                     // spec (always 0 in the samples)
    if (g.numUV >= 1) { uint8_t nu = (uint8_t)std::min<int>(g.numUV, 2); addS(3, (uint8_t)(2 * nu), 5, (uint8_t)(4 * nu), 8); }   // UV0 (+UV1) half2
    if (kind == 0 && g.hasTangent) addS(1, 4, 3, 8, 0x0E);   // tangent 4 x s16
    int vd = B.New(false, Align(8 + 8 * sem.size(), 16), 16);
    B.U8(vd, 0, (uint8_t)sem.size()); B.U8(vd, 1, (uint8_t)sstride); B.U8(vd, 2, (uint8_t)sem.size());
    for (size_t k = 0; k < sem.size(); k++) {
        size_t o = 8 + k * 8;
        B.U8(vd, o, sem[k].off); B.U8(vd, o + 1, sem[k].enc); B.U8(vd, o + 2, sem[k].comps); B.U8(vd, o + 3, sem[k].type); B.U8(vd, o + 4, sem[k].size); B.U8(vd, o + 5, sem[k].unk);
    }
    const size_t vdSz = Align(8 + 8 * sem.size(), 16);

    static const uint8_t VT_GEOMETRY_CELL[4] = {0x0c, 0xb7, 0x8a, 0x00};
    B.Raw(mb, goff, VT_GEOMETRY_CELL, 4);
    B.U32(mb, goff + 8, 1);
    B.P(mb, goff + 0x0C, mb, goff + 0x30);
    B.U32(mb, goff + 0x1C, 0x7F800001u);
    B.U32(mb, goff + 0x20, (uint32_t)chunks.size());

    for (size_t ci = 0; ci < chunks.size(); ci++) {
        const CellChunk& c = chunks[ci];
        const size_t so = goff + 0x30 + ci * 0x90, nv = c.verts.size();
        // --- indices
        std::vector<uint16_t> order; std::vector<uint8_t> ib = EdgeCompressIndexes(c.idx, order);
        if (order.size() != nv) { rep.error = "EDGE indices: unused vertices in the sub-geometry."; return false; }
        std::vector<uint32_t> vmap(nv); for (size_t k = 0; k < nv; k++) vmap[k] = c.verts[order[k]];
        if (kind >= 1 && !setPalette(c.verts)) return false;
        if (ib.size() > 0xFFFF) { rep.error = "EDGE indices too large for a sub-geometry."; return false; }
        int ibk = B.New(false, ib.size(), 16); B.Raw(ibk, 0, ib.data(), ib.size());
        // --- fixed-point positions
        float mn[3] = {1e30f, 1e30f, 1e30f}, mxv[3] = {-1e30f, -1e30f, -1e30f};
        for (uint32_t gi : vmap) {
            const Gen8Vertex& v = g.vertices[gi]; float p[3] = {v.px, v.py, v.pz};
            for (int k = 0; k < 3; k++) { mn[k] = std::min(mn[k], p[k]); mxv[k] = std::max(mxv[k], p[k]); }
        }
        int mbits = 14; int ibt[3]; int64_t off[3]; size_t sumw = 0;
        for (; mbits >= 0; mbits--) {
            sumw = 0; bool ok = true; double sc = (double)(1ull << mbits);
            for (int k = 0; k < 3; k++) {
                int64_t o = std::llround((double)mn[k] * sc), mxr = std::llround((double)mxv[k] * sc) - o;
                if (o > INT32_MAX || o < INT32_MIN) ok = false;
                off[k] = o; ibt[k] = std::max(1, BitLen((uint64_t)mxr) - mbits); sumw += (size_t)(ibt[k] + mbits);
            }
            if (ok && sumw <= 64) break;
        }
        if (mbits < 0) { rep.error = "Position range too large for PS3 fixed point."; return false; }
        size_t pstride = (sumw + 7) / 8;
        int pdecl = B.New(false, 32, 16);
        B.U8(pdecl, 0, 1); B.U8(pdecl, 1, (uint8_t)pstride); B.U8(pdecl, 2, 2);
        B.U8(pdecl, 8, 0); B.U8(pdecl, 9, 8); B.U8(pdecl, 10, 3); B.U8(pdecl, 11, 1); B.U8(pdecl, 12, (uint8_t)pstride); B.U8(pdecl, 14, 8);
        for (int k = 0; k < 3; k++) { B.U8(pdecl, 16 + k * 2, (uint8_t)ibt[k]); B.U8(pdecl, 17 + k * 2, (uint8_t)mbits); }
        size_t posSz = Align(pstride * nv, 16);
        int pb = B.New(false, posSz, 16);
        int ob = B.New(false, 16, 16);
        for (int k = 0; k < 3; k++) B.U32(ob, k * 4, (uint32_t)(int32_t)off[k]);
        double sc = (double)(1ull << mbits);
        for (size_t v = 0; v < nv; v++) {
            const Gen8Vertex& gv = g.vertices[vmap[v]]; float p[3] = {gv.px, gv.py, gv.pz};
            uint64_t raw = 0; int sh = 64;
            for (int k = 0; k < 3; k++) {
                int w = ibt[k] + mbits; sh -= w;
                int64_t r = std::llround((double)p[k] * sc) - off[k]; if (r < 0) r = 0;
                uint64_t m = (w >= 64) ? ~0ull : ((1ull << w) - 1); if ((uint64_t)r > m) r = (int64_t)m;
                raw |= ((uint64_t)r & m) << sh;
            }
            for (size_t q = 0; q < pstride; q++) B.U8(pb, v * pstride + q, (uint8_t)(raw >> (56 - 8 * q)));
        }
        // --- secondary (graphics)
        int sb = B.New(true, std::max<size_t>(sstride * nv, 16), 128);
        for (size_t v = 0; v < nv; v++) {
            const Gen8Vertex& gv = g.vertices[vmap[v]]; size_t base = v * sstride;
            for (auto& e : sem) {
                size_t o = base + e.off;
                switch (e.type) {
                case 2: {
                    auto q = [](float f, int bits) { float s = (float)((1 << (bits - 1)) - 1); f = std::max(-1.0f, std::min(1.0f, f)); return (uint32_t)(int32_t)std::lrintf(f * s) & ((1u << bits) - 1); };
                    B.U32(sb, o, q(gv.nx, 11) | (q(gv.ny, 11) << 11) | (q(gv.nz, 10) << 22)); break; }
                case 19: break;                                    // spec: 0
                case 9: { uint32_t cr = g.hasColour0 ? gv.colour0Raw : 0xFFFFFFFFu; B.U8(sb, o, (uint8_t)(cr >> 16)); B.U8(sb, o + 1, (uint8_t)(cr >> 8)); B.U8(sb, o + 2, (uint8_t)cr); B.U8(sb, o + 3, (uint8_t)(cr >> 24)); break; }
                case 5: B.U16(sb, o, FloatToHalf(gv.uv[0][0])); B.U16(sb, o + 2, FloatToHalf(gv.uv[0][1]));
                    if (e.comps == 4) { B.U16(sb, o + 4, FloatToHalf(gv.uv[1][0])); B.U16(sb, o + 6, FloatToHalf(gv.uv[1][1])); }
                    break;
                case 6: B.U16(sb, o, FloatToHalf(gv.uv[1][0])); B.U16(sb, o + 2, FloatToHalf(gv.uv[1][1])); break;
                case 3: {
                    auto s16 = [](float t) { float x = (std::max(-1.0f, std::min(1.0f, t)) - 1.0f / 65535.0f) * 65535.0f / 2.0f; return (uint16_t)(int16_t)std::lrintf(x); };
                    B.U16(sb, o, s16(gv.tx)); B.U16(sb, o + 2, s16(gv.ty)); B.U16(sb, o + 4, s16(gv.tz));
                    B.U16(sb, o + 6, gv.tw < 0 ? (uint16_t)0x8000 : (uint16_t)0x7FFF); break; }
                }
            }
        }
        int skb = -1; size_t skbBytes = 0;
        if (kind == 1) {
            skbBytes = nv * 8; skb = B.New(false, Align(skbBytes, 16), 16);
            for (size_t v = 0; v < nv; v++) {
                const Gen8Vertex& gv = g.vertices[vmap[v]];
                int w[4], ix[4], sum = 0, big = 0;
                for (int k = 0; k < 4; k++) { w[k] = (gv.weightsRaw >> (8 * k)) & 0xFF; ix[k] = (int)(uint8_t)(gv.indicesRaw >> (8 * k)); sum += w[k]; if (w[k] > w[big]) big = k; }
                if (sum != 255 && sum > 0) w[big] += 255 - sum;
                for (int k = 0; k < 4; k++) { B.U8(skb, v * 8 + k * 2, (uint8_t)std::max(0, w[k])); B.U8(skb, v * 8 + k * 2 + 1, w[k] > 0 ? cellIdx(gidOf((uint8_t)ix[k])) : (uint8_t)0); }
            }
        } else if (kind == 2) {
            skbBytes = Align(nv, 16); skb = B.New(false, skbBytes, 16);          // 1 byte per vertex = palette index (pbus.cft / rifle / mexf.cft)
            for (size_t v = 0; v < nv; v++) B.U8(skb, v, cellIdx(domBone(g.vertices[vmap[v]])));
        }
        // --- second primary buffer: normal (+ tangent) in encoding 9 (3 bytes each)
        int p1d = -1, p1b = -1; size_t p1st = 0, p1sz = 0, p1dSz = 0;
        if (primN) {
            const size_t nsem = veh ? (primT ? 3 : 2) : (primT ? 2 : 1);
            p1st = veh ? (primT ? 10 : 7) : (primT ? 6 : 3); p1sz = Align(p1st * nv, 16); p1dSz = Align(8 + 8 * nsem, 16);
            p1d = B.New(false, p1dSz, 16);
            B.U8(p1d, 0, (uint8_t)nsem); B.U8(p1d, 1, (uint8_t)p1st); B.U8(p1d, 2, (uint8_t)nsem);
            size_t eo = 8;
            B.U8(p1d, eo, 0); B.U8(p1d, eo + 1, 9); B.U8(p1d, eo + 2, 3); B.U8(p1d, eo + 3, 2); B.U8(p1d, eo + 4, 3); B.U8(p1d, eo + 5, 2); eo += 8;                  // NORMAL enc9, 3 bytes
            if (veh) { B.U8(p1d, eo, 3); B.U8(p1d, eo + 1, 4); B.U8(p1d, eo + 2, 4); B.U8(p1d, eo + 3, 9); B.U8(p1d, eo + 4, 4); B.U8(p1d, eo + 5, 3); eo += 8; }   // COLOR enc4, 4 bytes
            if (primT) { B.U8(p1d, eo, veh ? 7 : 3); B.U8(p1d, eo + 1, 9); B.U8(p1d, eo + 2, 4); B.U8(p1d, eo + 3, 3); B.U8(p1d, eo + 4, 3); B.U8(p1d, eo + 5, 0x0E); }   // TAN enc9, 4 comps
            p1b = B.New(false, p1sz, 16);
            for (size_t v = 0; v < nv; v++) {
                const Gen8Vertex& gv = g.vertices[vmap[v]];
                uint32_t n24 = PackUnitVec24(gv.nx, gv.ny, gv.nz, true);
                B.U8(p1b, v * p1st, (uint8_t)(n24 >> 16)); B.U8(p1b, v * p1st + 1, (uint8_t)(n24 >> 8)); B.U8(p1b, v * p1st + 2, (uint8_t)n24);
                size_t to = 3;
                if (veh) {
                    uint32_t cr = g.hasColour0 ? gv.colour0Raw : 0xFFFFFFFFu;
                    B.U8(p1b, v * p1st + 3, (uint8_t)(cr >> 16)); B.U8(p1b, v * p1st + 4, (uint8_t)(cr >> 8)); B.U8(p1b, v * p1st + 5, (uint8_t)cr); B.U8(p1b, v * p1st + 6, (uint8_t)(cr >> 24)); to = 7;
                }
                if (primT) {
                    uint32_t t24 = PackUnitVec24(gv.tx, gv.ty, gv.tz, gv.tw >= 0);
                    B.U8(p1b, v * p1st + to, (uint8_t)(t24 >> 16)); B.U8(p1b, v * p1st + to + 1, (uint8_t)(t24 >> 8)); B.U8(p1b, v * p1st + to + 2, (uint8_t)t24);
                }
            }
        }
        // --- grmSpuGeometry
        const uint32_t nvA8 = (uint32_t)Align(nv, 8);
        uint32_t p44, p48, flags0;
        if (veh) {
            // one bone per vertex (pbus.cft, 40 sub-geometries): K = 4 (normal+color) or 5 (+tangent); +0x48 = K*Align8(v) exact;
            // +0x44 = upper bound adjusted by LP (no sample below it) and limited to 32256 (real maximum)
            const uint32_t K = primT ? 5 : 4;
            p48 = K * nvA8;
            double e = primT ? 28.951 * nv + 2.032 * c.idx.size() + 3369.3 : 23.023 * nv + 2.144 * c.idx.size() + 1454.1;
            p44 = (uint32_t)std::min<size_t>(Align((size_t)(e + 0.999), 128), 32256);
            uint32_t b1 = 0x19 + (primT ? ((p44 >= 17000) + (p44 >= 32000)) : ((p44 >= 13000) + (p44 >= 30000) + (p44 >= 32256)));
            flags0 = ((0x7Fu + K) << 24) | (b1 << 16) | 0xFFFFu;
            B.U8(mb, so + 4, 0xFF); B.U8(mb, so + 6, 0x34);
        } else if (primN) {
            // Adjusted to 37 real skinned sub-geometries (mexlabor / head_000_u): K = bytes per output vertex = 3 (normal) or 4 (normal+tangent);
            // +0x48 = K*Align8(v) exact; +0x44 is an upper bound (LP over the samples, none below it) rounded to 128.
            const uint32_t K = primT ? 4 : 3;
            p48 = K * nvA8;
            p44 = (uint32_t)Align((size_t)(12.067 * nv + 5.098 * c.idx.size() + 4899.9 + 0.999), 128);
            uint32_t b1 = 0x17 + (p44 > 5500) + (p44 > 20000) + (p44 > 27000) + (p44 > 29000) + (p44 > 37000) + (p44 > 38200);   // approximation: grows with p44
            flags0 = ((0x7Fu + K) << 24) | (b1 << 16) | 0xFFFFu;
            B.U8(mb, so + 4, primT ? 0x02 : 0xFF); B.U8(mb, so + 6, 0x31);
        } else {
            p48 = 2 * nvA8;                                                // prop_test_bed: K = 2 (normal in the secondary)
            p44 = (uint32_t)Align((size_t)(30.0 * nv + 1.75 * c.idx.size() + 0.999), 128);
            flags0 = 0x8119FF06u; B.U8(mb, so + 6, 0x30);
        }
        B.U32(mb, so + 0x00, flags0);
        B.U8(mb, so + 5, 0xFF);
        B.U16(mb, so + 8, (uint16_t)nv); B.U16(mb, so + 0xA, (uint16_t)c.idx.size());
        B.U32(mb, so + 0xC, 0xFFFFFFFFu);
        B.P(mb, so + 0x10, ibk); B.U16(mb, so + 0x14, (uint16_t)ib.size());
        B.P(mb, so + 0x18, pb);  B.U16(mb, so + 0x20, (uint16_t)posSz);
        B.P(mb, so + 0x2C, sb);  B.U32(mb, so + 0x30, (uint32_t)(sstride * nv));
        if (skb >= 0) {
            B.U32(mb, so + 0x34, palOffB * 48); B.U16(mb, so + 0x38, (uint16_t)(palA * 48)); B.U16(mb, so + 0x3A, (uint16_t)(palB * 48));
            B.U16(mb, so + 0x3C, (uint16_t)skbBytes); B.P(mb, so + 0x40, skb);
        }
        B.U32(mb, so + 0x44, p44); B.U32(mb, so + 0x48, p48);
        if (primN) { B.P(mb, so + 0x1C, p1b); B.U16(mb, so + 0x26, (uint16_t)p1sz); B.P(mb, so + 0x6C, p1d); B.U16(mb, so + 0x7A, (uint16_t)p1dSz); }
        B.U32(mb, so + 0x58, 16);
        B.P(mb, so + 0x60, ob); B.P(mb, so + 0x68, pdecl);
        B.P(mb, so + 0x74, vd);
        B.U16(mb, so + 0x78, 32); B.U16(mb, so + 0x7E, (uint16_t)vdSz);
        B.U32(mb, so + 0x80, 0x00111000u);
        B.P(mb, so + 0x84, ibk);
    }
    if (kind == 1) { const char* m = "PS3: bone weights written (4 weight/index pairs per vertex, 2-range palette per sub-geometry, normal/tangent in the 2nd primary buffer); SPU flags and sizes +0x44/+0x48 adjusted to real samples (the middle byte of the flag is approximate)."; if (std::find(rep.warnings.begin(), rep.warnings.end(), std::string(m)) == rep.warnings.end()) rep.warnings.push_back(m); }
    if (kind == 2) { const char* m = "PS3: one-bone-per-vertex geometry (idxType 0x34 like pbus.cft / rifle): 1 palette byte per vertex, normal+color(+tangent) in the 2nd primary buffer."; if (std::find(rep.warnings.begin(), rep.warnings.end(), std::string(m)) == rep.warnings.end()) rep.warnings.push_back(m); }
    return true;
}

// Builds the blocks of ONE drawable in `B` and returns the root block in
// `rootOut`. `top`: root drawable of the file (carries pagesInfo); inside a
// dictionary it does not (same as the real .xdd: +0x04 = 0).
static bool gResolveActive = false;
static std::string gResolveBlob;
void SetTextureResolver(bool active, const std::string& lowerBlob) { gResolveActive = active; gResolveBlob = lowerBlob; }
static bool TextureResolvable(const std::string& name) {
    if (!gResolveActive) return true;
    std::string n = LowerName(name);
    if (n.rfind("vehicle_", 0) == 0 || n.rfind("plate01", 0) == 0) return true;      // vehshare.xtd (shared vehicle texture)
    for (int v = 0; v < 2; v++) {
        std::string q = v ? n + ".dds" : n;
        size_t pos = 0;
        while ((pos = gResolveBlob.find(q, pos)) != std::string::npos) {
            auto edge = [](unsigned char c) { return c < 0x20 || c >= 0x80; };   // \0 or 0xCD padding around the string
            bool l = pos == 0 || edge((unsigned char)gResolveBlob[pos - 1]), r = pos + q.size() >= gResolveBlob.size() || edge((unsigned char)gResolveBlob[pos + q.size()]);
            if (l && r) return true;
            pos += 1;
        }
    }
    return false;
}

static bool BuildDrawableBlocks(Builder& B, const Gen8Drawable& dIn, bool top, WriteReport& rep, int& rootOut, bool frag = false, int* skelOut = nullptr) {
    Gen8Drawable d = dIn;
    CompactBonePalettes(d, rep);
    AdaptVertexLayouts(d, rep);
    ReduceDrawableForConsole(d, rep.warnings);
    if (d.modelsHigh.empty()) { rep.error = "The drawable has no HIGH LOD."; return false; }

    // ---- root of the Drawable (0x88) at offset 0 of physical ----
    int root = B.New(false, frag ? 0xF0 : 0x90, 16);
    int pages = top ? B.New(false, 0x10, 16) : -1;
    if (top) B.pageInfoBlk = pages;
    rootOut = root;

    // ---- strings (texture names, bones, drawable) in a single block ----
    std::vector<std::string> strings;
    auto strIdx = [&](const std::string& s) { strings.push_back(s); return strings.size() - 1; };
    std::vector<size_t> strOff;
    int strBlk = -1;
    struct StrRef { int blk; size_t off; size_t idx; };
    std::vector<StrRef> strRefs;
    auto refStr = [&](int blk, size_t off, const std::string& s) { strRefs.push_back({blk, off, strIdx(s)}); };

    // Embedded textures first: the shader parameters point DIRECTLY to the
    // embedded texture (as in the real rifle), not to a name-only marker.
    std::map<std::string, int> embTex;
    int embDict = d.textures.empty() ? -1 : WriteGen7TexDict(B, d.textures, true, -1, -1, &embTex, gCellTarget);

    // ---- ShaderGroup / Shaders ----
    int sg = B.New(false, 0x20, 16);
    size_t sgUnits = 3;   // +0x18 (u16) = 3 + suma((SizeFull + 0x20) / 16), verified in coyote (57) and head_000_u (24)
    B.Raw(sg, 0, VT_SHADERGROUP, 4);
    size_t shN = d.shaders.size();
    int shArr = shN ? B.New(false, Align(shN * 4, 16), 16) : -1;
    std::vector<std::string> estimatedShaders;
    for (size_t i = 0; i < shN; i++) {
        Gen8Shader sSub = d.shaders[i];
        // Vehicle shaders without any real Xbox 360 sample (GPU parameters/registers only estimated): a wrong register or
        // parameter size can hang the console on load. They are replaced by a VERIFIED equivalent shader.
        if (sSub.nameHash == 0x0f8bd089u) {   // vehicle_dash_emissive -> vehicle_mesh (diffuse/bump/spec, as in the real emperor)
            sSub.nameHash = 0xd963b58bu; sSub.fileHash = 0x24d1c05cu;
            const char* m = "Shader vehicle_dash_emissive (no real Xbox 360 sample) replaced by vehicle_mesh (verified) to avoid the game crashing.";
            if (std::find(rep.warnings.begin(), rep.warnings.end(), std::string(m)) == rep.warnings.end()) rep.warnings.push_back(m);
        }
        const Gen8Shader& s = sSub;
        // Parameters + the 3 globals that all real 2013 shaders have.
        std::vector<Gen8ShaderParam> params = s.params;
        auto hashOf = [](const Gen8ShaderParam& p) { return p.hasHash ? p.hash : JenkinsHash(p.name); };
        // Adjustment to the REAL 2013 shader: without parameters that shader does not have (an extra Gen8 sampler collided with the
        // register of another one and left the model BLACK) and with the ones it lacks (empty sampler / zeroed vec4).
        {
            auto known = ShaderKnownParams(s.nameHash);
            if (known.size() >= 4 && !params.empty()) {
                auto isGlobal = [&](uint32_t h) { for (int gi = 0; gi < 3; gi++) if (kGlobalParamHash[gi] == h) return true; return false; };
                auto inKnown = [&](uint32_t h) { for (auto& k : known) if (k.first == h) return true; return false; };
                std::vector<Gen8ShaderParam> kept; int dropped = 0;
                for (auto& p : params) { uint32_t h = hashOf(p); if (isGlobal(h) || inKnown(h)) kept.push_back(p); else dropped++; }
                size_t lastTex = 0; bool anyTex = false; for (size_t k = 0; k < kept.size(); k++) if (kept[k].isTexture) { lastTex = k; anyTex = true; }
                int added = 0;
                for (auto& k : known) {
                    if (isGlobal(k.first)) continue;
                    bool have = false; for (auto& p : kept) if (hashOf(p) == k.first) have = true;
                    if (have) continue;
                    Gen8ShaderParam g; g.hasHash = true; g.hash = k.first; added++;
                    if (k.second < 16) { g.isTexture = true; kept.insert(kept.begin() + (anyTex ? lastTex + 1 : 0), g); if (anyTex) lastTex++; anyTex = true; }
                    else kept.push_back(g);
                }
                if (dropped || added) { char b[200]; snprintf(b, sizeof b, "Shader 0x%08x: %d Gen8 parameter(s) absent from the real shader removed, %d from the real shader added by default.", s.nameHash, dropped, added); if (std::find(rep.warnings.begin(), rep.warnings.end(), std::string(b)) == rep.warnings.end()) rep.warnings.push_back(b); }
                params.swap(kept);
            }
        }
        for (int gi = 0; gi < 3 && !params.empty() && ShaderHasGlobalParams(s.nameHash); gi++) {
            bool have = false;
            for (auto& p : params) if (hashOf(p) == kGlobalParamHash[gi]) have = true;
            if (!have) { Gen8ShaderParam g; g.hasHash = true; g.hash = kGlobalParamHash[gi]; params.push_back(g); }
        }
        size_t n = params.size();
        if (n > 255) { rep.error = "Shader with too many parameters."; return false; }
        std::vector<ShaderRegQuery> q;
        for (auto& p : params) q.push_back({ hashOf(p), p.isTexture, p.isTexture ? 0 : (int)(1 + p.extraVec4.size() / 4) });
        std::vector<ShaderRegResult> regs = AssignShaderRegs(s.nameHash, q);
        bool allExact = true;
        for (size_t k = 0; k < n; k++) {
            for (int gi = 0; gi < 3; gi++) if (hashOf(params[k]) == kGlobalParamHash[gi]) regs[k] = { kGlobalParamReg[gi], true };
            allExact = allExact && regs[k].exact;
        }
        bool lowRegVec = false; for (size_t k = 0; k < n; k++) if (!params[k].isTexture && regs[k].reg < 160) lowRegVec = true;   // shaders with vectors in low regs (e.g. 1d5f09ce) have their own order: they are not touched
        if (!lowRegVec) {   // REAL order of the 2013 shaders: samplers by ascending register, then vectors by DESCENDING register and finally the
            // 3 globals (regs 255,254,253). The parameters added by default/reordered broke that order.
            std::vector<size_t> ord(n);
            for (size_t k = 0; k < n; k++) ord[k] = k;
            auto grp = [&](size_t k) { return params[k].isTexture ? 0 : (regs[k].reg >= 250 ? 2 : 1); };
            std::stable_sort(ord.begin(), ord.end(), [&](size_t a, size_t b) {
                int ga = grp(a), gb = grp(b); if (ga != gb) return ga < gb;
                return ga == 0 ? regs[a].reg < regs[b].reg : regs[a].reg > regs[b].reg; });
            std::vector<Gen8ShaderParam> np; std::vector<ShaderRegResult> nr;
            for (size_t k : ord) { np.push_back(params[k]); nr.push_back(regs[k]); }
            params = np; regs = nr;
        }
        if (!allExact) { char b[16]; snprintf(b, sizeof b, "0x%08x", s.nameHash); if (std::find(estimatedShaders.begin(), estimatedShaders.end(), std::string(b)) == estimatedShaders.end()) estimatedShaders.push_back(b); }
        size_t vecCount = 0, texCount = 0;
        for (auto& p : params) { if (p.isTexture) texCount++; else vecCount += 1 + p.extraVec4.size() / 4; }
        size_t sizeBlock = Align(8 * n + 16 * vecCount, 16);
        size_t sizeFull = sizeBlock + Align(4 * n, 16) + 32;
        if (sizeFull > 0xFFFF) { rep.error = "Parameter block too large."; return false; }
        sgUnits += (sizeFull + 0x20) / 16;
        int sh = B.New(false, 0x20, 16);
        int pb = n ? B.New(false, sizeFull, 16) : -1;
        B.P(shArr, i * 4, sh);
        if (n) B.P(sh, 0, pb);
        B.U32(sh, 4, s.nameHash);
        B.U8(sh, 8, (uint8_t)n);
        B.U16(sh, 0x0C, (uint16_t)(n ? sizeBlock : 0));
        B.U16(sh, 0x0E, (uint16_t)(n ? sizeFull : 0));
        B.U32(sh, 0x10, s.fileHash);
        B.U16(sh, 0x16, (uint16_t)(0xFF00u | (1u << (s.renderBucket & 7))));
        B.U32(sh, 0x18, (uint32_t)texCount);
        size_t dataCur = 8 * n;
        for (size_t k = 0; k < n; k++) {
            const Gen8ShaderParam& p = params[k];
            size_t eo = k * 8;
            if (p.isTexture && !p.textureName.empty()) {
                // real hashes of the Gen8 files (DiffuseSampler / BumpSampler / SpecSampler), seen in PC ydr/yft
                uint32_t ph = hashOf(p), role = (ph == 0xf1fe2b71u) ? 20u : (ph == 0x46b7c64fu) ? 22u : (ph == 0x608799c6u) ? 23u : 0u;
                if (role) { uint32_t& cur = g_texUsageHint[LowerName(p.textureName)]; if (cur < 22 || role >= 22) cur = role; }   // normal/spec win over diffuse if it is reused
            }
            if (p.isTexture && p.textureName.empty()) {
                // unlinked texture: in the real files the pointer is NULL
                B.U8(pb, eo, 0); B.U8(pb, eo + 1, regs[k].reg);
            } else if (p.isTexture && embTex.count(LowerName(p.textureName))) {
                B.U8(pb, eo, 0); B.U8(pb, eo + 1, regs[k].reg);
                B.P(pb, eo + 4, embTex[LowerName(p.textureName)]);
            } else if (p.isTexture && !TextureResolvable(p.textureName)) {
                // texture that no xtd (nor vehshare) provides: NULL pointer instead of a reference the console cannot resolve
                B.U8(pb, eo, 0); B.U8(pb, eo + 1, regs[k].reg);
                std::string m = "Texture '" + p.textureName + "' is not in the sibling .ytd nor is it shared (vehicle_*): it is left unlinked (NULL) to avoid the game crashing.";
                if (std::find(rep.warnings.begin(), rep.warnings.end(), m) == rep.warnings.end()) rep.warnings.push_back(m);
            } else if (p.isTexture) {
                int tex = B.New(false, 0x40, 16);
                B.Raw(tex, 0, VT_TEXREF, 4);
                refStr(tex, 0x20, p.textureName);
                B.U8(tex, 0x24, 0); B.U8(tex, 0x25, 1); B.U8(tex, 0x26, 2); B.U8(tex, 0x27, 0);
                B.U8(pb, eo, 0); B.U8(pb, eo + 1, regs[k].reg);
                B.P(pb, eo + 4, tex);
            } else {
                size_t nv = 1 + p.extraVec4.size() / 4;
                B.U8(pb, eo, (uint8_t)nv); B.U8(pb, eo + 1, regs[k].reg);
                B.P(pb, eo + 4, pb, dataCur);
                for (int c = 0; c < 4; c++) B.F32(pb, dataCur + c * 4, p.vec4[c]);
                for (size_t x = 0; x < p.extraVec4.size(); x++) B.F32(pb, dataCur + 16 + x * 4, p.extraVec4[x]);
                dataCur += nv * 16;
            }
            B.U32(pb, sizeBlock + k * 4, hashOf(p));
        }
    }
    if (!estimatedShaders.empty()) {
        std::string m = "GPU registers: exact table not available for these shaders, the rule derived from ShaderManager.xml was used (estimate): ";
        for (size_t i = 0; i < estimatedShaders.size(); i++) m += (i ? ", " : "") + estimatedShaders[i];
        rep.warnings.push_back(m);
    }
    if (shN) B.U16(sg, 0x18, (uint16_t)std::min<size_t>(0xFFFF, sgUnits));
    if (shN) { B.P(sg, 8, shArr); B.U16(sg, 0x0C, (uint16_t)shN); B.U16(sg, 0x0E, (uint16_t)shN); }

    // ---- Skeleton ----
    int skBlk = -1;
    gCellHasSkel = d.hadSkeleton && !d.skeleton.bones.empty();
    if (d.hadSkeleton && !d.skeleton.bones.empty()) {
        const Gen8Skeleton& sk = d.skeleton;
        size_t n = sk.bones.size();
        if (n > 1024) { rep.error = "Skeleton with too many bones."; return false; }
        skBlk = B.New(false, 0x40, 16);
        int bones = B.New(false, 16 + n * 0x40, 16);
        B.U32(bones, 0, (uint32_t)n);
        int inv = B.New(false, n * 64, 16), tr = B.New(false, n * 64, 16);
        for (size_t i = 0; i < n * 16; i++) {
            float vi = sk.transformationsInv.size() == n * 16 ? sk.transformationsInv[i] : ((i % 5 == 0) ? 1.0f : 0.0f);
            float vt = sk.transformations.size() == n * 16 ? sk.transformations[i] : ((i % 5 == 0) ? 1.0f : 0.0f);
            // The Gen8 ydr/ydd carry w=0 in the extra column of the
            // transformation matrices; in the real 2013 skeletons (head_000_u.cdd, a_c_coyote)
            // element 11 is 1-element7 (neutral weight 1.0 when there is no data).
            if (i % 16 == 11 && vt == 0.0f && !(sk.transformations.size() == n * 16 && sk.transformations[i - 4] != 0.0f)) vt = 1.0f;
            B.F32(inv, i * 4, vi); B.F32(tr, i * 4, vt);
        }
        int par = B.New(false, Align(n * 2, 16), 16);
        for (size_t i = 0; i < n; i++)
            { int pv = sk.parentIndices.size() == n ? sk.parentIndices[i] : sk.bones[i].parent; B.U16(par, i * 2, (pv >= 0 && (size_t)pv < n) ? (uint16_t)pv : (uint16_t)0xFFFF); }
        int chi = sk.childIndices.empty() ? -1 : B.New(false, Align(sk.childIndices.size() * 2, 16), 16);
        for (size_t i = 0; i < sk.childIndices.size(); i++) B.U16(chi, i * 2, (uint16_t)sk.childIndices[i]);
        for (size_t i = 0; i < n; i++) {
            const Gen8Bone& b = sk.bones[i];
            size_t o = 16 + i * 0x40;
            for (int c = 0; c < 4; c++) B.F32(bones, o + c * 4, b.rotation[c]);
            for (int c = 0; c < 3; c++) B.F32(bones, o + 0x10 + c * 4, b.translation[c]);
            B.U32(bones, o + 0x1C, b.unknown1C);
            for (int c = 0; c < 3; c++) B.F32(bones, o + 0x20 + c * 4, b.scale[c]);
            B.F32(bones, o + 0x2C, b.unknown2C == 0.0f ? 1.0f : b.unknown2C); // w of the scale = 1.0 in the real ones
            auto okIdx = [&](int v) { return (v >= 0 && (size_t)v < n) ? (uint16_t)v : (uint16_t)0xFFFF; };
            B.U16(bones, o + 0x30, okIdx(b.nextSibling));
            B.U16(bones, o + 0x32, okIdx(b.parent));
            refStr(bones, o + 0x34, b.name.empty() ? "bone_" + std::to_string(i) : b.name);
            B.U16(bones, o + 0x38, b.flags);
            B.U16(bones, o + 0x3A, (uint16_t)b.index);
            B.U16(bones, o + 0x3C, b.tag);
            B.U16(bones, o + 0x3E, (uint16_t)b.index);
        }
        // Bone-tags table (atHashMap tag -> index). If the source does not carry it or
        // it is incoherent it is rebuilt from the bones: without it the viewer/game
        // dereferences a null pointer when looking up bones by tag.
        std::vector<int32_t> heads = sk.tagHeads;
        std::vector<Gen8BoneTag> ents = sk.tagEntries;
        uint16_t tagCap = sk.tagCapacity, tagCnt = sk.tagCount;
        bool tableOk = tagCap && heads.size() == tagCap && !ents.empty();
        if (tableOk) for (int32_t h : heads) if (h >= (int32_t)ents.size()) tableOk = false;
        if (!tableOk) {
            static const uint32_t caps[] = { 11, 29, 59, 107, 191, 331, 563, 953, 1609, 2729, 4621, 7841, 13297, 22571, 38351, 65167 };
            uint32_t cap = 65521;
            for (uint32_t c : caps) if (c > n) { cap = c; break; }
            tagCap = (uint16_t)cap; tagCnt = (uint16_t)n;
            heads.assign(cap, -1); ents.clear();
            for (size_t i = 0; i < n; i++) {
                Gen8BoneTag t; t.tag = sk.bones[i].tag; t.index = (uint32_t)i;
                size_t bucket = t.tag % cap;
                t.next = heads[bucket];
                heads[bucket] = (int32_t)ents.size();
                ents.push_back(t);
            }
            rep.warnings.push_back("Skeleton without valid bone-tags table: rebuilt from the bones.");
        }
        int tags = -1;
        {
            std::vector<int> entry(ents.size());
            for (size_t i = 0; i < entry.size(); i++) entry[i] = B.New(false, 16, 16);
            for (size_t i = 0; i < entry.size(); i++) {
                B.U32(entry[i], 0, ents[i].tag);
                B.U32(entry[i], 4, ents[i].index);
                int32_t nx = ents[i].next;
                if (nx >= 0 && (size_t)nx < entry.size()) B.P(entry[i], 8, entry[nx]);
            }
            tags = B.New(false, Align((size_t)tagCap * 4, 16), 16);
            for (size_t i = 0; i < tagCap; i++) {
                int32_t h = heads[i];
                if (h >= 0 && (size_t)h < entry.size()) B.P(tags, i * 4, entry[h]);
            }
        }
        B.Raw(skBlk, 0, VT_SKELETON, 4);
        // +4 = 0 in the real files (verified with a_c_coyote.xdd)
        if (tags >= 0) { B.P(skBlk, 8, tags); B.U16(skBlk, 0x0C, tagCap); B.U16(skBlk, 0x0E, tagCnt); }
        B.Raw(skBlk, 0x10, (const uint8_t*)&sk.flags1C, 4); // 4 raw bytes (see Gen7Reader)
        B.P(skBlk, 0x14, bones, 16);
        B.P(skBlk, 0x18, inv); B.P(skBlk, 0x1C, tr); B.P(skBlk, 0x20, par);
        if (chi >= 0) B.P(skBlk, 0x24, chi);
        B.U32(skBlk, 0x2C, sk.hash50); B.U32(skBlk, 0x30, sk.hash54); B.U32(skBlk, 0x34, sk.hash58);
        B.U16(skBlk, 0x38, sk.unknown5C);
        B.U16(skBlk, 0x3A, (uint16_t)n);
        B.U16(skBlk, 0x3C, (uint16_t)sk.childIndices.size());
        B.U16(skBlk, 0x3E, sk.unknown62);
    }

    // ---- Models: a single contiguous block (LOD headers + models + geometries) ----
    const std::vector<Gen8Model>* lods[4] = { &d.modelsHigh, &d.modelsMed, &d.modelsLow, &d.modelsVLow };
    struct GeoPlan { size_t off, size, boneTail; };
    struct ModelPlan { size_t off, geoArr, aabb; std::vector<GeoPlan> geos; };
    struct LodPlan { size_t hdr, ptrArr; std::vector<ModelPlan> models; };
    LodPlan plans[4];
    size_t cursor = 0;
    for (int l = 0; l < 4; l++) {
        if (lods[l]->empty()) continue;
        LodPlan& lp = plans[l];
        cursor = Align(cursor, 16);
        lp.hdr = cursor; cursor += 8;
        lp.ptrArr = cursor; cursor += lods[l]->size() * 4;
        for (auto& m : *lods[l]) {
            ModelPlan mp;
            cursor = Align(cursor, 16);
            mp.off = cursor; cursor += 0x20;
            mp.geoArr = cursor; cursor += m.geometries.size() * 4;
            cursor = Align(cursor, 16);
            mp.aabb = cursor; cursor += (m.geometries.size() <= 1 ? m.geometries.size() : m.geometries.size() + 1) * 32;
            for (auto& g : m.geometries) {
                if (g.vertices.size() > 65535) { rep.error = "Geometry with more than 65535 vertices."; return false; }
                cursor = Align(cursor, 16);
                GeoPlan gp; gp.off = cursor; gp.boneTail = 0x50;
                gp.size = gCellTarget ? CellGeoSize(g, gCellHasSkel, m.skeletonBinding) : 0x50 + g.boneIds.size() * 2;
                cursor += gp.size;
                mp.geos.push_back(gp);
            }
            lp.models.push_back(std::move(mp));
        }
    }
    size_t modelsSize = cursor;
    int mb = B.New(false, modelsSize, 16);

    // ---- write models / geometries ----
    Vec3 allMin{1e30f, 1e30f, 1e30f}, allMax{-1e30f, -1e30f, -1e30f};
    for (int l = 0; l < 4; l++) {
        if (lods[l]->empty()) continue;
        LodPlan& lp = plans[l];
        B.P(mb, lp.hdr, mb, lp.ptrArr);
        B.U16(mb, lp.hdr + 4, (uint16_t)lods[l]->size());
        B.U16(mb, lp.hdr + 6, (uint16_t)lods[l]->size());
        for (size_t mi = 0; mi < lods[l]->size(); mi++) {
            const Gen8Model& m = (*lods[l])[mi];
            ModelPlan& mp = lp.models[mi];
            B.P(mb, lp.ptrArr + mi * 4, mb, mp.off);
            size_t ng = m.geometries.size();
            B.Raw(mb, mp.off, VT_MODEL, 4);
            B.P(mb, mp.off + 4, mb, mp.geoArr);
            B.U16(mb, mp.off + 8, (uint16_t)ng); B.U16(mb, mp.off + 10, (uint16_t)ng);
            B.P(mb, mp.off + 12, mb, mp.aabb);
            B.P(mb, mp.off + 0x10, mb, mp.off + 0x1C);        // inline shader map
            B.Raw(mb, mp.off + 0x14, m.skeletonBinding, 4);
            { uint8_t rm[2] = { (uint8_t)(m.renderMaskFlags & 0xFF), (uint8_t)(m.renderMaskFlags >> 8) }; B.Raw(mb, mp.off + 0x18, rm, 2); }
            B.U16(mb, mp.off + 0x1A, (uint16_t)ng);
            // Shader map: inline if 2 u16 fit; otherwise, its own array.
            if (ng <= 2) {
                for (size_t gi = 0; gi < ng; gi++) B.U16(mb, mp.off + 0x1C + gi * 2, (uint16_t)m.geometries[gi].shaderIndex);
            } else {
                int smap = B.New(false, Align(ng * 2, 16), 16);
                for (size_t gi = 0; gi < ng; gi++) B.U16(smap, gi * 2, (uint16_t)m.geometries[gi].shaderIndex);
                B.P(mb, mp.off + 0x10, smap);
            }
            Vec3 mmin{1e30f, 1e30f, 1e30f}, mmax{-1e30f, -1e30f, -1e30f};
            std::vector<std::pair<Vec3, Vec3>> gb(ng);
            for (size_t gi = 0; gi < ng; gi++) {
                const Gen8Geometry& g = m.geometries[gi];
                Vec3 gmin{1e30f, 1e30f, 1e30f}, gmax{-1e30f, -1e30f, -1e30f};
                for (auto& v : g.vertices) {
                    gmin.x = std::min(gmin.x, v.px); gmin.y = std::min(gmin.y, v.py); gmin.z = std::min(gmin.z, v.pz);
                    gmax.x = std::max(gmax.x, v.px); gmax.y = std::max(gmax.y, v.py); gmax.z = std::max(gmax.z, v.pz);
                }
                if (g.vertices.empty()) { gmin = {0, 0, 0}; gmax = {0, 0, 0}; }
                gb[gi] = {gmin, gmax};
                mmin.x = std::min(mmin.x, gmin.x); mmin.y = std::min(mmin.y, gmin.y); mmin.z = std::min(mmin.z, gmin.z);
                mmax.x = std::max(mmax.x, gmax.x); mmax.y = std::max(mmax.y, gmax.y); mmax.z = std::max(mmax.z, gmax.z);
            }
            allMin.x = std::min(allMin.x, mmin.x); allMin.y = std::min(allMin.y, mmin.y); allMin.z = std::min(allMin.z, mmin.z);
            allMax.x = std::max(allMax.x, mmax.x); allMax.y = std::max(allMax.y, mmax.y); allMax.z = std::max(allMax.z, mmax.z);
            auto putAabb = [&](size_t o, const Vec3& a, const Vec3& b) {
                B.F32(mb, o + 0, a.x); B.F32(mb, o + 4, a.y); B.F32(mb, o + 8, a.z); B.F32(mb, o + 12, a.x);
                B.F32(mb, o + 16, b.x); B.F32(mb, o + 20, b.y); B.F32(mb, o + 24, b.z); B.F32(mb, o + 28, b.x);
            };
            size_t ai = 0;
            if (ng > 1) putAabb(mp.aabb, mmin, mmax), ai = 1;
            for (size_t gi = 0; gi < ng; gi++) putAabb(mp.aabb + (ai + gi) * 32, gb[gi].first, gb[gi].second);

            for (size_t gi = 0; gi < ng; gi++) {
                const Gen8Geometry& g = m.geometries[gi];
                GeoPlan& gp = mp.geos[gi];
                B.P(mb, mp.geoArr + gi * 4, mb, gp.off);
                if (gCellTarget) { if (!EmitCellGeometry(B, mb, gp.off, g, gCellHasSkel, m.skeletonBinding, rep)) return false; continue; }

                uint32_t flags; size_t stride;
                std::vector<VElem> el = BuildLayout(g, flags, stride);
                size_t vbytes = g.vertices.size() * stride, ibytes = g.indices.size() * 2;
                int vdata = B.New(true, std::max<size_t>(vbytes, 4), 16);
                int idata = B.New(true, std::max<size_t>(ibytes, 4), 16);
                for (size_t vi = 0; vi < g.vertices.size(); vi++) {
                    const Gen8Vertex& v = g.vertices[vi];
                    size_t base = vi * stride;
                    for (auto& e : el) {
                        size_t o = base + e.off;
                        switch (e.sem) {
                        case 0: B.F32(vdata, o, v.px); B.F32(vdata, o + 4, v.py); B.F32(vdata, o + 8, v.pz); break;
                        case 1: B.U32(vdata, o, v.weightsRaw); break;
                        case 2: B.U32(vdata, o, v.indicesRaw); break;
                        case 3: B.U32(vdata, o, EncodeDec3N(v.nx, v.ny, v.nz, 0)); break;
                        case 4: B.U32(vdata, o, v.colour0Raw); break;
                        case 5: B.U32(vdata, o, v.colour1Raw); break;
                        case 6: case 7: case 8: case 9: {
                            int c = e.sem - 6;
                            B.U16(vdata, o, FloatToHalf(v.uv[c][0])); B.U16(vdata, o + 2, FloatToHalf(v.uv[c][1]));
                            break; }
                        case 14: B.U32(vdata, o, EncodeDec3N(v.tx, v.ty, v.tz, v.tw < 0 ? 3u : 1u)); break;
                        }
                    }
                }
                for (size_t i = 0; i < g.indices.size(); i++) B.U16(idata, i * 2, g.indices[i]);

                // Declaration
                int decl = B.New(false, 0x10, 16);
                B.U32(decl, 0, flags);
                B.RawLE16(decl, 4, (uint16_t)stride);
                B.U8(decl, 7, (uint8_t)el.size());
                B.U32(decl, 8, (uint32_t)(kDeclTypes >> 32)); B.U32(decl, 12, (uint32_t)kDeclTypes);

                // VBDesc (0x40)
                int vb = B.New(false, 0x40, 16);
                B.Raw(vb, 0, VT_VBDESC, 4);
                B.U32(vb, 4, (uint32_t)stride << 16);
                B.P(vb, 8, vdata); B.U32(vb, 0x0C, (uint32_t)g.vertices.size());
                B.P(vb, 0x10, vdata); B.P(vb, 0x18, decl); B.P(vb, 0x1C, vb, 0x20);
                B.U32(vb, 0x20, 0x00200001u); B.U32(vb, 0x24, 1); B.U32(vb, 0x34, 0xFFFF0000u);
                B.P(vb, 0x38, vdata, 0, 3);
                B.U32(vb, 0x3C, 0x10000000u | ((uint32_t)(vbytes / 4) << 2) | 2u);

                // IBDesc (0x30)
                int ib = B.New(false, 0x30, 16);
                B.Raw(ib, 0, VT_IBDESC, 4);
                B.U32(ib, 4, (uint32_t)g.indices.size());
                B.P(ib, 8, idata); B.P(ib, 0x0C, ib, 0x10);
                B.U32(ib, 0x10, 0x20200002u); B.U32(ib, 0x14, 1); B.U32(ib, 0x24, 0xFFFF0000u);
                B.P(ib, 0x28, idata);
                B.U32(ib, 0x2C, (uint32_t)ibytes);   // EXACT size in bytes (real xft/xdr: count*2); before, |2 gave +2 bytes of extra reading

                // Geometry
                B.Raw(mb, gp.off, VT_GEOMETRY, 4);
                B.P(mb, gp.off + 0x0C, vb); B.P(mb, gp.off + 0x1C, ib);
                B.U32(mb, gp.off + 0x2C, (uint32_t)g.indices.size());
                B.U32(mb, gp.off + 0x30, (uint32_t)(g.indices.size() / 3));
                B.U16(mb, gp.off + 0x34, (uint16_t)g.vertices.size());
                B.RawLE16(mb, gp.off + 0x36, 3);
                if (!g.boneIds.empty()) B.P(mb, gp.off + 0x38, mb, gp.off + 0x50);
                B.RawLE16(mb, gp.off + 0x3C, (uint16_t)stride);
                B.U16(mb, gp.off + 0x3E, (uint16_t)g.boneIds.size());
                B.P(mb, gp.off + 0x40, vdata);
                for (size_t bi = 0; bi < g.boneIds.size(); bi++) B.U16(mb, gp.off + 0x50 + bi * 2, g.boneIds[bi]);
            }
        }
    }

    // ---- root ----
    Vec3 bmin = d.bboxMin, bmax = d.bboxMax;
    bool dValid = bmin.x < bmax.x || bmin.y < bmax.y || bmin.z < bmax.z;
    if (!dValid && allMin.x <= allMax.x) { bmin = allMin; bmax = allMax; }   // no source bbox: from the mesh
    B.Raw(root, 0, frag ? VT_FRAGDRAWABLE : VT_DRAWABLE, 4);
    if (top) B.P(root, 0x04, pages);
    if (!d.noShaderGroup) B.P(root, 0x08, sg);   // child fragment: no ShaderGroup of its own (null pointer, like the real xft)
    if (embDict >= 0) B.P(sg, 4, embDict);
    if (d.bound && !frag) B.P(root, 0x8C, WriteGen7BoundInto(B, *d.bound));
    if (skBlk >= 0) B.P(root, 0x0C, skBlk);
    if (skelOut) *skelOut = skBlk;
    float cx = bmin.x + (bmax.x - bmin.x) * 0.5f, cy = bmin.y + (bmax.y - bmin.y) * 0.5f, cz = bmin.z + (bmax.z - bmin.z) * 0.5f;
    float dx = bmax.x - bmin.x, dy = bmax.y - bmin.y, dz = bmax.z - bmin.z;
    B.F32(root, 0x10, cx); B.F32(root, 0x14, cy); B.F32(root, 0x18, cz); B.F32(root, 0x1C, 0.5f * std::sqrt(dx * dx + dy * dy + dz * dz));
    constexpr uint32_t kSentinel = 0x7F800001u;
    B.F32(root, 0x20, bmin.x); B.F32(root, 0x24, bmin.y); B.F32(root, 0x28, bmin.z); B.U32(root, 0x2C, kSentinel);
    B.F32(root, 0x30, bmax.x); B.F32(root, 0x34, bmax.y); B.F32(root, 0x38, bmax.z); B.U32(root, 0x3C, kSentinel);
    for (int l = 0; l < 4; l++) {
        if (!lods[l]->empty()) B.P(root, 0x40 + l * 4, mb, plans[l].hdr);
        B.F32(root, 0x50 + l * 4, d.lodDistance[l]);
        B.U32(root, 0x60 + l * 4, lods[l]->empty() ? 0u : d.renderMask[l]);   // 0 in absent LODs (real head_000_u)
    }
    B.U16(root, 0x76, (uint16_t)std::min<size_t>(0xFFFF, (modelsSize + 15) / 16));
    B.P(root, 0x78, mb, 0);
    std::string nm = d.name.empty() ? "drawable.#dr" : d.name;
    if (!frag) refStr(root, 0x7C, nm);
    if (!frag && !d.lights.empty()) {
        size_t nl = std::min<size_t>(d.lights.size(), 0xFFFF);
        int lb = B.New(false, nl * kLight7Size, 16);
        for (size_t i = 0; i < nl; i++) {
            if (d.lights[i].size() != kLight8Size) continue;
            uint8_t tmp[kLight7Size]; ConvertLight(d.lights[i].data(), tmp, false);
            B.Raw(lb, i * kLight7Size, tmp, kLight7Size);   // already in big-endian
        }
        B.P(root, 0x80, lb);
        B.U16(root, 0x84, (uint16_t)nl); B.U16(root, 0x86, (uint16_t)nl);
    }

    // ---- string block ----
    size_t total = 0; strOff.resize(strings.size());
    for (size_t i = 0; i < strings.size(); i++) { strOff[i] = total; total += strings[i].size() + 1; }
    strBlk = B.New(false, std::max<size_t>(total, 1), 1);
    for (size_t i = 0; i < strings.size(); i++) B.Raw(strBlk, strOff[i], (const uint8_t*)strings[i].c_str(), strings[i].size() + 1);
    for (auto& r : strRefs) B.P(r.blk, r.off, strBlk, strOff[r.idx]);

    return true;
}

bool BuildGen7FragDrawableBlocks(Builder& B, const Gen8Drawable& d, WriteReport& rep, int& rootOut, int& skelOut, bool cell) {
    skelOut = -1;
    gCellTarget = cell;
    bool ok = BuildDrawableBlocks(B, d, false, rep, rootOut, true, &skelOut);
    gCellTarget = false;
    return ok;
}

static bool FinishFile(Builder& B, gtac::Platform target, gtac::Rsc7File& out, WriteReport& rep) {
    uint32_t fp = 0, fv = 0; std::string err;
    if (!(target == gtac::Platform::Cell ? B.Layout(4096, fp, fv, err, 5504) : B.Layout(8192, fp, fv, err))) { rep.error = err; return false; }
    out = gtac::Rsc7File{};
    out.SourcePlatform = target;
    B.Emit(out.Physical, out.Virtual);
    // Version 0xa4 = (system nibble 0xa << 4) | graphics nibble 0x4, same as the real .xdr/.xdd.
    out.Header.Version = 0xa4;
    out.Header.FlagsPhys = fp | (0xAu << 28);
    out.Header.FlagsVirt = fv | (0x4u << 28);
    rep.physicalSize = out.Physical.size(); rep.virtualSize = out.Virtual.size();
    return true;
}

static bool CheckTarget(gtac::Platform target, WriteReport& rep) {
    if (target == gtac::Platform::PC) { rep.error = "2013 PC target is not written directly: generate Xenon (--to-gen7 ... xenon) and convert it to PC with the normal converter (<file.xdr> pc)."; return false; }
    return true;
}

bool BuildGen7DrawableFile(const Gen8Drawable& d, gtac::Platform target, gtac::Rsc7File& out, WriteReport& rep) {
    rep = WriteReport{};
    if (!CheckTarget(target, rep)) return false;
    gCellTarget = target == gtac::Platform::Cell;
    Builder B(gtac::IsBigEndian(target));
    int root = -1;
    bool ok = BuildDrawableBlocks(B, d, true, rep, root);
    if (!ok) { gCellTarget = false; return false; }
    ok = FinishFile(B, target, out, rep);
    gCellTarget = false;
    return ok;
}

// DrawableDictionary 2013 (ver Dictionary.h): +0 VT, +4 pagesInfo, +0xC = 1,
// +0x10 hashes (u32, SORTED), +0x14 count/cap, +0x18 pointers to drawables,
// +0x1C count/cap. The hashes are in ascending order (binary search).
bool BuildGen7DictionaryFile(const std::vector<Gen8DictEntry>& entriesIn, gtac::Platform target,
                             gtac::Rsc7File& out, WriteReport& rep) {
    rep = WriteReport{};
    if (!CheckTarget(target, rep)) return false;
    if (entriesIn.empty() || entriesIn.size() > 0xFFFF) { rep.error = "Dictionary empty or too large."; return false; }
    struct CellGuard { CellGuard(bool v) { gCellTarget = v; } ~CellGuard() { gCellTarget = false; } } cellGuard(target == gtac::Platform::Cell);
    std::vector<const Gen8DictEntry*> ents;
    for (auto& e : entriesIn) ents.push_back(&e);
    std::stable_sort(ents.begin(), ents.end(), [](const Gen8DictEntry* a, const Gen8DictEntry* b) { return a->hash < b->hash; });
    const size_t n = ents.size();

    Builder B(gtac::IsBigEndian(target));
    int dict = B.New(false, 0x20, 16);            // must be the first physical block (offset 0)
    int pages = B.New(false, 0x10, 16);
    B.pageInfoBlk = pages;
    int hashes = B.New(false, Align(n * 4, 16), 16);
    int ptrs = B.New(false, Align(n * 4, 16), 16);
    static const uint8_t VT_DICT[4] = {0x1c, 0x68, 0x81, 0x00};
    B.Raw(dict, 0, VT_DICT, 4);
    B.P(dict, 4, pages);
    B.U32(dict, 0x0C, 1);
    B.P(dict, 0x10, hashes); B.U16(dict, 0x14, (uint16_t)n); B.U16(dict, 0x16, (uint16_t)n);
    B.P(dict, 0x18, ptrs);   B.U16(dict, 0x1C, (uint16_t)n); B.U16(dict, 0x1E, (uint16_t)n);
    for (size_t i = 0; i < n; i++) {
        B.U32(hashes, i * 4, ents[i]->hash);
        int root = -1;
        WriteReport sub;
        if (!BuildDrawableBlocks(B, ents[i]->drawable, false, sub, root)) {
            rep.error = "Drawable #" + std::to_string(i) + " of the dictionary: " + sub.error; return false;
        }
        for (auto& w : sub.warnings) if (std::find(rep.warnings.begin(), rep.warnings.end(), w) == rep.warnings.end()) rep.warnings.push_back(w);
        B.P(ptrs, i * 4, root);
    }
    return FinishFile(B, target, out, rep);
}

} // namespace gtac::gen8
