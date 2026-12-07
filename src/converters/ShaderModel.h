// ShaderModel.h - GTAConverter
//
// STRUCTURAL converter for ShaderGroup/Shader/Model of the Drawable
// (ydr/xdr/cdr), ported from `cdr2ydr-master/main.cpp` (classes
// `grmShaderGroupGCM`, `grmShaderGCM`, `grmShaderParamGCM`, `atPgArray<T>`,
// `grmModelGCM`).
//
// VALIDATED end-to-end against the real `w_ar_carbinerifle.xdr`, following the
// complete pointer chain from the root header of the Drawable:
//   Drawable.ShaderGroupPtr -> grmShaderGroupGCM
//     .TexturesPtr  -> valid (0x50001640, inside Physical)
//     .Shaders (atPgArray, Count=1) -> grmShaderGCM
//       .ParamsPtr (ParamsCount=16) -> the 16 parameter pointers
//       ALL RESOLVE to valid addresses. Pattern found that
//       confirms the layout: the type=1 parameters (vector4, not texture)
//       have their data pointers spaced EXACTLY 16 bytes apart from
//       one another (0xcb0, 0xcc0, 0xcd0, ...) -- the exact size of a
//       Vector4 (4 floats), consistent with an array of shader constants
//       packed right after the parameter table.
//   Drawable.AllModelsPtr -> atPgArray<grmModelGCM> (Count=1) -> grmModelGCM
//     .Geometries (atPgArray, Count=1) -> pointer to grmGeometryGCM (valid)
// The whole pointer chain resolves correctly at every level.
#pragma once
#include <cstdint>
#include <vector>
#include "../PgBase.h"

namespace gtac {

// generic atPgArray<T>: array of POINTERS to T (not an inline array of T).
// 8 bytes: pgPtr Array(4) + Count(2) + Size(2).
struct PgArrayHeader {
    uint32_t ArrayPtr;
    uint16_t Count;
    uint16_t Size;
    static constexpr size_t SIZE = 8;
};
PgArrayHeader ReadPgArrayHeader(const PgBase& pg, const uint8_t* p);
void WritePgArrayHeader(const PgBase& pg, uint8_t* p, const PgArrayHeader& a, bool outBE);

// grmShaderParamGCM (8 bytes)
struct ShaderParam {
    uint8_t  Type;         // 0=texture, 1=vector4 (see validation above)
    uint8_t  GpuRegister;
    uint16_t Unk0;
    uint32_t DataPtr;
    static constexpr size_t SIZE = 8;
};
ShaderParam ReadShaderParam(const PgBase& pg, const uint8_t* p);
void WriteShaderParam(const PgBase& pg, uint8_t* p, const ShaderParam& s, bool outBE);

// grmShaderGCM (32 bytes)
struct Shader {
    uint32_t ParamsPtr;
    uint32_t Hash;
    uint8_t  ParamsCount;
    uint8_t  Unk0, Unk1, Unk2;
    uint16_t SizeBlock;
    uint16_t SizeFull;
    uint32_t Hash2;
    uint16_t Unk4, Unk5;
    uint32_t Unk6;
    uint32_t Unk7;
    static constexpr size_t SIZE = 32;
};
Shader ReadShader(const PgBase& pg, const uint8_t* p);
void WriteShader(const PgBase& pg, uint8_t* p, const Shader& s, bool outBE);

// grmShaderGroupGCM (16 bytes)
struct ShaderGroup {
    uint32_t VTable;
    uint32_t TexturesPtr;      // pgPtr<atPgArray<grcTextureGCM>>
    PgArrayHeader Shaders;     // atPgArray<grmShaderGCM>
    static constexpr size_t SIZE = 16;
};
ShaderGroup ReadShaderGroup(const PgBase& pg, const uint8_t* p);
void WriteShaderGroup(const PgBase& pg, uint8_t* p, const ShaderGroup& s, bool outBE);

// grmModelGCM (20 bytes) -- ONLY the header; Geometries.Array points to an
// array of pointers to grmGeometryGCM, which is not converted yet (see
// TODO in ShaderModel.cpp: that requires grmGeometryGCM/grmSpuGeometry,
// the vertex/index buffer, GPU-specific format).
struct Model {
    uint32_t VT;
    PgArrayHeader Geometries;  // atPgArray<grmGeometryGCM>
    uint32_t GeoAABBPtr;       // pgPtr<grmMinMax>
    uint32_t ShadersMapPtr;    // pgPtr<uint16>
    static constexpr size_t SIZE = 20;
};
Model ReadModel(const PgBase& pg, const uint8_t* p);
void WriteModel(const PgBase& pg, uint8_t* p, const Model& m, bool outBE);

// Walks the WHOLE chain (ShaderGroup + its Shaders + its Params, and
// AllModels + Lods[0..2] + their Models) and converts the endianness of each
// struct in-place, inside Physical (the pointers themselves are NOT moved,
// they are only rewritten with the new endianness -- same as in Bound/Drawable).
// Returns false if some pointer in the chain does not resolve (it stops
// there, it does not blow up the rest of the conversion).
bool ConvertShaderGroupChainInPlace(std::vector<uint8_t>& physical,
    std::vector<uint8_t>& virtual_, uint32_t shaderGroupPtr,
    bool sourceBE, bool targetBE);

bool ConvertModelArrayChainInPlace(std::vector<uint8_t>& physical,
    std::vector<uint8_t>& virtual_, uint32_t pgArrayPtr,
    bool sourceBE, bool targetBE);

} // namespace gtac
