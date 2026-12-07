// Gen7Reader.h - GTAConverter
//
// Reader of Drawables of the ORIGINAL 2013 format ("Gen7": Xbox 360 /
// PS3 / launch PC, 32-bit pointers) into the neutral model
// Gen8Drawable. It is the piece that enables 2013 -> Gen8 (Sollumz) in a
// complete way: shaders with the REAL parameter HASHES, texture
// names, 4 LODs, skeleton, bone-ids and vertices decoded to floats.
//
// Layouts verified against real w_ar_carbinerifle.xdr / a_c_coyote.xdd /
// carbonizzare.xft (Xbox 360) and against cdr2ydr / CodeWalker:
//   Drawable (0x88): +0x08 ShaderGroup, +0x0C Skeleton, +0x20 BBMin,
//     +0x30 BBMax, +0x40/44/48/4C = LOD high/med/low/vlow (atPgArray of
//     models), +0x50..5C LOD distances, +0x60..6C render masks,
//     +0x7C name, +0x80/84 lights (not imported).
//   Shader (32): +0 params, +4 name hash, +8 u8 count, +0xC u16
//     SizeBlock, +0xE u16 SizeFull, +0x10 file hash, +0x16 u16
//     bucket mask, +0x18 u32 number of textures.
//     Parameter hashes at params + SizeBlock (count u32).
//   Model (0x1C): +4 geometries (atPgArray), +0xC AABB, +0x10 shader
//     map (u16[]), +0x14 skeleton binding (4 BYTES), +0x18 u16
//     render-mask-flags, +0x1A u16 number of geometries.
//   Geometry (0x40): +0x0C VBDesc, +0x1C IBDesc, +0x2C indices, +0x30
//     primitives, +0x34 u16 vertices, +0x38 bone-ids ptr, +0x3C u8
//     stride, +0x3E u16 number of bone-ids.
//   VBDesc: +4 (stride<<16), +8 data, +0xC count, +0x18 declaration.
//   IBDesc: +4 count, +8 data (u16).
// Byte semantics (confirmed with a genuine PC ydr): Colour/Blend* =
// 32-bit swap; UV half-float = swap by 16-bit halves.
//
// PS3 (Cell) uses completely different SPU geometry: not supported here
// (a clear error is returned instead of corrupt data).
#pragma once
#include "../Rsc7.h"
#include "Gen8Drawable.h"
#include "Gen8Reader.h"

namespace gtac::gen8 {

// `rootOffset`: offset of the Drawable inside the Physical block (0 for a
// .ydr/.xdr; non-zero for the entries of a Drawable Dictionary).
bool ReadGen7Drawable(const gtac::Rsc7File& file, size_t rootOffset,
                      Gen8Drawable& out, ReadReport& rep);

// 2013 Drawable Dictionary (xdd/cdd/2013 ydd) -> list (hash, drawable).
// Base of a FragDrawable (0xF0 bytes; name/bound/matrix are fragment fields).
bool ReadGen7FragDrawable(const gtac::Rsc7File& file, size_t rootOffset, Gen8Drawable& out, ReadReport& rep);

bool ReadGen7Dictionary(const gtac::Rsc7File& file, std::vector<Gen8DictEntry>& out, ReadReport& rep);

} // namespace gtac::gen8
