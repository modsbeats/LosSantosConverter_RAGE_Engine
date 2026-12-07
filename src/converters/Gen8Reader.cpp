// Gen8Reader.cpp - GTAConverter
//
// Inverse of BuildGen8DrawableFile (see Gen8Drawable.cpp). Offsets
// confirmed against des_vaultdoor001_skin001.ydr (genuine PC ydr).
#include "Gen8Reader.h"
#include "TextureDict.h"
#include "BoundsConv.h"
#include <cstring>
#include <cmath>
#include <algorithm>
#include <map>

namespace gtac::gen8 {

namespace {

struct Mem {
    const std::vector<uint8_t>& sys;
    const std::vector<uint8_t>& gfx;

    // Resolves a 64-bit pgPtr to (pointer, bytes available until the end
    // of the block). nullptr if it is 0 or falls out of range.
    const uint8_t* Resolve(uint64_t ptr, size_t& avail) const {
        avail = 0;
        if (ptr == 0) return nullptr;
        uint64_t base = ptr & 0xF0000000ull;
        uint64_t off = ptr & 0x0FFFFFFFull;
        const std::vector<uint8_t>* blk = nullptr;
        if (base == 0x50000000ull) blk = &sys;
        else if (base == 0x60000000ull) blk = &gfx;
        else return nullptr;
        if (off >= blk->size()) return nullptr;
        avail = blk->size() - (size_t)off;
        return blk->data() + off;
    }
    const uint8_t* At(uint64_t ptr, size_t need) const {
        size_t av;
        const uint8_t* p = Resolve(ptr, av);
        return (p && av >= need) ? p : nullptr;
    }
};

template<typename T> T Rd(const uint8_t* p, size_t off) {
    T v; memcpy(&v, p + off, sizeof(T)); return v;
}

// Size in bytes of each VertexComponentType (CodeWalker VertexComponentTypes).
uint32_t CompSize(uint32_t t) {
    switch (t) {
        case 1: return 4;  // Half2
        case 2: return 4;  // Float
        case 3: return 8;  // Half4
        case 5: return 8;  // Float2
        case 6: return 12; // Float3
        case 7: return 16; // Float4
        case 8: return 4;  // UByte4
        case 9: return 4;  // Colour
        case 10: return 4; // RGBA8SNorm
        default: return 0;
    }
}

float HalfToFloat(uint16_t h) {
    uint32_t sign = (h >> 15) & 1, exp = (h >> 10) & 0x1F, man = h & 0x3FF;
    float v;
    if (exp == 0) v = std::ldexp((float)man, -24);
    else if (exp == 31) v = man ? NAN : INFINITY;
    else v = std::ldexp((float)(man | 0x400), (int)exp - 25);
    return sign ? -v : v;
}

float SNorm8(int8_t v) { return std::max(-1.0f, (float)v / 127.0f); }

struct Elem { int sem; uint32_t type, offset; };

} // namespace


static bool ReadSkeletonGen8(const Mem& mem, const uint8_t* sk, Gen8Skeleton& out, ReadReport& rep) {
    uint16_t n = Rd<uint16_t>(sk, 0x5E), childN = Rd<uint16_t>(sk, 0x60);
    out.flags1C = Rd<uint32_t>(sk, 0x1C);
    out.hash50 = Rd<uint32_t>(sk, 0x50); out.hash54 = Rd<uint32_t>(sk, 0x54); out.hash58 = Rd<uint32_t>(sk, 0x58);
    out.unknown5C = Rd<uint16_t>(sk, 0x5C); out.unknown62 = Rd<uint16_t>(sk, 0x62); out.unknown64 = Rd<uint32_t>(sk, 0x64);
    if (n == 0 || n > 1024) { rep.error = "Skeleton with invalid number of bones."; return false; }
    const uint8_t* bones = mem.At(Rd<uint64_t>(sk, 0x20), (size_t)n * 80);
    if (!bones) { rep.error = "Bone block out of range."; return false; }
    out.bones.resize(n);
    for (uint16_t i = 0; i < n; i++) {
        const uint8_t* b = bones + (size_t)i * 80;
        Gen8Bone& o = out.bones[i];
        memcpy(o.rotation, b + 0x00, 16); memcpy(o.translation, b + 0x10, 12);
        o.unknown1C = Rd<uint32_t>(b, 0x1C);
        memcpy(o.scale, b + 0x20, 12); o.unknown2C = Rd<float>(b, 0x2C);
        o.nextSibling = Rd<int16_t>(b, 0x30); o.parent = Rd<int16_t>(b, 0x32);
        o.unknown34 = Rd<uint32_t>(b, 0x34);
        size_t av; const uint8_t* nm = mem.Resolve(Rd<uint64_t>(b, 0x38), av);
        if (nm) { size_t k = 0; while (k < av && k < 256 && nm[k]) k++; o.name.assign((const char*)nm, k); }
        o.flags = Rd<uint16_t>(b, 0x40); o.index = Rd<int16_t>(b, 0x42); o.tag = Rd<uint16_t>(b, 0x44);
    }
    auto readMat = [&](uint64_t ptr, std::vector<float>& dst) {
        if (const uint8_t* m = mem.At(ptr, (size_t)n * 64)) { dst.resize((size_t)n * 16); memcpy(dst.data(), m, (size_t)n * 64); }
    };
    readMat(Rd<uint64_t>(sk, 0x28), out.transformationsInv);
    readMat(Rd<uint64_t>(sk, 0x30), out.transformations);
    if (const uint8_t* pi = mem.At(Rd<uint64_t>(sk, 0x38), (size_t)n * 2)) { out.parentIndices.resize(n); memcpy(out.parentIndices.data(), pi, (size_t)n * 2); }
    if (childN) if (const uint8_t* ci = mem.At(Rd<uint64_t>(sk, 0x40), (size_t)childN * 2)) { out.childIndices.resize(childN); memcpy(out.childIndices.data(), ci, (size_t)childN * 2); }
    // Bone-tags table
    uint16_t cap = Rd<uint16_t>(sk, 0x18);
    if (cap && cap <= 4096) if (const uint8_t* th = mem.At(Rd<uint64_t>(sk, 0x10), (size_t)cap * 8)) {
        out.tagCapacity = cap; out.tagCount = Rd<uint16_t>(sk, 0x1A);
        out.tagHeads.assign(cap, -1);
        std::map<uint64_t, int32_t> seen;
        for (uint16_t i = 0; i < cap; i++) {
            uint64_t e = Rd<uint64_t>(th, (size_t)i * 8);
            int32_t prev = -1;
            int guard = 0;
            while (e && guard++ < 4096) {
                auto it = seen.find(e);
                if (it != seen.end()) { if (prev >= 0) out.tagEntries[prev].next = it->second; else out.tagHeads[i] = it->second; break; }
                const uint8_t* en = mem.At(e, 16);
                if (!en) break;
                Gen8BoneTag t; t.tag = Rd<uint32_t>(en, 0); t.index = Rd<uint32_t>(en, 4);
                int32_t idx = (int32_t)out.tagEntries.size();
                out.tagEntries.push_back(t); seen[e] = idx;
                if (prev >= 0) out.tagEntries[prev].next = idx; else out.tagHeads[i] = idx;
                prev = idx;
                e = Rd<uint64_t>(en, 8);
            }
        }
    }
    return true;
}

static bool ReadGen8DrawableAt(const Mem& mem, uint64_t rootPtr, Gen8Drawable& out, ReadReport& rep, bool frag = false) {
    out = Gen8Drawable{};

    const uint8_t* root = mem.At(rootPtr, 0xB0);
    if (!root) { rep.error = "System block too small for a Gen8 Drawable."; return false; }

    // A Gen8 Drawable (64-bit) has at +0x50 the pointer (u64) to the header
    // of the high LOD and at +0x10 the one of the ShaderGroup. In a 2013 file (32-bit)
    // those fields are floats/32-bit pointers and do not fit the shape.
    // The VFT is not validated: genuine files and those from szio/fivefury use
    // different values (0x405xxxxx, 0x5005xxxx...).
    auto plausible = [&](uint64_t p) { return p == 0 || (((p >> 32) == 0) && ((p >> 28) == 5 || (p >> 28) == 6) && mem.At(p, 1)); };
    uint64_t lod0 = Rd<uint64_t>(root, 0x50), shg = Rd<uint64_t>(root, 0x10), skp = Rd<uint64_t>(root, 0x18);
    if (lod0 == 0 || !plausible(lod0) || !plausible(shg) || !plausible(skp)) {
        rep.error = "The system block does not look like a Gen8 Drawable (invalid 64-bit pointers). "
                    "If it is a 2013 ydr (version 164) use the normal conversion flow.";
        return false;
    }

    out.bboxMin = { Rd<float>(root, 0x30), Rd<float>(root, 0x34), Rd<float>(root, 0x38) };
    out.bboxMax = { Rd<float>(root, 0x40), Rd<float>(root, 0x44), Rd<float>(root, 0x48) };

    if (!frag) {
        size_t av; const uint8_t* nm = mem.Resolve(Rd<uint64_t>(root, 0xA8), av);
        if (nm) {
            size_t n = 0; while (n < av && n < 256 && nm[n]) n++;
            out.name.assign((const char*)nm, n);
        }
    }
    for (int i = 0; i < 4; i++) {
        out.lodDistance[i] = Rd<float>(root, 0x70 + i * 4);
        out.renderMask[i] = Rd<uint32_t>(root, 0x80 + i * 4);
    }
    if (!frag) {
        uint64_t lp = Rd<uint64_t>(root, 0xB0); uint16_t ln = Rd<uint16_t>(root, 0xB8);
        if (lp && ln) {
            const uint8_t* lb = mem.At(lp, (size_t)ln * 0xA8);
            if (lb) for (uint16_t i = 0; i < ln; i++) out.lights.emplace_back(lb + (size_t)i * 0xA8, lb + (size_t)(i + 1) * 0xA8);
            else rep.warnings.push_back("Lights (CLightAttr) out of range: not imported.");
        }
    }
    if (uint64_t skPtr = Rd<uint64_t>(root, 0x18)) {
        const uint8_t* sk = mem.At(skPtr, 0x70);
        if (!sk) { rep.error = "Skeleton out of range."; return false; }
        out.hadSkeleton = true;
        if (!ReadSkeletonGen8(mem, sk, out.skeleton, rep)) return false;
    }

    // ---------------- ShaderGroup ----------------
    uint64_t sgPtr = Rd<uint64_t>(root, 0x10);
    if (const uint8_t* sg = mem.At(sgPtr, 0x20)) {
        uint64_t arrPtr = Rd<uint64_t>(sg, 0x10);
        uint16_t shCount = Rd<uint16_t>(sg, 0x18);
        const uint8_t* arr = shCount ? mem.At(arrPtr, (size_t)shCount * 8) : nullptr;
        if (shCount && !arr) { rep.error = "Shader array out of range."; return false; }
        for (uint16_t i = 0; i < shCount; i++) {
            const uint8_t* sh = mem.At(Rd<uint64_t>(arr, i * 8), 0x30);
            if (!sh) { rep.error = "Shader " + std::to_string(i) + " out of range."; return false; }
            Gen8Shader s;
            s.nameHash = Rd<uint32_t>(sh, 0x08);
            s.fileHash = Rd<uint32_t>(sh, 0x18);
            s.renderBucket = Rd<uint8_t>(sh, 0x11);
            uint8_t pcount = Rd<uint8_t>(sh, 0x10);
            uint16_t paramSize = Rd<uint16_t>(sh, 0x14);
            uint64_t pptr = Rd<uint64_t>(sh, 0x00);
            if (pcount) {
                size_t hashOff = paramSize;
                const uint8_t* pb = mem.At(pptr, hashOff + (size_t)pcount * 4);
                if (!pb) { rep.error = "Shader parameter block " + std::to_string(i) + " out of range."; return false; }
                for (uint8_t k = 0; k < pcount; k++) {
                    const uint8_t* e = pb + (size_t)k * 16;
                    Gen8ShaderParam p;
                    p.hasHash = true;
                    p.hash = Rd<uint32_t>(pb, hashOff + (size_t)k * 4);
                    uint8_t dt = Rd<uint8_t>(e, 0);
                    uint64_t dptr = Rd<uint64_t>(e, 8);
                    if (dt == 0) {
                        p.isTexture = true;
                        if (dptr) {
                            const uint8_t* tex = mem.At(dptr, 0x38);
                            if (tex) {
                                size_t av; const uint8_t* nm = mem.Resolve(Rd<uint64_t>(tex, 0x28), av);
                                if (nm) { size_t n = 0; while (n < av && n < 256 && nm[n]) n++; p.textureName.assign((const char*)nm, n); }
                            }
                        }
                    } else {
                        const uint8_t* vd = mem.At(dptr, (size_t)dt * 16);
                        if (!vd) { rep.error = "Vec4 data of a parameter out of range."; return false; }
                        memcpy(p.vec4, vd, 16);
                        if (dt > 1) {
                            p.extraVec4.resize((size_t)(dt - 1) * 4);
                            memcpy(p.extraVec4.data(), vd + 16, (size_t)(dt - 1) * 16);
                        }
                    }
                    s.params.push_back(std::move(p));
                }
            }
            out.shaders.push_back(std::move(s));
        }
        rep.shaders = shCount;
        if (uint64_t tdp = Rd<uint64_t>(sg, 8)) {
            ReadReport tr;
            if (ReadGen8TexDictAt(mem.sys, mem.gfx, tdp, out.textures, tr)) {
                for (auto& w : tr.warnings) rep.warnings.push_back("Embedded textures: " + w);
            } else rep.warnings.push_back("Embedded textures not imported: " + tr.error);
        }
    } else if (sgPtr) {
        rep.error = "ShaderGroup out of range."; return false;
    }

    // ---------------- Models (4 LODs) ----------------
    std::vector<Gen8Model>* lodOut[4] = { &out.modelsHigh, &out.modelsMed, &out.modelsLow, &out.modelsVLow };
    for (int lodIdx = 0; lodIdx < 4; lodIdx++) {
    uint64_t lodPtr = Rd<uint64_t>(root, 0x50 + lodIdx * 8);
    if (!lodPtr) { if (lodIdx == 0) { rep.error = "The drawable has no HIGH LOD."; return false; } continue; }
    const uint8_t* lod = lodPtr ? mem.At(lodPtr, 0x10) : nullptr;
    if (lodPtr && !lod) { rep.error = "HIGH LOD header out of range."; return false; }
    uint16_t modelCount = Rd<uint16_t>(lod, 0x08);
    const uint8_t* marr = modelCount ? mem.At(Rd<uint64_t>(lod, 0), (size_t)modelCount * 8) : nullptr;
    if (modelCount && !marr) { rep.error = "Model array out of range."; return false; }

    for (uint16_t mi = 0; mi < modelCount; mi++) {
        const uint8_t* m = mem.At(Rd<uint64_t>(marr, mi * 8), 0x30);
        if (!m) { rep.error = "Model " + std::to_string(mi) + " out of range."; return false; }
        uint16_t gcount = Rd<uint16_t>(m, 0x10);
        const uint8_t* garr = gcount ? mem.At(Rd<uint64_t>(m, 0x08), (size_t)gcount * 8) : nullptr;
        if (gcount && !garr) { rep.error = "Geometry array out of range."; return false; }
        const uint8_t* smap = mem.At(Rd<uint64_t>(m, 0x20), (size_t)gcount * 2);
        Gen8Model model;
        memcpy(model.skeletonBinding, m + 0x28, 4);
        model.renderMaskFlags = Rd<uint16_t>(m, 0x2C);
        for (uint16_t gi = 0; gi < gcount; gi++) {
            const uint8_t* g = mem.At(Rd<uint64_t>(garr, gi * 8), 0x80);
            if (!g) { rep.error = "Geometry out of range."; return false; }
            Gen8Geometry geo;
            geo.shaderIndex = smap ? Rd<uint16_t>(smap, gi * 2) : 0;
            if (uint16_t nb = Rd<uint16_t>(g, 0x72)) {
                if (const uint8_t* bp = mem.At(Rd<uint64_t>(g, 0x68), (size_t)nb * 2)) {
                    geo.boneIds.resize(nb);
                    memcpy(geo.boneIds.data(), bp, (size_t)nb * 2);
                } else { rep.error = "Bone IDs out of range."; return false; }
            }

            const uint8_t* vb = mem.At(Rd<uint64_t>(g, 0x18), 0x38);
            const uint8_t* ib = mem.At(Rd<uint64_t>(g, 0x38), 0x18);
            if (!vb || !ib) { rep.error = "VertexBuffer/IndexBuffer out of range."; return false; }

            uint16_t stride = Rd<uint16_t>(vb, 0x08);
            uint32_t vcount = Rd<uint32_t>(vb, 0x18);
            uint32_t icount = Rd<uint32_t>(ib, 0x08);
            const uint8_t* decl = mem.At(Rd<uint64_t>(vb, 0x30), 0x10);
            if (!decl) { rep.error = "VertexDeclaration out of range."; return false; }
            uint32_t dflags = Rd<uint32_t>(decl, 0);
            uint64_t dtypes = Rd<uint64_t>(decl, 8);

            std::vector<Elem> elems;
            uint32_t off = 0;
            for (int s = 0; s < 16; s++) {
                if (!((dflags >> s) & 1)) continue;
                uint32_t t = (uint32_t)((dtypes >> (4 * s)) & 0xF);
                uint32_t sz = CompSize(t);
                if (!sz) { rep.error = "Unsupported vertex component type (semantic " + std::to_string(s) + ", type " + std::to_string(t) + ")."; return false; }
                elems.push_back({ s, t, off });
                off += sz;
            }
            if (off != stride) {
                rep.error = "The declaration adds up to " + std::to_string(off) + " bytes but the declared stride is " + std::to_string(stride) + ".";
                return false;
            }
            uint64_t vdp = Rd<uint64_t>(vb, 0x10);
            if (!vdp) vdp = Rd<uint64_t>(vb, 0x20);   // some exporters only fill DataPointer2
            const uint8_t* vdata = mem.At(vdp, (size_t)vcount * stride);
            uint64_t idp = Rd<uint64_t>(ib, 0x10);
            if (!idp) idp = Rd<uint64_t>(ib, 0x20);
            const uint8_t* idata = mem.At(idp, (size_t)icount * 2);
            if (vcount && !vdata) { rep.error = "Vertex data out of range."; return false; }
            if (icount && !idata) { rep.error = "Index data out of range."; return false; }

            geo.hasColour0 = geo.hasColour1 = geo.hasTangent = geo.hasBlend = false;
            geo.numUV = 0;
            for (auto& e : elems) {
                if (e.sem == 4) geo.hasColour0 = true;
                else if (e.sem == 5) geo.hasColour1 = true;
                else if (e.sem == 14) geo.hasTangent = true;
                else if (e.sem == 1 || e.sem == 2) geo.hasBlend = true;
                else if (e.sem >= 6 && e.sem <= 9) geo.numUV = std::max<int>(geo.numUV, e.sem - 6 + 1);
                else if (e.sem > 9 && e.sem != 14 && e.sem != 15)
                    rep.warnings.push_back("Unsupported vertex channel (texcoord4-7) ignored.");
            }
            if (geo.numUV == 0) geo.numUV = 0;

            geo.vertices.resize(vcount);
            for (uint32_t v = 0; v < vcount; v++) {
                const uint8_t* vp = vdata + (size_t)v * stride;
                Gen8Vertex& gv = geo.vertices[v];
                for (auto& e : elems) {
                    const uint8_t* f = vp + e.offset;
                    switch (e.sem) {
                    case 0: // Position
                        gv.px = Rd<float>(f, 0); gv.py = Rd<float>(f, 4); gv.pz = Rd<float>(f, 8);
                        break;
                    case 1: gv.weightsRaw = Rd<uint32_t>(f, 0); break;
                    case 2: gv.indicesRaw = Rd<uint32_t>(f, 0); break;
                    case 3: // Normal
                        if (e.type == 6 || e.type == 7) { gv.nx = Rd<float>(f, 0); gv.ny = Rd<float>(f, 4); gv.nz = Rd<float>(f, 8); }
                        else if (e.type == 10) { gv.nx = SNorm8((int8_t)f[0]); gv.ny = SNorm8((int8_t)f[1]); gv.nz = SNorm8((int8_t)f[2]); }
                        break;
                    case 4: gv.colour0Raw = Rd<uint32_t>(f, 0); break;
                    case 5: gv.colour1Raw = Rd<uint32_t>(f, 0); break;
                    case 6: case 7: case 8: case 9: {
                        int c = e.sem - 6;
                        if (e.type == 5 || e.type == 7) { gv.uv[c][0] = Rd<float>(f, 0); gv.uv[c][1] = Rd<float>(f, 4); }
                        else if (e.type == 1 || e.type == 3) { gv.uv[c][0] = HalfToFloat(Rd<uint16_t>(f, 0)); gv.uv[c][1] = HalfToFloat(Rd<uint16_t>(f, 2)); }
                        break; }
                    case 14: // Tangent
                        if (e.type == 7) { gv.tx = Rd<float>(f, 0); gv.ty = Rd<float>(f, 4); gv.tz = Rd<float>(f, 8); gv.tw = Rd<float>(f, 12); }
                        else if (e.type == 10) { gv.tx = SNorm8((int8_t)f[0]); gv.ty = SNorm8((int8_t)f[1]); gv.tz = SNorm8((int8_t)f[2]); gv.tw = SNorm8((int8_t)f[3]); }
                        break;
                    default: break;
                    }
                }
            }
            geo.indices.resize(icount);
            if (icount) memcpy(geo.indices.data(), idata, (size_t)icount * 2);
            for (uint16_t ix : geo.indices)
                if (ix >= vcount) { rep.error = "An index points outside the vertex buffer."; return false; }

            rep.vertices += vcount; rep.indices += icount; rep.geometries++;
            model.geometries.push_back(std::move(geo));
        }
        lodOut[lodIdx]->push_back(std::move(model));
        rep.models++;
    }
    }
    if (uint64_t bp = frag ? 0 : Rd<uint64_t>(root, 0xC8)) {
        ReadReport br;
        out.bound = ReadGen8BoundAt(mem.sys, mem.gfx, bp, br);
        for (auto& w : br.warnings) rep.warnings.push_back("Bound: " + w);
        if (!out.bound) rep.warnings.push_back("Drawable bound not imported.");
    }
    return true;
}


bool ReadGen8FragDrawable(const std::vector<uint8_t>& sys, const std::vector<uint8_t>& gfx, uint64_t rootPtr,
                          Gen8Drawable& out, ReadReport& rep) {
    Mem mem{sys, gfx};
    return ReadGen8DrawableAt(mem, rootPtr, out, rep, true);
}

bool ReadGen8Drawable(const std::vector<uint8_t>& sys, const std::vector<uint8_t>& gfx,
                      Gen8Drawable& out, ReadReport& rep) {
    Mem mem{sys, gfx};
    rep = ReadReport{};
    return ReadGen8DrawableAt(mem, 0x50000000ull, out, rep);
}

bool ReadGen8Dictionary(const std::vector<uint8_t>& sys, const std::vector<uint8_t>& gfx,
                        std::vector<Gen8DictEntry>& out, ReadReport& rep) {
    Mem mem{sys, gfx};
    rep = ReadReport{};
    out.clear();
    const uint8_t* root = mem.At(0x50000000ull, 0x40);
    if (!root) { rep.error = "System block too small for a Gen8 Drawable Dictionary."; return false; }
    uint64_t hp = Rd<uint64_t>(root, 0x20), dp = Rd<uint64_t>(root, 0x30);
    uint16_t hn = Rd<uint16_t>(root, 0x28), dn = Rd<uint16_t>(root, 0x38);
    const uint8_t* hashes = hn ? mem.At(hp, (size_t)hn * 4) : nullptr;
    const uint8_t* ptrs = dn ? mem.At(dp, (size_t)dn * 8) : nullptr;
    if (dn == 0 || !ptrs || hn != dn || !hashes) {
        rep.error = "Does not look like a Gen8 Drawable Dictionary (invalid hash/drawable arrays).";
        return false;
    }
    for (uint16_t i = 0; i < dn; i++) {
        Gen8DictEntry e;
        e.hash = Rd<uint32_t>(hashes, (size_t)i * 4);
        ReadReport sub;
        if (!ReadGen8DrawableAt(mem, Rd<uint64_t>(ptrs, (size_t)i * 8), e.drawable, sub)) {
            rep.error = "Drawable #" + std::to_string(i) + " of the dictionary: " + sub.error;
            return false;
        }
        rep.models += sub.models; rep.geometries += sub.geometries; rep.shaders += sub.shaders;
        rep.vertices += sub.vertices; rep.indices += sub.indices;
        for (auto& w : sub.warnings) if (std::find(rep.warnings.begin(), rep.warnings.end(), w) == rep.warnings.end()) rep.warnings.push_back(w);
        out.push_back(std::move(e));
    }
    return true;
}

} // namespace gtac::gen8
