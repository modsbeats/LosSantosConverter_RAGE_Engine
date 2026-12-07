// ShaderModel.cpp - GTAConverter
#include "ShaderModel.h"

namespace gtac {

// ---- PgArrayHeader -----------------------------------------------------
PgArrayHeader ReadPgArrayHeader(const PgBase& pg, const uint8_t* p) {
    PgArrayHeader a{};
    a.ArrayPtr = pg.ReadU32(p + 0);
    a.Count    = pg.ReadU16(p + 4);
    a.Size     = pg.ReadU16(p + 6);
    return a;
}
void WritePgArrayHeader(const PgBase& pg, uint8_t* p, const PgArrayHeader& a, bool outBE) {
    pg.WriteU32(p + 0, a.ArrayPtr, outBE);
    pg.WriteU16(p + 4, a.Count, outBE);
    pg.WriteU16(p + 6, a.Size, outBE);
}

// ---- ShaderParam ---------------------------------------------------------
ShaderParam ReadShaderParam(const PgBase& pg, const uint8_t* p) {
    ShaderParam s{};
    s.Type        = pg.ReadU8(p + 0);
    s.GpuRegister = pg.ReadU8(p + 1);
    s.Unk0        = pg.ReadU16(p + 2);
    s.DataPtr     = pg.ReadU32(p + 4);
    return s;
}
void WriteShaderParam(const PgBase& pg, uint8_t* p, const ShaderParam& s, bool outBE) {
    pg.WriteU8 (p + 0, s.Type);
    pg.WriteU8 (p + 1, s.GpuRegister);
    pg.WriteU16(p + 2, s.Unk0, outBE);
    pg.WriteU32(p + 4, s.DataPtr, outBE);
}

// ---- Shader --------------------------------------------------------------
Shader ReadShader(const PgBase& pg, const uint8_t* p) {
    Shader s{};
    s.ParamsPtr   = pg.ReadU32(p + 0);
    s.Hash        = pg.ReadU32(p + 4);
    s.ParamsCount = pg.ReadU8(p + 8);
    s.Unk0        = pg.ReadU8(p + 9);
    s.Unk1        = pg.ReadU8(p + 10);
    s.Unk2        = pg.ReadU8(p + 11);
    s.SizeBlock   = pg.ReadU16(p + 12);
    s.SizeFull    = pg.ReadU16(p + 14);
    s.Hash2       = pg.ReadU32(p + 16);
    s.Unk4        = pg.ReadU16(p + 20);
    s.Unk5        = pg.ReadU16(p + 22);
    s.Unk6        = pg.ReadU32(p + 24);
    s.Unk7        = pg.ReadU32(p + 28);
    return s;
}
void WriteShader(const PgBase& pg, uint8_t* p, const Shader& s, bool outBE) {
    pg.WriteU32(p + 0, s.ParamsPtr, outBE);
    pg.WriteU32(p + 4, s.Hash, outBE);
    pg.WriteU8 (p + 8, s.ParamsCount);
    pg.WriteU8 (p + 9, s.Unk0);
    pg.WriteU8 (p + 10, s.Unk1);
    pg.WriteU8 (p + 11, s.Unk2);
    pg.WriteU16(p + 12, s.SizeBlock, outBE);
    pg.WriteU16(p + 14, s.SizeFull, outBE);
    pg.WriteU32(p + 16, s.Hash2, outBE);
    pg.WriteU16(p + 20, s.Unk4, outBE);
    pg.WriteU16(p + 22, s.Unk5, outBE);
    pg.WriteU32(p + 24, s.Unk6, outBE);
    pg.WriteU32(p + 28, s.Unk7, outBE);
}

// ---- ShaderGroup ---------------------------------------------------------
ShaderGroup ReadShaderGroup(const PgBase& pg, const uint8_t* p) {
    ShaderGroup g{};
    g.VTable      = pg.ReadRaw32(p + 0); // tag, no swap
    g.TexturesPtr = pg.ReadU32(p + 4);
    g.Shaders     = ReadPgArrayHeader(pg, p + 8);
    return g;
}
void WriteShaderGroup(const PgBase& pg, uint8_t* p, const ShaderGroup& g, bool outBE) {
    pg.WriteRaw32(p + 0, g.VTable); // tag, no swap
    pg.WriteU32(p + 4, g.TexturesPtr, outBE);
    WritePgArrayHeader(pg, p + 8, g.Shaders, outBE);
}

// ---- Model -----------------------------------------------------------
Model ReadModel(const PgBase& pg, const uint8_t* p) {
    Model m{};
    m.VT             = pg.ReadRaw32(p + 0); // tag, no swap
    m.Geometries     = ReadPgArrayHeader(pg, p + 4);
    m.GeoAABBPtr     = pg.ReadU32(p + 12);
    m.ShadersMapPtr  = pg.ReadU32(p + 16);
    return m;
}
void WriteModel(const PgBase& pg, uint8_t* p, const Model& m, bool outBE) {
    pg.WriteRaw32(p + 0, m.VT); // tag, no swap
    WritePgArrayHeader(pg, p + 4, m.Geometries, outBE);
    pg.WriteU32(p + 12, m.GeoAABBPtr, outBE);
    pg.WriteU32(p + 16, m.ShadersMapPtr, outBE);
}

// ---- Complete chains ---------------------------------------------------

bool ConvertShaderGroupChainInPlace(std::vector<uint8_t>& physical,
    std::vector<uint8_t>& virtual_, uint32_t shaderGroupPtr,
    bool sourceBE, bool targetBE) {

    Platform srcPlat = sourceBE ? Platform::Xenon : Platform::PC;
    Platform dstPlat = targetBE ? Platform::Xenon : Platform::PC;
    PgBase pgIn(physical, virtual_, srcPlat);

    uint8_t* sgPtr = pgIn.Resolve(shaderGroupPtr);
    if (!sgPtr) return false;
    ShaderGroup sg = ReadShaderGroup(pgIn, sgPtr);

    // We first read EVERYTHING needed with the source endianness before
    // starting to write anything -- if we wrote the group first,
    // pgIn could no longer re-read the rest (the bytes would already have changed
    // endianness halfway through).
    std::vector<std::pair<uint8_t*, Shader>> shaders;
    std::vector<std::pair<uint8_t*, std::vector<std::pair<uint8_t*, ShaderParam>>>> shaderParams;

    if (sg.Shaders.ArrayPtr != 0 && sg.Shaders.Count < 64) {
        uint8_t* arr = pgIn.Resolve(sg.Shaders.ArrayPtr);
        if (arr) {
            for (uint16_t i = 0; i < sg.Shaders.Count; i++) {
                uint32_t shaderPtr = pgIn.ReadU32(arr + i * 4);
                uint8_t* sPtr = pgIn.Resolve(shaderPtr);
                if (!sPtr) continue;
                Shader sh = ReadShader(pgIn, sPtr);
                shaders.push_back({ sPtr, sh });

                std::vector<std::pair<uint8_t*, ShaderParam>> params;
                if (sh.ParamsPtr != 0 && sh.ParamsCount < 64) {
                    uint8_t* pArr = pgIn.Resolve(sh.ParamsPtr);
                    if (pArr) {
                        for (uint8_t j = 0; j < sh.ParamsCount; j++) {
                            uint8_t* pp = pArr + j * ShaderParam::SIZE;
                            params.push_back({ pp, ReadShaderParam(pgIn, pp) });
                        }
                    }
                }
                shaderParams.push_back({ sPtr, params });
            }
        }
    }

    // Now yes, we write everything with the target endianness.
    PgBase pgOut(physical, virtual_, dstPlat);
    for (auto& [sPtr, sh] : shaders) WriteShader(pgOut, sPtr, sh, targetBE);
    for (auto& [sPtr, params] : shaderParams)
        for (auto& [pp, param] : params) WriteShaderParam(pgOut, pp, param, targetBE);
    WriteShaderGroup(pgOut, sgPtr, sg, targetBE);

    // IMPORTANT: the "Array" table of the atPgArray (Shaders.ArrayPtr) is an
    // array of POINTERS (pgPtr<grmShaderGCM>), not of inline structs -- those
    // pointers are also encoded in the source endianness and must be
    // rewritten (the VALUE does not change, only its byte representation).
    if (sg.Shaders.ArrayPtr != 0 && sg.Shaders.Count < 64) {
        uint8_t* arr = pgIn.Resolve(sg.Shaders.ArrayPtr); // the offset did not change
        if (arr) {
            for (uint16_t i = 0; i < sg.Shaders.Count; i++) {
                uint32_t ptrValue = pgIn.ReadU32(arr + i * 4);
                pgOut.WriteU32(arr + i * 4, ptrValue, targetBE);
            }
        }
    }

    return true;
}

bool ConvertModelArrayChainInPlace(std::vector<uint8_t>& physical,
    std::vector<uint8_t>& virtual_, uint32_t pgArrayPtr,
    bool sourceBE, bool targetBE) {

    if (pgArrayPtr == 0) return false;
    Platform srcPlat = sourceBE ? Platform::Xenon : Platform::PC;
    Platform dstPlat = targetBE ? Platform::Xenon : Platform::PC;
    PgBase pgIn(physical, virtual_, srcPlat);

    uint8_t* arrHdrPtr = pgIn.Resolve(pgArrayPtr);
    if (!arrHdrPtr) return false;
    PgArrayHeader arr = ReadPgArrayHeader(pgIn, arrHdrPtr);
    if (arr.Count == 0 || arr.Count >= 256) return true; // empty, nothing to do

    uint8_t* modelPtrArr = pgIn.Resolve(arr.ArrayPtr);
    if (!modelPtrArr) return false;

    std::vector<std::pair<uint8_t*, Model>> models;
    for (uint16_t i = 0; i < arr.Count; i++) {
        uint32_t modelPtr = pgIn.ReadU32(modelPtrArr + i * 4);
        uint8_t* mPtr = pgIn.Resolve(modelPtr);
        if (!mPtr) continue;
        models.push_back({ mPtr, ReadModel(pgIn, mPtr) });
        // NOTE: the Geometries.ArrayPtr of each model points to grmGeometryGCM,
        // which is not converted yet (see TODO below) -- it is left as-is
        // for now (its bytes will remain in the SOURCE endianness, which is
        // a pending problem, not a definitive decision).
    }

    PgBase pgOut(physical, virtual_, dstPlat);
    for (auto& [mPtr, m] : models) WriteModel(pgOut, mPtr, m, targetBE);
    WritePgArrayHeader(pgOut, arrHdrPtr, arr, targetBE);

    // Same as in ConvertShaderGroupChainInPlace: the table of pointers to
    // models also has to be rewritten (they are pgPtr<grmModelGCM>, not
    // inline structs).
    for (uint16_t i = 0; i < arr.Count; i++) {
        uint32_t ptrValue = pgIn.ReadU32(modelPtrArr + i * 4);
        pgOut.WriteU32(modelPtrArr + i * 4, ptrValue, targetBE);
    }

    return true;
}

// TODO (next step):
//   - grmGeometryGCM/grmSpuGeometry (Model.Geometries.ArrayPtr -> array of
//     pointers to grmGeometryGCM): this is the vertex/index buffer
//     in native GPU format. It is the hardest piece left in
//     Drawable -- see note in Drawable.cpp.
//   - grcTextureGCM (ShaderGroup.TexturesPtr -> atPgArray<grcTextureGCM>):
//     embedded texture structs; similar in difficulty to this (Shader/
//     Model), does not depend on the GPU, a good candidate for the next session.
//   - grmMinMax (Model.GeoAABBPtr): 2x Vector4, trivial once we get there.

} // namespace gtac
