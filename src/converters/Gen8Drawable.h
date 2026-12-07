// Gen8Drawable.h - GTAConverter
//
// Writer of Gen8 structs, ported field by field from `fivefury`
// (real open-source Python package: write_drawable.py, write_models.py,
// write_geometry.py, write_buffers.py, write_materials.py Legacy branch).
//
// IMPORTANT CORRECTION (found while reading build_mesh_buffer_pack in
// write_buffers.py): in Gen8 (non-gen9), EVERYTHING -- including the raw
// vertex/index bytes -- lives in the "system" buffer (= our
// "Physical"/0x50000000 in the rest of the project). The "graphics" block
// (= our "Virtual"/0x60000000) is left EMPTY in this first
// version (only used for textures, which we do not cover yet). This is
// DIFFERENT from the 2013 format, where vertex/index data lives in Virtual.
//
// SCOPE: 1 model, N geometries with vertices already decoded to simple
// floats (uncompressed Position/Normal/Tangent, Color/BlendIndices
// as 4 raw bytes, UV as float2) -- it uses the "canonical" types that
// fivefury uses for new meshes (FLOAT3/FLOAT2/FLOAT4/COLOUR), not the
// compressed packing (RGBA8_SNORM/half-float) used by the game's
// original shaders -- simpler and enough for the file to
// load correctly, confirmed that the format is self-describing
// via VertexDeclaration. Shaders without texture parameters (only
// vector4) for now. No skeleton.
#pragma once
#include <cstdint>
#include <vector>
#include <string>
#include <memory>
#include "Gen8Resource.h"
#include "TexModel.h"

