// Drawable.cpp - GTAConverter
#include "Drawable.h"
#include <cstring>

namespace gtac {

static Vec4 ReadVec4(const PgBase& pg, const uint8_t* p) {
    Vec4 v;
    v.x = pg.ReadF32(p + 0);
    v.y = pg.ReadF32(p + 4);
    v.z = pg.ReadF32(p + 8);
    v.w = pg.ReadF32(p + 12);
    return v;
}
static void WriteVec4(const PgBase& pg, uint8_t* p, const Vec4& v, bool outBE) {
    pg.WriteF32(p + 0, v.x, outBE);
    pg.WriteF32(p + 4, v.y, outBE);
    pg.WriteF32(p + 8, v.z, outBE);
    pg.WriteF32(p + 12, v.w, outBE);
}

DrawableHeader ReadDrawableHeader(const PgBase& pg, const uint8_t* p) {
    DrawableHeader h{};
    h.VT              = pg.ReadRaw32(p + 0x00); // tag, no swap
    h.PagesInfosPtr   = pg.ReadU32(p + 0x04);
    h.ShaderGroupPtr  = pg.ReadU32(p + 0x08);
    h.SkeletonPtr     = pg.ReadU32(p + 0x0C);
    h.Center          = ReadVec4(pg, p + 0x10);
    h.BBMin           = ReadVec4(pg, p + 0x20);
    h.BBMax           = ReadVec4(pg, p + 0x30);
    h.AllModelsPtr    = pg.ReadU32(p + 0x40);
    h.LodPtr[0]       = pg.ReadU32(p + 0x44);
    h.LodPtr[1]       = pg.ReadU32(p + 0x48);
    h.LodPtr[2]       = pg.ReadU32(p + 0x4C);
    h.Unk0            = ReadVec4(pg, p + 0x50);
    h.Unk1            = pg.ReadU32(p + 0x60);
    h.Unk2            = pg.ReadU32(p + 0x64);
    h.Unk3            = pg.ReadU32(p + 0x68);
    h.Unk4            = pg.ReadU32(p + 0x6C);
    h.Unk5            = pg.ReadU32(p + 0x70);
    h.Unk6            = pg.ReadU32(p + 0x74);
    h.Unk7Ptr         = pg.ReadU32(p + 0x78);
    h.NamePtr         = pg.ReadU32(p + 0x7C);
    h.LightsAttrPtr   = pg.ReadU32(p + 0x80);
    h.LightsAttrCount = pg.ReadU16(p + 0x84);
    h.LightsAttrSize  = pg.ReadU16(p + 0x86);
    return h;
}

void WriteDrawableHeader(const PgBase& pg, uint8_t* p, const DrawableHeader& h, bool outBE) {
    pg.WriteRaw32(p + 0x00, h.VT); // tag, no swap
    pg.WriteU32(p + 0x04, h.PagesInfosPtr, outBE);
    pg.WriteU32(p + 0x08, h.ShaderGroupPtr, outBE);
    pg.WriteU32(p + 0x0C, h.SkeletonPtr, outBE);
    WriteVec4(pg, p + 0x10, h.Center, outBE);
    WriteVec4(pg, p + 0x20, h.BBMin, outBE);
    WriteVec4(pg, p + 0x30, h.BBMax, outBE);
    pg.WriteU32(p + 0x40, h.AllModelsPtr, outBE);
    pg.WriteU32(p + 0x44, h.LodPtr[0], outBE);
    pg.WriteU32(p + 0x48, h.LodPtr[1], outBE);
    pg.WriteU32(p + 0x4C, h.LodPtr[2], outBE);
    WriteVec4(pg, p + 0x50, h.Unk0, outBE);
    pg.WriteU32(p + 0x60, h.Unk1, outBE);
    pg.WriteU32(p + 0x64, h.Unk2, outBE);
    pg.WriteU32(p + 0x68, h.Unk3, outBE);
    pg.WriteU32(p + 0x6C, h.Unk4, outBE);
    pg.WriteU32(p + 0x70, h.Unk5, outBE);
    pg.WriteU32(p + 0x74, h.Unk6, outBE);
    pg.WriteU32(p + 0x78, h.Unk7Ptr, outBE);
    pg.WriteU32(p + 0x7C, h.NamePtr, outBE);
    pg.WriteU32(p + 0x80, h.LightsAttrPtr, outBE);
    pg.WriteU16(p + 0x84, h.LightsAttrCount, outBE);
    pg.WriteU16(p + 0x86, h.LightsAttrSize, outBE);
}

void ConvertDrawableHeaderInPlace(std::vector<uint8_t>& physical, size_t offset,
    bool sourceBE, bool targetBE) {
    if (offset + DrawableHeader::SIZE > physical.size()) return;

    std::vector<uint8_t> dummyVirtual;
    PgBase pgIn(physical, dummyVirtual, sourceBE ? Platform::Xenon : Platform::PC);
    DrawableHeader h = ReadDrawableHeader(pgIn, physical.data() + offset);

    PgBase pgOut(physical, dummyVirtual, targetBE ? Platform::Xenon : Platform::PC);
    WriteDrawableHeader(pgOut, physical.data() + offset, h, targetBE);
}

// TODO (next step, not included in this delivery -- in the order of what
// has to be solved first):
//   1. grmShaderGroupGCM (VTable, Textures ptr, atPgArray<grmShaderGCM>)
//      and grmShaderGCM (params, hash, SizeBlock/SizeFull) -- see
//      cdr2ydr main.cpp lines 662-705. This is the closest to Bounds
//      in difficulty (only scalar fields + arrays, nothing GPU-specific).
//   2. atPgArray<grmModelGCM> (the list of models hanging from
//      AllModelsPtr/LodPtr[]) and grmModelGCM itself (VTable, Geometries,
//      GeoAABB, pShadersMap) -- cdr2ydr lines 874-880.
//   3. grmGeometryGCM and grmSpuGeometry (cdr2ydr lines 775-851) -- THIS
//      is the hard piece: it contains the VERTEX/INDEX BUFFERS in the
//      native GPU format. cdr2ydr only solves this for PS3/RSX;
//      Xbox 360/Xenos uses a DIFFERENT convention (it is not in cdr2ydr,
//      it has to be looked up in another source, e.g. libertyv or
//      GTA-V-Console-Texture-Editor may have clues on the texture side
//      at least). Neither of the two is the same as the vertex layout that
//      PC/DirectX expects -- repacking is needed, not just byte
//      swapping.
//   4. The skeleton (SkeletonPtr) and the lights (LightsAttrPtr ->
//      CLightAttrPs3, cdr2ydr lines 892-928) are simpler CPU-side
//      structures, similar in difficulty to Bounds -- a good candidate
//      for the next session before getting into GPU geometry.

} // namespace gtac
