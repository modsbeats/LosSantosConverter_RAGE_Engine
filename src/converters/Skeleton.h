// Skeleton.h - GTAConverter
//
// crSkeletonData 2013 (32-bit pointers), layout VERIFIED against the
// real skeleton of w_ar_carbinerifle.xdr (15 bones) and against
// CodeWalker Drawable.cs (classes Skeleton / SkeletonBonesBlock / Bone /
// SkeletonBoneTag, with the "ulong" pointers reduced to 32 bits):
//
//   Skeleton (0x40 bytes)
//     +0x00 VT(raw)  +0x04 u32(1)  +0x08 BoneTagsPtr  +0x0C u16 cap, u16 count
//     +0x10 u32 flags  +0x14 BonesPtr  +0x18 TransformationsInvertedPtr
//     +0x1C TransformationsPtr  +0x20 ParentIndicesPtr  +0x24 ChildIndicesPtr
//     +0x28 u32(0)  +0x2C/+0x30/+0x34 u32 hashes  +0x38 u16(1)
//     +0x3A u16 BonesCount  +0x3C u16 ChildIndicesCount  +0x3E u16
//   BonesPtr points AFTER a 16-byte header (u32 count + 12 zeros).
//   Bone (0x40 bytes): +0x00 rot f32x4, +0x10 trans f32x3, +0x1C u32,
//     +0x20 scale f32x3, +0x2C f32, +0x30 i16 sibling, +0x32 i16 parent,
//     +0x34 NamePtr, +0x38 u16 flags, +0x3A i16 index, +0x3C u16 tag,
//     +0x3E i16 index2.
//   BoneTags: array of `capacity` pointers to SkeletonBoneTag (16 bytes:
//     u32 tag, u32 index, u32 nextPtr, u32 0), chained by nextPtr.
//   Matrices (Transformations/Inverted): BonesCount * 16 f32.
//   ParentIndices: BonesCount * u16.  ChildIndices: ChildIndicesCount * u16.
//   Bone names are ASCII strings (they are not touched).
//
// NOTE: a previous version of this converter read the pointers from
// wrong offsets (+0x0C..+0x28) and overwrote the memory of other
// structures (e.g. the VertexDeclaration). Fixed.
#pragma once
#include <cstdint>
#include <vector>
#include "../PgBase.h"

namespace gtac {

struct SkeletonHeader {
    uint32_t VT;
    uint32_t Unknown_04h;
    uint32_t BoneTagsPointer;   // +0x08
    uint16_t BoneTagsCapacity;  // +0x0C
    uint16_t BoneTagsCount;     // +0x0E
    uint32_t Flags_10h;         // +0x10
    uint32_t BonesPointer;                    // +0x14
    uint32_t TransformationsInvertedPointer;  // +0x18
    uint32_t TransformationsPointer;          // +0x1C
    uint32_t ParentIndicesPointer;            // +0x20
    uint32_t ChildIndicesPointer;             // +0x24
    uint32_t Unknown_28h;
    uint32_t Hash_2Ch, Hash_30h, Hash_34h;
    uint16_t Unknown_38h;
    uint16_t BonesCount;         // +0x3A
    uint16_t ChildIndicesCount;  // +0x3C
    uint16_t Unknown_3Eh;
    static constexpr size_t SIZE = 0x40;
};

SkeletonHeader ReadSkeletonHeader(const PgBase& pg, const uint8_t* p);
void WriteSkeletonHeader(const PgBase& pg, uint8_t* p, const SkeletonHeader& h, bool outBE);

struct SkeletonConvertStats {
    bool ok = false;
    int bones = 0, tags = 0, skippedOverlaps = 0;
};

// Converts header, bone block, matrices, indices and tag table.
// Each byte is modified at most once (if two structures overlap
// the second one is skipped and counted in skippedOverlaps, it is never corrupted).
bool ConvertSkeletonInPlace(std::vector<uint8_t>& physical, std::vector<uint8_t>& virtual_,
    uint32_t skeletonPtr, bool sourceBE, bool targetBE, SkeletonConvertStats* stats = nullptr);

} // namespace gtac