namespace gtac::gen8 {

struct BndNode;   // BoundsConv.h

namespace VFT {
    constexpr uint32_t Drawable      = 0x40571168u;
    constexpr uint32_t ShaderGroup   = 0x406117F0u;
    constexpr uint32_t Model         = 0x4060EA98u;
    constexpr uint32_t Geometry      = 0x40618798u;
    constexpr uint32_t VertexBuffer  = 0x4061B3F8u;
    constexpr uint32_t IndexBuffer   = 0x4061D158u;
    constexpr uint32_t Skeleton      = 0x40613CA0u; // SKELETON_VFT (fivefury resource_headers.py)
}

// VertexSemantic (real order of fivefury/ydr/defs.py -- determines the
// packing order, the fields are sorted by this numeric value).
enum class Semantic : uint32_t {
    Position = 0, BlendWeights = 1, BlendIndices = 2, Normal = 3,
    Colour0 = 4, Colour1 = 5, Texcoord0 = 6, Texcoord1 = 7, Texcoord2 = 8,
    Texcoord3 = 9, Tangent = 14,
};
// VertexComponentType (fivefury/ydr/defs.py)
enum class CompType : uint32_t {
    Float = 2, Float2 = 5, Float3 = 6, Float4 = 7, Colour = 9,
};

struct Vec3 { float x = 0, y = 0, z = 0; };

// A vertex already DECODED (not raw/compressed) -- position/normal in
// real floats, color/blendindices as 4 raw bytes (COLOUR format,
// direct copy), uv as floats, tangent as Vector4 (w = handedness
// sign, normally +-1).
struct Gen8Vertex {
    float px = 0, py = 0, pz = 0;
    float nx = 0, ny = 0, nz = 1;
    float tx = 1, ty = 0, tz = 0, tw = 1;
    // 4-byte fields in COLOUR format (direct copy of the bytes
    // in PC memory, see XenonToGen8.cpp).
    uint32_t colour0Raw = 0xFFFFFFFFu;  // Colour0 semantic
    uint32_t colour1Raw = 0xFFFFFFFFu;  // Colour1 semantic
    uint32_t weightsRaw = 0;            // BlendWeights semantic
    uint32_t indicesRaw = 0;            // BlendIndices semantic
    float uv[4][2] = {{0,0},{0,0},{0,0},{0,0}};
};

// A parameter can be a texture (name) or a vector4 (numeric value).
// See write_materials.py::build_parameter_entries -- data_type=0 for
// texture, data_type=count(=1 for a single float4) for numeric.
struct Gen8ShaderParam {
    std::string name;       // used to compute name_hash (jenkins) if !hasHash
    bool isTexture = false;
    std::string textureName; // only if isTexture=true
    float vec4[4] = {0, 0, 0, 0}; // only if isTexture=false (first vec4)
    // Reading real files: the file only stores the HASH of the name.
    bool hasHash = false;
    uint32_t hash = 0;
    uint8_t reg = 0;         // XML registerIndex (byte 1 of the entry, like the real files)
    // Numeric parameters with more than one vec4 (arrays/matrices): data_type
    // = number of vec4. extraVec4 stores the vec4s after the first one.
    std::vector<float> extraVec4;
};

struct Gen8Shader {
    uint32_t nameHash = 0;
    uint32_t fileHash = 0;
    uint8_t renderBucket = 0;
    std::vector<Gen8ShaderParam> params; // ver Gen8ShaderParam
};

// Jenkins one-at-a-time, same as the one used by RAGE for names/hashes
// (confirmed: it reproduces the real hash of "weapon_normal_spec_tnt" =
// 0x8676a645 against the original GTA V file).
uint32_t JenkinsHash(const std::string& s);

struct Gen8Geometry {
    // Channels present (determine the written VertexDeclaration).
    bool hasColour0 = true;
    bool hasColour1 = false;
    bool hasTangent = true;
    bool hasBlend = false;   // BlendWeights+BlendIndices (only with skeleton)
    uint8_t numUV = 1;       // 1..4
    std::vector<Gen8Vertex> vertices;
    std::vector<uint16_t> indices;
    uint32_t shaderIndex = 0;
    std::vector<uint16_t> boneIds; // reading: map of local bones (skinning)
};

struct Gen8Model {
    std::vector<Gen8Geometry> geometries;
    // Model+0x28 (Gen8) / +0x14 (2013) = SkeletonBinding: they are 4 independent
    // BYTES (not a u32): [0]=number of used bones, [1]=skinned mesh,
    // [2]=?, [3]=bone index. They are copied byte by byte. Verified:
    // rifle Xenon = 0F 01 00 00, vaultdoor Gen8 = 2E 01 00 00 (46 bones).
    // Model+0x2C (Gen8) / +0x18 (2013) = RenderMaskFlags: u16 (byte0 = mask, byte1 = flags; in 2013 they are 2 raw bytes, NO swap)
    // (low byte = render mask, high = flags), with platform endianness.
    uint8_t skeletonBinding[4] = {0, 0, 0, 0};
    uint16_t renderMaskFlags = 0x01FF;
};

// ---- Skeleton (crSkeletonData) -------------------------------------------
// Layout Gen8: ver fivefury/ydr/write_skeleton.py y CodeWalker Drawable.cs
// (Skeleton 112 bytes, Bone 80 bytes, SkeletonBoneTag 16 bytes).
struct Gen8Bone {
    float rotation[4] = {0, 0, 0, 1};   // quaternion x,y,z,w
    float translation[3] = {0, 0, 0};
    uint32_t unknown1C = 0;
    float scale[3] = {1, 1, 1};
    float unknown2C = 1.0f;
    int16_t nextSibling = -1;
    int16_t parent = -1;
    uint32_t unknown34 = 0;
    std::string name;
    uint16_t flags = 0;
    int16_t index = 0;
    uint16_t tag = 0;
};
struct Gen8BoneTag { uint32_t tag = 0, index = 0; int32_t next = -1; }; // next: index into tagEntries or -1
struct Gen8Skeleton {
    std::vector<Gen8Bone> bones;
    std::vector<float> transformations;     // 16 floats per bone
    std::vector<float> transformationsInv;  // 16 floats per bone
    std::vector<int16_t> parentIndices;     // bones.size()
    std::vector<int16_t> childIndices;
    uint32_t flags1C = 0;
    uint32_t hash50 = 0, hash54 = 0, hash58 = 0;
    uint16_t unknown5C = 1, unknown62 = 0;
    uint32_t unknown64 = 0;
    // Bone-tags table (hash with chains). Empty if the skeleton does not use it.
    uint16_t tagCapacity = 0, tagCount = 0;
    std::vector<int32_t> tagHeads;          // tagCapacity entries; -1 = empty
    std::vector<Gen8BoneTag> tagEntries;
};

struct Gen8Drawable {
    std::string name;          // informational only (reading)
    bool hadSkeleton = false;  // reading: the file had a skeleton
    Gen8Skeleton skeleton;     // valid if hadSkeleton
    float lodDistance[4] = {9998.0f, 9998.0f, 9998.0f, 9998.0f}; // high, med, low, vlow
    uint32_t renderMask[4] = {1, 0, 0, 0};                        // per LOD (Drawable +0x80..)
    Vec3 bboxMin{}, bboxMax{}; // center/radius are computed automatically (compute_bounds)
    std::vector<Gen8Shader> shaders;
    std::vector<Gen8Model> modelsHigh, modelsMed, modelsLow, modelsVLow;
    std::vector<Gen8Texture> textures;       // EMBEDDED texture dictionary (ShaderGroup)
    std::shared_ptr<BndNode> bound;           // Drawable's Bound (composite/box/...)
    std::vector<std::vector<uint8_t>> lights; // CLightAttr, 0xA8 bytes c/u en layout Gen8 (LE)
    bool noShaderGroup = false;               // child fragment: no ShaderGroup of its own (null pointer)
};

// Writes the base of a FragDrawable (root 0x150) into a foreign writer; returns the offset of the root.
size_t WriteGen8FragDrawable(Gen8Writer& w, const Gen8Drawable& d, size_t* skelOut);

std::vector<uint8_t> BuildGen8DrawableFile(const Gen8Drawable& d, uint32_t version = 0xa5);

} // namespace gtac::gen8
