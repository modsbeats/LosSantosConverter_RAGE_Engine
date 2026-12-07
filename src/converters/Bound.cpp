// Bound.cpp - GTAConverter
#include "Bound.h"
#include <cstring>

namespace gtac {

static Vec3 ReadVec3(const PgBase& pg, const uint8_t* p) {
    Vec3 v;
    v.x = pg.ReadF32(p + 0);
    v.y = pg.ReadF32(p + 4);
    v.z = pg.ReadF32(p + 8);
    return v;
}
static void WriteVec3(const PgBase& pg, uint8_t* p, const Vec3& v, bool outBE) {
    pg.WriteF32(p + 0, v.x, outBE);
    pg.WriteF32(p + 4, v.y, outBE);
    pg.WriteF32(p + 8, v.z, outBE);
}

BoundHeader ReadBoundHeader(const PgBase& pg, const uint8_t* p) {
    BoundHeader h{};
    h.Type              = (BoundsType)pg.ReadU8(p + 0x00);
    h.Unknown_01h       = pg.ReadU8(p + 0x01);
    h.Unknown_02h       = pg.ReadU16(p + 0x02);
    h.SphereRadius      = pg.ReadF32(p + 0x04);
    h.Unknown_08h       = pg.ReadU32(p + 0x08);
    h.Unknown_0Ch       = pg.ReadU32(p + 0x0C);
    h.BoxMax            = ReadVec3(pg, p + 0x10);
    h.Margin            = pg.ReadF32(p + 0x1C);
    h.BoxMin            = ReadVec3(pg, p + 0x20);
    h.Unknown_2Ch       = pg.ReadU32(p + 0x2C);
    h.BoxCenter         = ReadVec3(pg, p + 0x30);
    h.MaterialIndex     = pg.ReadU8(p + 0x3C);
    h.ProceduralId      = pg.ReadU8(p + 0x3D);
    h.RoomId_PedDensity = pg.ReadU8(p + 0x3E);
    h.UnkFlags          = pg.ReadU8(p + 0x3F);
    h.SphereCenter      = ReadVec3(pg, p + 0x40);
    h.PolyFlags         = pg.ReadU8(p + 0x4C);
    h.MaterialColorIndex= pg.ReadU8(p + 0x4D);
    h.Unknown_4Eh       = pg.ReadU16(p + 0x4E);
    h.Unknown_50h       = ReadVec3(pg, p + 0x50);
    h.Volume            = pg.ReadF32(p + 0x5C);
    return h;
}

void WriteBoundHeader(const PgBase& pg, uint8_t* p, const BoundHeader& h, bool outBE) {
    pg.WriteU8 (p + 0x00, (uint8_t)h.Type);
    pg.WriteU8 (p + 0x01, h.Unknown_01h);
    pg.WriteU16(p + 0x02, h.Unknown_02h, outBE);
    pg.WriteF32(p + 0x04, h.SphereRadius, outBE);
    pg.WriteU32(p + 0x08, h.Unknown_08h, outBE);
    pg.WriteU32(p + 0x0C, h.Unknown_0Ch, outBE);
    WriteVec3(pg, p + 0x10, h.BoxMax, outBE);
    pg.WriteF32(p + 0x1C, h.Margin, outBE);
    WriteVec3(pg, p + 0x20, h.BoxMin, outBE);
    pg.WriteU32(p + 0x2C, h.Unknown_2Ch, outBE);
    WriteVec3(pg, p + 0x30, h.BoxCenter, outBE);
    pg.WriteU8 (p + 0x3C, h.MaterialIndex);
    pg.WriteU8 (p + 0x3D, h.ProceduralId);
    pg.WriteU8 (p + 0x3E, h.RoomId_PedDensity);
    pg.WriteU8 (p + 0x3F, h.UnkFlags);
    WriteVec3(pg, p + 0x40, h.SphereCenter, outBE);
    pg.WriteU8 (p + 0x4C, h.PolyFlags);
    pg.WriteU8 (p + 0x4D, h.MaterialColorIndex);
    pg.WriteU16(p + 0x4E, h.Unknown_4Eh, outBE);
    WriteVec3(pg, p + 0x50, h.Unknown_50h, outBE);
    pg.WriteF32(p + 0x5C, h.Volume, outBE);
}

void ConvertBoundHeaderInPlace(std::vector<uint8_t>& physical, size_t offset,
    bool sourceBE, bool targetBE) {
    if (offset + BoundHeader::SIZE > physical.size()) return;

    std::vector<uint8_t> dummyVirtual; // the Bound header does not use pointers to Virtual
    PgBase pgIn(physical, dummyVirtual, sourceBE ? Platform::Xenon : Platform::PC);
    BoundHeader h = ReadBoundHeader(pgIn, physical.data() + offset);

    PgBase pgOut(physical, dummyVirtual, targetBE ? Platform::Xenon : Platform::PC);
    WriteBoundHeader(pgOut, physical.data() + offset, h, targetBE);
}

// TODO (next step, not included in this delivery):
//   - BoundGeometry: vertex list (pgPtr to Virtual), list of
//     polygons/triangles (pgPtr to Physical), material table.
//     See Bounds.cs lines ~934-1230 (class BoundGeometry, Read/Write).
//   - BoundBVH: additional bounding-volume-hierarchy tree over
//     BoundGeometry. See Bounds.cs lines ~2508-2600 (class BoundBVH).
//   - BoundComposite: array of pointers to child Bounds + transformation
//     matrices (Transform/TransformInv) + per-child flags. See
//     Bounds.cs lines ~2822-3040 (class BoundComposite). This is the most
//     common type for prop .ybn files (such as v_apart_midspaz.xbn, which is
//     Type=Geometry in its first Bound but probably is part of
//     a larger list).
//   All of these start from PgBase::Resolve() already implemented above.

} // namespace gtac
