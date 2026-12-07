// Gen8Drawable.cpp - GTAConverter
//
// Every offset and constant here comes from literally reading the source
// code of fivefury (write_drawable.py, write_models.py,
// write_geometry.py, write_buffers.py, write_materials.py) -- not
// guessed. See the comments in Gen8Drawable.h for the exact citations.
#include "Gen8Drawable.h"
#include "ShaderPresets.h"
#include <map>
#include "Gen8Reader.h"
#include "TextureDict.h"
#include "BoundsConv.h"
#include <cstring>
#include <cmath>
#include <algorithm>

namespace gtac::gen8 {

using Writer = gtac::gen8::Gen8Writer;

static uint64_t Ptr(size_t offset) { return Writer::SystemPtr(offset); }

constexpr uint32_t TEXTURE_BASE_VFT = 0x40617568u;

uint32_t JenkinsHash(const std::string& s) {
    uint32_t h = 0;
    for (unsigned char c : s) {
        h += c;
        h += (h << 10);
        h ^= (h >> 6);
    }
    h += (h << 3);
    h ^= (h >> 11);
    h += (h << 15);
    return h;
}

// --- TextureBase (0x50 bytes), see write_materials.py line ~310 --------
static size_t BuildTextureBase(Writer& sys, const std::string& textureName) {
    size_t nameOff = sys.Alloc(textureName.size() + 1, 1);
    sys.Write(nameOff, (const uint8_t*)textureName.c_str(), textureName.size() + 1);

    size_t off = sys.Alloc(0x50, 16);
    sys.PackU32(off + 0x00, TEXTURE_BASE_VFT);
    sys.PackU32(off + 0x04, 1);
    sys.PackU64(off + 0x28, Ptr(nameOff));
    sys.PackU16(off + 0x30, 1);
    sys.PackU16(off + 0x32, 2);
    return off;
}

// --- Parameter block (entries + inline data + hashes), see
// write_materials.py::write_shader_parameters_block. Returns
// {paramsPtr, count, parameterSize, parameterDataSize}. -----------------
struct ParamBlockResult { uint64_t paramsPtr; uint8_t count; uint16_t parameterSize; uint16_t parameterDataSize; uint8_t textureCount; };

static ParamBlockResult BuildParamBlock(Writer& sys, const std::vector<Gen8ShaderParam>& params, const std::map<std::string, size_t>* embTex = nullptr) {
    ParamBlockResult r{0, 0, 0, 0, 0};
    if (params.empty()) return r;

    size_t count = params.size();
    std::vector<uint8_t> inlineData;
    std::vector<uint64_t> dataPointers(count, 0);
    std::vector<uint8_t> dataTypes(count, 0);
    for (size_t i = 0; i < count; i++) {
        const auto& p = params[i];
        if (p.isTexture) {
            auto it = embTex ? embTex->find(LowerName(p.textureName)) : std::map<std::string, size_t>::const_iterator();
            size_t texBaseOff = (embTex && it != embTex->end()) ? it->second : BuildTextureBase(sys, p.textureName);
            dataPointers[i] = Ptr(texBaseOff);
            dataTypes[i] = 0;
            r.textureCount++;
        } else {
            dataTypes[i] = (uint8_t)(1 + params[i].extraVec4.size() / 4);
        }
    }

    size_t entriesSize = count * 16;
    size_t inlineOffsetInBlock = entriesSize;
    size_t inlineSize = 0;
    for (size_t i = 0; i < count; i++) if (!params[i].isTexture) inlineSize += 16 + params[i].extraVec4.size() * 4;
    size_t hashesOffsetInBlock = entriesSize + inlineSize;
    size_t parameterSize = entriesSize + inlineSize;
    size_t parameterBlockBaseSize = 32 + parameterSize + count * 4;
    size_t parameterDataSize = Writer::Align(parameterBlockBaseSize, 16);
    size_t parameterBlockSize = parameterBlockBaseSize + parameterDataSize * 4;

    size_t blockOff = sys.Alloc(parameterBlockSize, 16);

    size_t inlineCursor = inlineOffsetInBlock;
    for (size_t i = 0; i < count; i++) {
        size_t entryOff = blockOff + i * 16;
        sys.PackU8(entryOff + 0x00, dataTypes[i]);
        sys.PackU8(entryOff + 0x01, params[i].reg);
        if (params[i].isTexture) {
            sys.PackU64(entryOff + 0x08, dataPointers[i]);
        } else {
            sys.Write(blockOff + inlineCursor, (const uint8_t*)params[i].vec4, 16);
            if (!params[i].extraVec4.empty())
                sys.Write(blockOff + inlineCursor + 16, (const uint8_t*)params[i].extraVec4.data(), params[i].extraVec4.size() * 4);
            sys.PackU64(entryOff + 0x08, Ptr(blockOff + inlineCursor));
            inlineCursor += 16 + params[i].extraVec4.size() * 4;
        }
    }
    for (size_t i = 0; i < count; i++) {
        uint32_t h = params[i].hasHash ? params[i].hash : JenkinsHash(params[i].name);
        sys.PackU32(blockOff + hashesOffsetInBlock + i * 4, h);
    }

    r.paramsPtr = Ptr(blockOff);
    r.count = (uint8_t)count;
    r.parameterSize = (uint16_t)parameterSize;
    r.parameterDataSize = (uint16_t)parameterDataSize;
    return r;
}

// --- VertexDeclaration (0x10 bytes, ver write_buffers.py) ---------------
static size_t WriteDeclaration(Writer& sys, uint32_t flags, uint64_t typesValue, uint16_t stride) {
    size_t off = sys.Alloc(0x10, 16);
    sys.PackU32(off + 0x00, flags);
    sys.PackU16(off + 0x04, stride);
    sys.PackU8(off + 0x06, 0);
    int popcount = 0;
    for (uint32_t f = flags; f; f >>= 1) popcount += (f & 1);
    sys.PackU8(off + 0x07, (uint8_t)std::max(1, popcount));
    sys.PackU64(off + 0x08, typesValue);
    return off;
}

// --- Packing of ONE vertex, in the SEMANTIC order used by Gen8
// (Position=0, BlendWeights=1, BlendIndices=2, Normal=3, Colour0=4,
// Colour1=5, Texcoord0..3=6..9, Tangent=14 -- sorted by numeric
// value, confirmed in prepare.py). Only the channels that
// the geometry declares are written. ---
static size_t GeometryStride(const Gen8Geometry& g) {
    size_t s = 12 + 12; // Position + Normal (Float3)
    if (g.hasBlend) s += 8;
    if (g.hasColour0) s += 4;
    if (g.hasColour1) s += 4;
    s += (size_t)g.numUV * 8;
    if (g.hasTangent) s += 16;
    return s;
}
static void PackVertex(std::vector<uint8_t>& buf, size_t base, const Gen8Vertex& v, const Gen8Geometry& g) {
    size_t o = base;
    auto f = [&](float x){ memcpy(&buf[o], &x, 4); o += 4; };
    auto u = [&](uint32_t x){ memcpy(&buf[o], &x, 4); o += 4; };
    f(v.px); f(v.py); f(v.pz);
    if (g.hasBlend) { u(v.weightsRaw); u(v.indicesRaw); }
    f(v.nx); f(v.ny); f(v.nz);
    if (g.hasColour0) u(v.colour0Raw);
    if (g.hasColour1) u(v.colour1Raw);
    for (int i = 0; i < g.numUV; i++) { f(v.uv[i][0]); f(v.uv[i][1]); }
    if (g.hasTangent) { f(v.tx); f(v.ty); f(v.tz); f(v.tw); }
}

struct MeshBufferPack {
    size_t stride;
    size_t vertexBufferOff; // VertexBufferDesc
    size_t indexBufferOff;  // IndexBufferDesc
    size_t vertexDataOff;   // raw bytes
    size_t indexDataOff;    // raw bytes
    uint32_t vertexCount, indexCount;
    Vec3 boundsMin, boundsMax;
};

// --- VertexBufferDesc(0x80)/IndexBufferDesc(0x60) + raw data, see
// build_mesh_buffer_pack in write_buffers.py. EVERYTHING lives in "system". ---
static MeshBufferPack BuildMeshBufferPack(Writer& sys, const Gen8Geometry& geo) {
    MeshBufferPack pack{};
    pack.stride = GeometryStride(geo);
    pack.vertexCount = (uint32_t)geo.vertices.size();
    pack.indexCount = (uint32_t)geo.indices.size();

    // raw vertex data
    size_t vertexBytes = geo.vertices.size() * pack.stride;
    pack.vertexDataOff = sys.Alloc(vertexBytes, 16);
    std::vector<uint8_t> vbuf(vertexBytes);
    Vec3 bmin{1e30f,1e30f,1e30f}, bmax{-1e30f,-1e30f,-1e30f};
    for (size_t i = 0; i < geo.vertices.size(); i++) {
        PackVertex(vbuf, i * pack.stride, geo.vertices[i], geo);
        const auto& v = geo.vertices[i];
        bmin.x = std::min(bmin.x, v.px); bmin.y = std::min(bmin.y, v.py); bmin.z = std::min(bmin.z, v.pz);
        bmax.x = std::max(bmax.x, v.px); bmax.y = std::max(bmax.y, v.py); bmax.z = std::max(bmax.z, v.pz);
    }
    pack.boundsMin = bmin; pack.boundsMax = bmax;
    sys.Write(pack.vertexDataOff, vbuf.data(), vbuf.size());

    // raw index data
    size_t indexBytes = geo.indices.size() * 2;
    pack.indexDataOff = sys.Alloc(indexBytes, 4);
    sys.Write(pack.indexDataOff, (const uint8_t*)geo.indices.data(), indexBytes);

    // declaration (canonical types: Float3 pos/normal, Colour for
    // color/blend, Float2 texcoords, Float4 tangent)
    uint32_t declFlags = (1u<<(uint32_t)Semantic::Position) | (1u<<(uint32_t)Semantic::Normal);
    uint64_t declTypes = 0x7755555555996996ull; // real base: unused slots = 5, tangent/binormal = 7
    auto setT = [&](Semantic s, CompType t) {
        declFlags |= (1u<<(uint32_t)s);
        declTypes = (declTypes & ~(0xFull << (4*(uint32_t)s))) | ((uint64_t)t << (4*(uint32_t)s));
    };
    setT(Semantic::Position, CompType::Float3);
    setT(Semantic::Normal, CompType::Float3);
    if (geo.hasBlend) { setT(Semantic::BlendWeights, CompType::Colour); setT(Semantic::BlendIndices, CompType::Colour); }
    if (geo.hasColour0) setT(Semantic::Colour0, CompType::Colour);
    if (geo.hasColour1) setT(Semantic::Colour1, CompType::Colour);
    for (int i = 0; i < geo.numUV; i++) setT((Semantic)((uint32_t)Semantic::Texcoord0 + i), CompType::Float2);
    if (geo.hasTangent) setT(Semantic::Tangent, CompType::Float4);
    size_t declOff = WriteDeclaration(sys, declFlags, declTypes, (uint16_t)pack.stride);

    // VertexBufferDesc (0x80 bytes)
    pack.vertexBufferOff = sys.Alloc(0x80, 16);
    sys.PackU32(pack.vertexBufferOff + 0x00, VFT::VertexBuffer);
    sys.PackU32(pack.vertexBufferOff + 0x04, 1);
    sys.PackU16(pack.vertexBufferOff + 0x08, (uint16_t)pack.stride);
    sys.PackU16(pack.vertexBufferOff + 0x0A, 0); // flags
    sys.PackU32(pack.vertexBufferOff + 0x0C, 0);
    sys.PackU64(pack.vertexBufferOff + 0x10, Ptr(pack.vertexDataOff));
    sys.PackU32(pack.vertexBufferOff + 0x18, pack.vertexCount);
    sys.PackU32(pack.vertexBufferOff + 0x1C, 0);
    sys.PackU64(pack.vertexBufferOff + 0x20, Ptr(pack.vertexDataOff));
    sys.PackU64(pack.vertexBufferOff + 0x30, Ptr(declOff));

    // IndexBufferDesc (0x60 bytes)
    pack.indexBufferOff = sys.Alloc(0x60, 16);
    sys.PackU32(pack.indexBufferOff + 0x00, VFT::IndexBuffer);
    sys.PackU32(pack.indexBufferOff + 0x04, 1);
    sys.PackU32(pack.indexBufferOff + 0x08, pack.indexCount);
    sys.PackU32(pack.indexBufferOff + 0x0C, 0);
    sys.PackU64(pack.indexBufferOff + 0x10, Ptr(pack.indexDataOff));

    return pack;
}

// --- Geometry (0x98 bytes + inline bone ids), see write_geometry.py ------
// With bone_ids_count > 4, 8 bytes of padding are inserted before the array
// (bone_ids_tail_offset); the pointer to the bone ids points INSIDE the
// same geometry block.
static size_t GeometryBlockSize(size_t boneIdsCount) {
    size_t size = 0x98;
    if (boneIdsCount > 0) {
        if (boneIdsCount > 4) size += 8;
        size += boneIdsCount * 2;
    }
    return size;
}
static size_t BoneIdsTailOffset(size_t boneIdsCount) { return 0x98 + (boneIdsCount > 4 ? 8 : 0); }

static std::vector<uint8_t> BuildGeometryBytes(const MeshBufferPack& pack, const std::vector<uint16_t>& boneIds) {
    std::vector<uint8_t> data(GeometryBlockSize(boneIds.size()), 0);
    auto p32 = [&](size_t o, uint32_t v){ memcpy(&data[o], &v, 4); };
    auto p64 = [&](size_t o, uint64_t v){ memcpy(&data[o], &v, 8); };
    auto p16 = [&](size_t o, uint16_t v){ memcpy(&data[o], &v, 2); };
    p32(0x00, VFT::Geometry);
    p32(0x04, 1);
    p64(0x18, Ptr(pack.vertexBufferOff));
    p64(0x38, Ptr(pack.indexBufferOff));
    p32(0x58, pack.indexCount);
    p32(0x5C, pack.indexCount / 3);
    p16(0x60, (uint16_t)pack.vertexCount);
    p16(0x62, 3);
    // 0x68 (pointer to bone ids) is completed in BuildModel when the absolute
    // position of the block is known.
    p16(0x70, (uint16_t)pack.stride);
    p16(0x72, (uint16_t)boneIds.size());
    p64(0x78, Ptr(pack.vertexDataOff));
    if (!boneIds.empty())
        memcpy(&data[BoneIdsTailOffset(boneIds.size())], boneIds.data(), boneIds.size() * 2);
    return data;
}

// --- Model (fixed 0x30 header + arrays + inline geometries), see
// write_models.py::build_model_block/model_block_size ---
static size_t ModelBlockSize(const std::vector<size_t>& geometryLengths) {
    size_t count = geometryLengths.size();
    size_t offset = 0x30 + count * 2;
    offset = (count == 1) ? offset + 6 : Writer::Align(offset, 16);
    offset += count * 8;
    offset = Writer::Align(offset, 16);
    size_t boundsCount = (count <= 1) ? count : count + 1;
    offset += boundsCount * 32;
    for (size_t len : geometryLengths) {
        offset = Writer::Align(offset, 16);
        offset += len;
    }
    return offset;
}

static void PackAabb(std::vector<uint8_t>& data, size_t off, const Vec3& bmin, const Vec3& bmax) {
    float vals[8] = { bmin.x, bmin.y, bmin.z, bmin.x, bmax.x, bmax.y, bmax.z, bmax.x };
    memcpy(&data[off], vals, 32);
}

static size_t BuildModel(Writer& sys, const Gen8Model& model, uint32_t& outGeometryCount, size_t* outBlockSize = nullptr) {
    std::vector<MeshBufferPack> packs;
    std::vector<std::vector<uint8_t>> geometryBytesList;
    for (auto& geo : model.geometries) {
        MeshBufferPack pack = BuildMeshBufferPack(sys, geo);
        geometryBytesList.push_back(BuildGeometryBytes(pack, geo.boneIds));
        packs.push_back(pack);
    }
    size_t count = packs.size();
    outGeometryCount = (uint32_t)count;
    std::vector<size_t> lens;
    for (auto& gb : geometryBytesList) lens.push_back(gb.size());
    size_t blockSize = ModelBlockSize(lens);
    if (outBlockSize) *outBlockSize = blockSize;

    size_t modelOff = sys.Alloc(blockSize, 16);
    std::vector<uint8_t> data(blockSize, 0);

    size_t shaderMappingOff = 0x30;
    size_t cursor = shaderMappingOff + count * 2;
    cursor = (count == 1) ? cursor + 6 : Writer::Align(cursor, 16);
    size_t geometriesPtrOff = cursor;
    cursor += count * 8;
    cursor = Writer::Align(cursor, 16);
    size_t boundsOff = cursor;

    size_t boundsCount = (count <= 1) ? count : count + 1;
    if (count > 1) {
        Vec3 allMin{1e30f,1e30f,1e30f}, allMax{-1e30f,-1e30f,-1e30f};
        for (auto& p : packs) {
            allMin.x = std::min(allMin.x, p.boundsMin.x); allMin.y = std::min(allMin.y, p.boundsMin.y); allMin.z = std::min(allMin.z, p.boundsMin.z);
            allMax.x = std::max(allMax.x, p.boundsMax.x); allMax.y = std::max(allMax.y, p.boundsMax.y); allMax.z = std::max(allMax.z, p.boundsMax.z);
        }
        PackAabb(data, boundsOff, allMin, allMax);
    }
    for (size_t i = 0; i < count; i++) {
        size_t o = boundsOff + ((count > 1 ? i + 1 : i)) * 32;
        PackAabb(data, o, packs[i].boundsMin, packs[i].boundsMax);
    }
    cursor = boundsOff + boundsCount * 32;

    std::vector<size_t> geometryOffsets;
    for (size_t i = 0; i < count; i++) {
        cursor = Writer::Align(cursor, 16);
        geometryOffsets.push_back(cursor);
        memcpy(&data[cursor], geometryBytesList[i].data(), geometryBytesList[i].size());
        if (!model.geometries[i].boneIds.empty()) {
            uint64_t bp = Ptr(modelOff + cursor + BoneIdsTailOffset(model.geometries[i].boneIds.size()));
            memcpy(&data[cursor + 0x68], &bp, 8);
        }
        cursor += geometryBytesList[i].size();
    }

    auto p32 = [&](size_t o, uint32_t v){ memcpy(&data[o], &v, 4); };
    auto p64 = [&](size_t o, uint64_t v){ memcpy(&data[o], &v, 8); };
    auto p16 = [&](size_t o, uint16_t v){ memcpy(&data[o], &v, 2); };
    p32(0x00, VFT::Model);
    p32(0x04, 1);
    p64(0x08, Ptr(modelOff + geometriesPtrOff));
    p16(0x10, (uint16_t)count);
    p16(0x12, (uint16_t)count);
    p32(0x14, 0);
    p64(0x18, Ptr(modelOff + boundsOff));
    p64(0x20, Ptr(modelOff + shaderMappingOff));
    memcpy(&data[0x28], model.skeletonBinding, 4);
    p16(0x2C, model.renderMaskFlags);
    p16(0x2E, (uint16_t)count);

    for (size_t i = 0; i < count; i++) {
        p16(shaderMappingOff + i*2, (uint16_t)model.geometries[i].shaderIndex);
        p64(geometriesPtrOff + i*8, Ptr(modelOff + geometryOffsets[i]));
    }

    sys.Write(modelOff, data.data(), data.size());
    return modelOff;
}

// --- ShaderGroup (0x40) + Shaders (0x30 each, without parameters for now) --
static size_t BuildShaderGroup(Writer& sys, const std::vector<Gen8Shader>& shadersIn, const std::map<std::string, size_t>* embTex = nullptr) {
    // Only what exists in the PC engine: exact parameters of the preset (see ShaderPresets.h).
    std::vector<Gen8Shader> shaders = shadersIn;
    for (auto& sh : shaders) ConformShaderToPC(sh);
    size_t sgOff = sys.Alloc(0x40, 16);
    size_t shaderPtrsOff = shaders.empty() ? 0 : sys.Alloc(shaders.size() * 8, 8);
    if (!shaders.empty()) {
        sys.PackU64(sgOff + 0x10, Ptr(shaderPtrsOff));
        sys.PackU16(sgOff + 0x18, (uint16_t)shaders.size());
        sys.PackU16(sgOff + 0x1A, (uint16_t)shaders.size());
    }
    sys.PackU32(sgOff + 0x00, VFT::ShaderGroup);
    sys.PackU32(sgOff + 0x04, 1);
    sys.PackU32(sgOff + 0x30, 4);

    for (size_t i = 0; i < shaders.size(); i++) {
        size_t shOff = sys.Alloc(0x30, 16);
        sys.PackU64(shaderPtrsOff + i*8, Ptr(shOff));
        const auto& sh = shaders[i];
        ParamBlockResult pb = BuildParamBlock(sys, sh.params, embTex);
        sys.PackU64(shOff + 0x00, pb.paramsPtr);
        sys.PackU32(shOff + 0x08, sh.nameHash);
        sys.PackU32(shOff + 0x0C, 0);
        sys.PackU8(shOff + 0x10, pb.count);
        sys.PackU8(shOff + 0x11, sh.renderBucket);
        sys.PackU16(shOff + 0x12, 0x8000);
        sys.PackU16(shOff + 0x14, pb.parameterSize);
        sys.PackU16(shOff + 0x16, pb.parameterDataSize);
        sys.PackU32(shOff + 0x18, sh.fileHash);
        sys.PackU32(shOff + 0x1C, 0);
        sys.PackU32(shOff + 0x20, ((1u << sh.renderBucket) | 0xFF00u));
        sys.PackU16(shOff + 0x24, 0);
        sys.PackU8(shOff + 0x26, 0);
        sys.PackU8(shOff + 0x27, pb.textureCount);
    }
    return sgOff;
}

// --- Skeleton, 1:1 port of fivefury write_skeleton.py -------------------
static size_t BuildSkeleton(Writer& sys, const Gen8Skeleton& sk) {
    if (sk.bones.empty()) return 0;
    const size_t n = sk.bones.size();

    std::vector<size_t> nameOff(n);
    for (size_t i = 0; i < n; i++) {
        std::string nm = sk.bones[i].name.empty() ? "bone_" + std::to_string(i) : sk.bones[i].name;
        nameOff[i] = sys.Alloc(nm.size() + 1, 8);
        sys.Write(nameOff[i], (const uint8_t*)nm.c_str(), nm.size() + 1);
    }
    size_t parentOff = 0, childOff = 0, invOff = 0, trOff = 0;
    if (!sk.parentIndices.empty()) {
        parentOff = sys.Alloc(sk.parentIndices.size() * 2, 16);
        sys.Write(parentOff, (const uint8_t*)sk.parentIndices.data(), sk.parentIndices.size() * 2);
    }
    if (!sk.childIndices.empty()) {
        childOff = sys.Alloc(sk.childIndices.size() * 2, 16);
        sys.Write(childOff, (const uint8_t*)sk.childIndices.data(), sk.childIndices.size() * 2);
    }
    if (sk.transformationsInv.size() == n * 16) {
        invOff = sys.Alloc(n * 64, 16);
        sys.Write(invOff, (const uint8_t*)sk.transformationsInv.data(), n * 64);
    }
    if (sk.transformations.size() == n * 16) {
        trOff = sys.Alloc(n * 64, 16);
        sys.Write(trOff, (const uint8_t*)sk.transformations.data(), n * 64);
    }

    size_t bonesBlock = sys.Alloc(16 + n * 80, 16);
    sys.PackU32(bonesBlock, (uint32_t)n);
    size_t bonesPtr = bonesBlock + 16;
    for (size_t i = 0; i < n; i++) {
        const Gen8Bone& b = sk.bones[i];
        size_t o = bonesPtr + i * 80;
        sys.Write(o + 0x00, (const uint8_t*)b.rotation, 16);
        sys.Write(o + 0x10, (const uint8_t*)b.translation, 12);
        sys.PackU32(o + 0x1C, b.unknown1C);
        sys.Write(o + 0x20, (const uint8_t*)b.scale, 12);
        sys.PackF32(o + 0x2C, b.unknown2C);
        sys.PackU16(o + 0x30, (uint16_t)b.nextSibling);
        sys.PackU16(o + 0x32, (uint16_t)b.parent);
        sys.PackU32(o + 0x34, b.unknown34);
        sys.PackU64(o + 0x38, Ptr(nameOff[i]));
        sys.PackU16(o + 0x40, b.flags);
        sys.PackU16(o + 0x42, (uint16_t)b.index);
        sys.PackU16(o + 0x44, b.tag);
        sys.PackU16(o + 0x46, (uint16_t)b.index);
    }

    // Bone-tags table: chained entries (16 bytes) + array of heads.
    size_t tagsOff = 0;
    if (sk.tagCapacity && sk.tagHeads.size() == sk.tagCapacity) {
        std::vector<size_t> entryOff(sk.tagEntries.size());
        for (size_t i = 0; i < sk.tagEntries.size(); i++) entryOff[i] = sys.Alloc(16, 16);
        for (size_t i = 0; i < sk.tagEntries.size(); i++) {
            sys.PackU32(entryOff[i] + 0, sk.tagEntries[i].tag);
            sys.PackU32(entryOff[i] + 4, sk.tagEntries[i].index);
            int32_t nx = sk.tagEntries[i].next;
            sys.PackU64(entryOff[i] + 8, (nx >= 0 && (size_t)nx < entryOff.size()) ? Ptr(entryOff[nx]) : 0);
        }
        tagsOff = sys.Alloc((size_t)sk.tagCapacity * 8, 16);
        for (size_t i = 0; i < sk.tagCapacity; i++) {
            int32_t h = sk.tagHeads[i];
            sys.PackU64(tagsOff + i * 8, (h >= 0 && (size_t)h < entryOff.size()) ? Ptr(entryOff[h]) : 0);
        }
    }

    size_t skOff = sys.Alloc(112, 16);
    sys.PackU32(skOff + 0x00, VFT::Skeleton);
    sys.PackU32(skOff + 0x04, 1);
    sys.PackU64(skOff + 0x10, tagsOff ? Ptr(tagsOff) : 0);
    sys.PackU16(skOff + 0x18, tagsOff ? sk.tagCapacity : 0);
    sys.PackU16(skOff + 0x1A, tagsOff ? sk.tagCount : 0);
    sys.PackU32(skOff + 0x1C, sk.flags1C);
    sys.PackU64(skOff + 0x20, Ptr(bonesPtr));
    sys.PackU64(skOff + 0x28, invOff ? Ptr(invOff) : 0);
    sys.PackU64(skOff + 0x30, trOff ? Ptr(trOff) : 0);
    sys.PackU64(skOff + 0x38, parentOff ? Ptr(parentOff) : 0);
    sys.PackU64(skOff + 0x40, childOff ? Ptr(childOff) : 0);
    sys.PackU32(skOff + 0x50, sk.hash50);
    sys.PackU32(skOff + 0x54, sk.hash54);
    sys.PackU32(skOff + 0x58, sk.hash58);
    sys.PackU16(skOff + 0x5C, sk.unknown5C);
    sys.PackU16(skOff + 0x5E, (uint16_t)n);
    sys.PackU16(skOff + 0x60, (uint16_t)sk.childIndices.size());
    sys.PackU16(skOff + 0x62, sk.unknown62);
    sys.PackU32(skOff + 0x64, sk.unknown64);
    return skOff;
}

// Writes a complete Drawable into `sys` and returns the offset of its root.
// `embedded`: drawable inside a Drawable Dictionary (without pagesInfo, "embedded drawable"
// VFT of fivefury).
static size_t WriteDrawable(Writer& sys, const Gen8Drawable& d, bool embedded, size_t* pagesOutOff = nullptr, bool frag = false, size_t* skelOut = nullptr) {
    size_t rootOff = sys.Alloc(frag ? 0x150 : 0xD0, 16);

    // pages_info: minimal block (16 bytes, no pages reported -- see
    // write_pages_info in write_drawable.py; page_counts=(0,0) is valid
    // for a small resource that fits in a few pages).
    size_t pagesOff = embedded ? 0 : sys.Alloc(0x10, 16);
    if (pagesOutOff) *pagesOutOff = pagesOff ? pagesOff : (size_t)-1;
    if (!embedded) {
    sys.PackU32(pagesOff + 0x00, 0);
    sys.PackU32(pagesOff + 0x04, 0);
    sys.PackU8(pagesOff + 0x08, 0);
    sys.PackU8(pagesOff + 0x09, 0);
    sys.PackU16(pagesOff + 0x0A, 0);
    sys.PackU32(pagesOff + 0x0C, 0);
    }

    std::map<std::string, size_t> embTex;
    size_t embDict = d.textures.empty() ? 0 : WriteGen8TexDict(sys, d.textures, true, (size_t)-1, (size_t)-1, &embTex);
    size_t shaderGroupOff = d.noShaderGroup ? 0 : BuildShaderGroup(sys, d.shaders, &embTex);
    if (embDict && shaderGroupOff) sys.PackU64(shaderGroupOff + 0x08, Ptr(embDict));
    size_t skeletonOff = d.hadSkeleton ? BuildSkeleton(sys, d.skeleton) : 0;
    if (skelOut) *skelOut = skeletonOff;

    // Up to 4 LODs (HIGH, MEDIUM, LOW, VERY LOW). Each LOD: models + a
    // header (0x10 bytes + array of pointers to models), as in
    // write_drawable_models_block of fivefury.
    const std::vector<Gen8Model>* lodModels[4] = { &d.modelsHigh, &d.modelsMed, &d.modelsLow, &d.modelsVLow };
    size_t lodHeaderOff[4] = {0, 0, 0, 0};
    size_t modelsBlockStart = 0;
    size_t modelsBytes = 0;       // LOD headers + model blocks (field +0x9A, in units of 16 bytes)
    uint16_t totalUnits = 0;
    for (int lod = 0; lod < 4; lod++) {
        if (lodModels[lod]->empty()) continue;
        std::vector<size_t> modelOffsets;
        for (auto& model : *lodModels[lod]) {
            uint32_t geoCount;
            size_t bsz = 0;
            modelOffsets.push_back(BuildModel(sys, model, geoCount, &bsz));
            modelsBytes += Writer::Align(bsz, 16);
        }
        size_t headerSize = 0x10 + modelOffsets.size() * 8;
        modelsBytes += Writer::Align(headerSize, 16);
        size_t hdr = sys.Alloc(headerSize, 16);
        if (!modelsBlockStart) modelsBlockStart = hdr;
        lodHeaderOff[lod] = hdr;
        sys.PackU64(hdr + 0x00, Ptr(hdr + 0x10));
        sys.PackU16(hdr + 0x08, (uint16_t)modelOffsets.size());
        sys.PackU16(hdr + 0x0A, (uint16_t)modelOffsets.size());
        sys.PackU32(hdr + 0x0C, 0);
        for (size_t i = 0; i < modelOffsets.size(); i++)
            sys.PackU64(hdr + 0x10 + i * 8, Ptr(modelOffsets[i]));
    }
    if (modelsBlockStart)
        totalUnits = (uint16_t)std::min<size_t>(0xFFFF, (modelsBytes + 15) / 16);
    size_t modelsHeaderOff = lodHeaderOff[0];

    // drawable name (standard extension, empty string valid)
    size_t nameOff = sys.Alloc(d.name.size() + 1, 1);
    if (!d.name.empty()) sys.Write(nameOff, (const uint8_t*)d.name.c_str(), d.name.size());
    sys.PackU8(nameOff + d.name.size(), 0);

    // --- header of the root Drawable ---
    constexpr uint32_t kSentinel = 0x7F800001u;
    sys.PackU32(rootOff + 0x00, embedded ? 0x40571168u : VFT::Drawable);
    sys.PackU32(rootOff + 0x04, 1);
    sys.PackU64(rootOff + 0x08, pagesOff ? Ptr(pagesOff) : 0);
    sys.PackU64(rootOff + 0x10, shaderGroupOff ? Ptr(shaderGroupOff) : 0);
    sys.PackU64(rootOff + 0x18, skeletonOff ? Ptr(skeletonOff) : 0);
    sys.PackF32(rootOff + 0x20, d.bboxMin.x + (d.bboxMax.x - d.bboxMin.x)*0.5f);
    sys.PackF32(rootOff + 0x24, d.bboxMin.y + (d.bboxMax.y - d.bboxMin.y)*0.5f);
    sys.PackF32(rootOff + 0x28, d.bboxMin.z + (d.bboxMax.z - d.bboxMin.z)*0.5f);
    float dx = d.bboxMax.x-d.bboxMin.x, dy = d.bboxMax.y-d.bboxMin.y, dz = d.bboxMax.z-d.bboxMin.z;
    sys.PackF32(rootOff + 0x2C, 0.5f * std::sqrt(dx*dx+dy*dy+dz*dz));
    sys.PackF32(rootOff + 0x30, d.bboxMin.x);
    sys.PackF32(rootOff + 0x34, d.bboxMin.y);
    sys.PackF32(rootOff + 0x38, d.bboxMin.z);
    sys.PackU32(rootOff + 0x3C, kSentinel);
    sys.PackF32(rootOff + 0x40, d.bboxMax.x);
    sys.PackF32(rootOff + 0x44, d.bboxMax.y);
    sys.PackF32(rootOff + 0x48, d.bboxMax.z);
    sys.PackU32(rootOff + 0x4C, kSentinel);
    for (int lod = 0; lod < 4; lod++)
        sys.PackU64(rootOff + 0x50 + lod * 8, lodHeaderOff[lod] ? Ptr(lodHeaderOff[lod]) : 0);
    for (int i = 0; i < 4; i++) {
        sys.PackF32(rootOff + 0x70 + i * 4, d.lodDistance[i]);
        sys.PackU32(rootOff + 0x80 + i * 4, d.renderMask[i]);
    }
    sys.PackU64(rootOff + 0x90, 0); // joints
    sys.PackU16(rootOff + 0x98, 0);
    sys.PackU16(rootOff + 0x9A, totalUnits);
    sys.PackU32(rootOff + 0x9C, 0);
    sys.PackU64(rootOff + 0xA0, modelsBlockStart ? Ptr(modelsBlockStart) : 0);
    if (!frag) {
    sys.PackU64(rootOff + 0xA8, Ptr(nameOff));
    {
        size_t nl = std::min<size_t>(d.lights.size(), 0xFFFF);
        size_t lightsOff = 0;
        if (nl) {
            lightsOff = sys.Alloc(nl * 0xA8, 16);
            for (size_t i = 0; i < nl; i++) if (d.lights[i].size() == 0xA8) sys.Write(lightsOff + i * 0xA8, d.lights[i].data(), 0xA8);
        }
        sys.PackU64(rootOff + 0xB0, lightsOff ? Ptr(lightsOff) : 0);
        sys.PackU16(rootOff + 0xB8, (uint16_t)nl);
        sys.PackU16(rootOff + 0xBA, (uint16_t)nl);
    }
    sys.PackU32(rootOff + 0xBC, 0);
    sys.PackU64(rootOff + 0xC0, 0);
    sys.PackU64(rootOff + 0xC8, d.bound ? Ptr(WriteGen8BoundInto(sys, *d.bound)) : 0);
    }

    return rootOff;
}

size_t WriteGen8FragDrawable(Gen8Writer& w, const Gen8Drawable& d, size_t* skelOut) {
    size_t r = WriteDrawable(w, d, true, nullptr, true, skelOut);
    w.PackU32(r + 0x00, 0x40604bc8u);   // VFT de FragDrawable (yft real, prop_flag_us_r)
    return r;
}

std::vector<uint8_t> BuildGen8DrawableFile(const Gen8Drawable& d, uint32_t version) {
    Writer sys(0); // Drawable root arranca en offset absoluto 0
    size_t pagesOff = (size_t)-1;
    WriteDrawable(sys, d, false, &pagesOff);
    Writer::Paged pg; std::string err;
    if (!sys.Finalize(pg, pagesOff, err)) throw std::runtime_error("Gen8: " + err);
    return BuildRsc7Gen8Paged(pg, version);
}

// Gen8 Drawable Dictionary: 0x40-byte root at offset 0 (layout of
// fivefury ydd/writer.py): +0 VFT, +4 = 1, +8 pagesInfo, +0x18 = 1,
// +0x20 hashes (u32) / +0x28 count, +0x30 pointers to drawables / +0x38 count.
std::vector<uint8_t> BuildGen8DictionaryFile(const std::vector<Gen8DictEntry>& entriesIn, uint32_t version) {
    std::vector<const Gen8DictEntry*> ents;
    for (auto& e : entriesIn) ents.push_back(&e);
    std::stable_sort(ents.begin(), ents.end(), [](const Gen8DictEntry* a, const Gen8DictEntry* b) { return a->hash < b->hash; });
    const size_t n = ents.size();
    Writer sys(0x40);
    std::vector<size_t> roots;
    for (auto* e : ents) roots.push_back(WriteDrawable(sys, e->drawable, true));
    size_t pagesOff = sys.Alloc(0x10, 16);
    size_t hashesOff = n ? sys.Alloc(n * 4, 16) : 0;
    for (size_t i = 0; i < n; i++) sys.PackU32(hashesOff + i * 4, ents[i]->hash);
    size_t ptrsOff = n ? sys.Alloc(n * 8, 16) : 0;
    for (size_t i = 0; i < n; i++) sys.PackU64(ptrsOff + i * 8, Ptr(roots[i]));
    sys.PackU32(0x00, 0x40571578u);
    sys.PackU32(0x04, 1);
    sys.PackU64(0x08, Ptr(pagesOff));
    sys.PackU64(0x10, 0);
    sys.PackU64(0x18, 1);
    sys.PackU64(0x20, hashesOff ? Ptr(hashesOff) : 0);
    sys.PackU16(0x28, (uint16_t)n); sys.PackU16(0x2A, (uint16_t)n); sys.PackU32(0x2C, 0);
    sys.PackU64(0x30, ptrsOff ? Ptr(ptrsOff) : 0);
    sys.PackU16(0x38, (uint16_t)n); sys.PackU16(0x3A, (uint16_t)n); sys.PackU32(0x3C, 0);
    Writer::Paged pg; std::string err;
    if (!sys.Finalize(pg, pagesOff, err)) throw std::runtime_error("Gen8: " + err);
    return BuildRsc7Gen8Paged(pg, version);
}

// TODO (next step):
//   - Real shader parameters (vector4 + textures) -- see
//     write_shader_parameters_block in write_materials.py, already mapped,
//     it just needs to be connected here.
//   - Multiple LODs (Medium/Low/VeryLow), skeleton, lights.
//   - More than one UV channel (extend PackVertex/declaration dynamically
//     instead of the current fixed version).

} // namespace gtac::gen8
