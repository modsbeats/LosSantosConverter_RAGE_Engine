// Bound.h - GTAConverter
//
// STRUCTURAL converter (not just container) for the common header of
// Bounds (ybn/xbn/cbn), ported and VALIDATED against
// CodeWalker.Core/GameFiles/Resources/Bounds.cs (base class "Bounds",
// BlockLength=112... see note below) and verified with REAL data:
//
//   - It was checked against v_apart_midspaz.xbn (Xenon, real, already
//     decompressed and validated byte by byte in Phase 1 of this
//     project) that the 96-byte layout below, read from
//     offset 0 of the Physical block, gives: Type=4 (Geometry, valid
//     value), Unknown_3Ch=1 (matches EXACTLY the default
//     documented in CodeWalker), and above all: BoxCenter computed
//     independently as (BoxMin+BoxMax)/2 gives (2.2985, -5.4710,
//     1.2715) -- EXACTLY equal to the BoxCenter read from the file on
//     all 3 axes. That exact match in a value derivable from
//     two other independent fields is the proof that the offset
//     layout is correct.
//
//   - IMPORTANT: the 16-byte root header documented by CodeWalker
//     (FileVFT/FileUnknown/FilePagesInfoPointer, from ResourceFileBase)
//     is NOT present at the start of the Physical block of a real .ybn/.xbn/
//     .cbn -- the first byte of Physical IS already the "Type" field.
//     That is, BlockLength=112 in CodeWalker counts that prefix at the
//     C# object level, but in the file itself the struct that really
//     has to be read/written is 96 bytes (0x60).
//
// Covers: the fields common to ALL Bound types (Sphere, Capsule,
// Box, Geometry, GeometryBVH, Composite, Disc, Cylinder, Cloth). For
// Sphere/Capsule/Box (which carry no additional geometry) this leaves the
// resource 100% converted. For Geometry/GeometryBVH/Composite the additional
// data still has to be ported (polygons, vertices, BVH tree, list of
// children) -- see TODO at the end of Bound.cpp.
#pragma once
#include <cstdint>
#include "../PgBase.h"

namespace gtac {

enum class BoundsType : uint8_t {
    Sphere = 0,
    Capsule = 1,
    Box = 3,
    Geometry = 4,
    GeometryBVH = 8,
    Composite = 10,
    Disc = 12,
    Cylinder = 13,
    Cloth = 15,
};

struct Vec3 { float x, y, z; };

struct BoundHeader {
    BoundsType Type;
    uint8_t  Unknown_01h;
    uint16_t Unknown_02h;
    float    SphereRadius;
    uint32_t Unknown_08h;
    uint32_t Unknown_0Ch;
    Vec3     BoxMax;
    float    Margin;
    Vec3     BoxMin;
    uint32_t Unknown_2Ch;   // =1 normally (2 only seen in .yft)
    Vec3     BoxCenter;
    uint8_t  MaterialIndex;
    uint8_t  ProceduralId;
    uint8_t  RoomId_PedDensity;
    uint8_t  UnkFlags;
    Vec3     SphereCenter;
    uint8_t  PolyFlags;
    uint8_t  MaterialColorIndex;
    uint16_t Unknown_4Eh;
    Vec3     Unknown_50h;
    float    Volume;

    static constexpr size_t SIZE = 0x60; // 96 bytes
};

// Reads a BoundHeader from "p" (96 bytes), interpreting the fields in the
// native endianness of the source platform (pg.IsBE).
BoundHeader ReadBoundHeader(const PgBase& pg, const uint8_t* p);

// Writes a BoundHeader to "p" (96 bytes must already be reserved),
// encoding the fields in the native endianness of "outBE".
void WriteBoundHeader(const PgBase& pg, uint8_t* p, const BoundHeader& h, bool outBE);

// Converts in-place the header of a Bound inside a Physical buffer
// that is already in SOURCE endianness, leaving it in TARGET endianness.
// (reads with pg.IsBE=source, writes with outBE=target; both passed
// explicitly because source and target can be any combination
// of the 3 platforms).
void ConvertBoundHeaderInPlace(std::vector<uint8_t>& physical, size_t offset,
    bool sourceBE, bool targetBE);

} // namespace gtac
