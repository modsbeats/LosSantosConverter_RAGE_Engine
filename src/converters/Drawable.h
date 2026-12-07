// Drawable.h - GTAConverter
//
// STRUCTURAL converter for the root Drawable header (ydr/xdr/cdr),
// ported from `cdr2ydr-master/main.cpp` (classes `pgBasePs3`,
// `rmcDrawableGCM`) -- THIS is the correct reference for consoles,
// preferred over CodeWalker.Core/Drawable.cs because cdr2ydr already proves
// in practice this exact conversion (Cell/PS3 -> PC) and uses 32-bit
// pointers (confirmed: `pgBasePs3::pPagesInfos` is a 4-byte `pgPtr<uint8>`,
// NOT 8 like CodeWalker's `ulong` model -- see finding of the
// previous session about Bounds).
//
// VALIDATED against real data: this header was read from offset 0 of the
// Physical block of `w_ar_carbinerifle.xdr` (Xenon, real, already validated
// byte by byte in Phase 1). Result:
//   - FIVE independent pointers (pPagesInfos, pShaderGroup, pSkeleton,
//     pAllModels, Name) ALL fell in the valid range 0x50000000-
//     0x5FFFFFFF (Physical block) at the same time -- statistically
//     impossible by chance with wrong offsets.
//   - BBMin=(-0.341,-0.032,-0.129) BBMax=(0.398,0.031,0.094) meters:
//     Max > Min on all 3 axes, and the size (a few tens of cm) is
//     exactly what is expected for a carbine rifle.
//
// IMPORTANT (same pattern as pgBasePs3 in Bounds.h): the common prefix
// is not 16 bytes (FileVFT+FileUnknown+FilePagesInfoPointer of 8 bytes,
// CodeWalker/64-bit model) but 8 bytes (vt:uint32 + pPagesInfos:
// 32-bit pgPtr).
#pragma once
#include <cstdint>
#include "../PgBase.h"

namespace gtac {

struct Vec4 { float x, y, z, w; };

struct DrawableHeader {
    uint32_t VT;              // 0x00 -- vtable placeholder, preserved as-is
    uint32_t PagesInfosPtr;   // 0x04 -- pgPtr
    uint32_t ShaderGroupPtr;  // 0x08 -- pgPtr a grmShaderGroupGCM
    uint32_t SkeletonPtr;     // 0x0C -- pgPtr
    Vec4     Center;          // 0x10
    Vec4     BBMin;           // 0x20
    Vec4     BBMax;           // 0x30
    uint32_t AllModelsPtr;    // 0x40 -- pgPtr a atPgArray<grmModelGCM>
    uint32_t LodPtr[3];       // 0x44,0x48,0x4C -- high/low/vlow
    Vec4     Unk0;            // 0x50
    uint32_t Unk1, Unk2, Unk3, Unk4, Unk5, Unk6; // 0x60-0x77
    uint32_t Unk7Ptr;         // 0x78
    uint32_t NamePtr;         // 0x7C -- pgPtr<const char>
    uint32_t LightsAttrPtr;   // 0x80 -- atArray: pgPtr
    uint16_t LightsAttrCount; // 0x84
    uint16_t LightsAttrSize;  // 0x86

    static constexpr size_t SIZE = 0x88; // 136 bytes
};

DrawableHeader ReadDrawableHeader(const PgBase& pg, const uint8_t* p);
void WriteDrawableHeader(const PgBase& pg, uint8_t* p, const DrawableHeader& h, bool outBE);

// Converts in-place the root header (136 bytes) inside Physical.
// SCOPE NOTE: this covers only the root header of the Drawable (bounding
// box/sphere, and the pointers to ShaderGroup/Skeleton/Models/Lods/Name).
// The pointers themselves (ShaderGroupPtr, AllModelsPtr, etc.) are NOT touched --
// they keep pointing to the SAME offset inside Physical/Virtual, which is
// correct because the platform conversion does not relocate the bytes, it only
// changes their endianness in-place. What is STILL MISSING (not included in
// this delivery) is recursively converting what those pointers
// resolve to: grmShaderGroupGCM/grmShaderGCM (shaders and parameters),
// atPgArray<grmModelGCM> (models), grmGeometryGCM/grmSpuGeometry
// (geometry: this includes the VERTEX/INDEX BUFFER, which on Xenon
// uses the Xenos GPU format and on Cell the RSX one -- they are DIFFERENT from
// each other and neither is the same as PC/DirectX, it is the biggest and most complex
// piece that is missing, see TODO in Drawable.cpp).
void ConvertDrawableHeaderInPlace(std::vector<uint8_t>& physical, size_t offset,
    bool sourceBE, bool targetBE);

} // namespace gtac
