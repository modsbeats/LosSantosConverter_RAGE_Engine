// Gen7Writer.h - GTAConverter
//
// Writer of Drawables of the ORIGINAL 2013 format (Xbox 360; also 32-bit
// little-endian PC) from the neutral model Gen8Drawable. It is the
// inverse of ReadGen7Drawable and enables Gen8 (Sollumz/CodeWalker) -> Gen7.
//
// Layouts, all verified byte by byte with w_ar_carbinerifle.xdr and
// a_c_coyote.xdd (Xbox 360) -- see Gen7Reader.h for Drawable/Shader/Model:
//   Model (0x20): ... +0x1C = INLINE shader map (u16 per geometry if
//     they fit in 4 bytes), then array of pointers to geometries, AABBs
//     (count>1 ? count+1 : 1 entries of 32 bytes) and the geometries.
//   Geometry (0x50 + inline bone-ids): 0x40 header, +0x40 pointer to the
//     vertex data, +0x50 bone-ids array (u16). The fields +0x36
//     (primitive type) and +0x3C (stride) are RAW LITTLE-ENDIAN u16
//     also on Xbox 360, same as the stride of the VertexDeclaration.
//   VBDesc (0x40): +4 stride<<16, +8 data, +0xC count, +0x10 data,
//     +0x18 declaration, +0x1C -> +0x20; +0x20..0x3F = D3DVertexBuffer:
//     Common 0x00200001, refcount 1, ..., +0x34 0xFFFF0000,
//     +0x38 fetch0 = data|3, +0x3C fetch1 = 0x10000000|(bytes/4<<2)|2.
//   IBDesc (0x30): +4 count, +8 data, +0xC -> +0x10; +0x10 = D3DIndexBuffer:
//     Common 0x20200002, refcount 1, +0x24 0xFFFF0000, +0x28 data,
//     +0x2C ((bytes/4)<<2)|2.
//   VertexDeclaration (16): flags BE, stride raw u16 LE, count, u64 BE types.
//   Xbox 360 vertices: Position Float3; BlendWeights/BlendIndices/Colour =
//     u32 with full swap (big-endian D3DCOLOR ARGB); Normal and Tangent
//     DEC3N (10:10:10:2; tangent w 01=+1, 11=-1); UV Half2 with swap
//     by halves (U first).
//   Skeleton (0x40) and Bone (0x40): see Skeleton.h.
//   Shader: SizeBlock = align16(8*n + 16*vec4s), SizeFull = SizeBlock +
//     align16(4*n) + 32 (verified in 9 real shaders).
//
// Pages: the physical/virtual blocks are distributed into the pages
// described by the RSC7 flags (no structure crosses the page boundary).
//
// KNOWN LIMITS (reported in the report):
//  * GPU registers of the shader parameters: the REAL ones are written (exact
//    table from real Xbox 360 files + ShaderManager.xml rule, see
//    ShaderRegs.h) and the 3 global parameters of every real shader are added.
//    Only shaders outside the exact table are an estimate (a warning is given).
//  * No embedded textures (only references by name), no lights.
//  * PS3 (Cell) is not supported as a target: its geometry is SPU.
#pragma once
#include <string>
#include <vector>
#include "../Rsc7.h"
#include "Gen8Drawable.h"
#include "Gen8Reader.h"

namespace gtac::gen8 {

struct WriteReport {
    std::string error;
    std::vector<std::string> warnings;
    size_t physicalSize = 0, virtualSize = 0;
};

// Builds the Rsc7File (decompressed) for `target` (Xenon or PC). The
// result is saved with SaveRsc7.
class Builder;
// Textures by name that the game can resolve (sibling xtd + shared vehicle_* textures): the rest is written with a NULL pointer,
// like the unlinked textures of the real files (a reference to a nonexistent texture crashes the game on the 360).
// blob = content (lowercase) of the sibling .ytd; empty and !active = no filter.
void SetTextureResolver(bool active, const std::string& lowerBlob);
// Writes the base of a FragDrawable (root of 0xF0 bytes) into a foreign Builder.
bool BuildGen7FragDrawableBlocks(Builder& B, const Gen8Drawable& d, WriteReport& rep, int& rootOut, int& skelOut, bool cell = false);

bool BuildGen7DrawableFile(const Gen8Drawable& d, gtac::Platform target,
                           gtac::Rsc7File& out, WriteReport& rep);

// Drawable Dictionary Gen8 -> xdd 2013 (Xbox 360). Version 0xA4.
bool BuildGen7DictionaryFile(const std::vector<Gen8DictEntry>& entries, gtac::Platform target,
                             gtac::Rsc7File& out, WriteReport& rep);

} // namespace gtac::gen8
