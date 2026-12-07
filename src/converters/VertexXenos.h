// VertexXenos.h - GTAConverter
//
// Vertex format of the Xenos GPU (Xbox 360), discovered and validated
// DIRECTLY against real GTA V data (not by analogy with GTA IV,
// although that source -- IVPC2Xbox, a PC->Xbox conversion tool
// for GTA IV -- was the one that first suggested that Normal/Tangent
// use DEC3N and the UVs use half-float; the EXACT layout of this GTA V
// stride was re-derived from scratch).
//
// VALIDATION (against the real vertex buffer of
// `w_ar_carbinerifle.xdr`, in the Virtual block, offset 0):
//   - Position (bytes 0-11, 3x float32): the first 6 vertices ALL fall
//     inside the already validated bounding box of the Drawable
//     (BBMin=(-0.34,-0.03,-0.13) BBMax=(0.40,0.03,0.09)), with a
//     symmetric pattern consistent with a small detail of the weapon (a screw
//     or rivet).
//   - Normal (bytes 20-23, DEC3N): decoded, gives |n|=0.998-0.999 in
//     the first 4 vertices -- practically a perfect unit vector.
//   - Tangent (bytes 32-35, DEC3N): |t|=0.995-0.996 -- just as clean.
//   - UV0 (bytes 28-31, 2x half-float): values in range [0.17-0.79],
//     perfectly plausible for texture coordinates.
//   - The complete stride (36 bytes) is 100% explained by these 6
//     fields with nothing left over, EXCEPT 4 bytes (offset 24-27) that could not
//     be identified (they do not decode cleanly either as DEC3N or as a
//     pair of half-floats) -- they are preserved as opaque bytes, without swap,
//     so as not to corrupt data that is not understood yet.
//
// IMPORTANT: this 36-byte stride (Position+Color+BlendIdx+Normal+
// Unknown+UV0+Tangent) is the one of THIS specific model (a weapon). Other
// geometry types (peds with more UV channels, terrain with full blend
// weights, etc.) almost certainly use variants with MORE or FEWER fields and
// therefore ANOTHER stride -- this is not yet a universal decoder,
// it is the first confirmed real stride.
#pragma once
#include <cstdint>
#include <vector>
#include "../PgBase.h"

namespace gtac {

struct Dec3N {
    // Components already decoded to float (approx -1..1), plus the 2-bit
    // W flag (normally handedness sign for tangents).
    float x, y, z;
    int8_t w;
};

// Decodes/encodes the D3D DEC3N format (10:10:10:2 signed normalized).
Dec3N DecodeDec3N(uint32_t raw);
uint32_t EncodeDec3N(const Dec3N& v);

// Decodes/encodes a half-float (IEEE754 binary16) to/from float32.
float DecodeHalf(uint16_t raw);
uint16_t EncodeHalf(float v);

// The confirmed vertex stride (weapon, w_ar_carbinerifle). 36 bytes.
// KNOWN UNRESOLVED AMBIGUITY (documented instead of guessed):
// ColorRaw and BlendIdxRaw are treated here as 32-bit words with
// full byte swap, just like Position/Normal/etc. It was investigated whether
// they should instead be preserved byte-by-byte WITHOUT swap (being, in
// theory, an array of 4 independent bytes like D3DCOLOR/UBYTE4, whose
// per-byte meaning -according to D3D conventions- does not depend on the
// platform's endianness). The reference that was reviewed (IVPC2Xbox,
// GTA IV) has its reverse() calls commented out/disabled for
// THESE fields -- but it ALSO has them commented out for Position, which
// we DID confirm (with real GTA V data) needs a swap. Since
// that reference is inconsistent with itself, it is not reliable
// evidence to decide the Color/BlendIndices case specifically.
// Without a real GTA V file with a color value that is NOT symmetric under
// byte swap (the two real cases that were tested coincidentally gave
// 0x00ff0000 in both files, which does not allow discriminating),
// there is no way to validate this empirically yet. Full swap is left
// (current behavior, already validated in round-trip) until
// there is evidence that decides the case one way or the other.
struct VertexWeapon36 {
    float x, y, z;           // 0x00 Position
    uint32_t ColorRaw;       // 0x0C Color (D3DCOLOR-like, raw bytes)
    uint32_t BlendIdxRaw;    // 0x10 BlendIndices (raw bytes)
    Dec3N Normal;            // 0x14 Normal (DEC3N)
    uint32_t UnknownRaw;     // 0x18 -- UNIDENTIFIED, preserved raw
    float U0, V0;            // 0x1C UV0 (decoded from half-float)
    Dec3N Tangent;           // 0x20 Tangent (DEC3N)

    static constexpr size_t STRIDE = 36;
};

VertexWeapon36 ReadVertexWeapon36(const PgBase& pg, const uint8_t* p);
void WriteVertexWeapon36(const PgBase& pg, uint8_t* p, const VertexWeapon36& v, bool outBE);

// Converts a complete buffer of N vertices of this stride, between
// platforms. ColorRaw/BlendIdxRaw/UnknownRaw are already packed bytes
// (not multi-byte floats/integers with continuous numeric meaning) so
// byte swap is NOT applied to them -- they are copied as-is, JUST LIKE
// IVPC2Xbox does with its already compact 4-byte fields (D3DCOLOR/UBYTE4).
// Position/UV are read and written as real floats (with swap). The
// DEC3Ns are decoded to float, and repacked in the HOST's
// native format -- but NOTE: DEC3N is a BIT format, not a "logical"
// multi-byte one; its internal encoding (which bit is sign, order
// of X/Y/Z) is the SAME on both platforms -- the only thing that changes is
// the BYTE ORDER of the uint32 that contains it, just like any other
// 32-bit field. That is why ReadU32/WriteU32 (with byte swap) are enough;
// there is no need to decode/re-encode the DEC3N to just change
// platform (see ConvertVertexBufferWeapon36InPlace: it does a direct
// byte swap on the 32-bit fields, without going through Decode/Encode, except
// to validate).
void ConvertVertexBufferWeapon36InPlace(std::vector<uint8_t>& virtual_,
    size_t offset, size_t vertexCount, bool sourceBE, bool targetBE);

// ---------------------------------------------------------------------
// Second confirmed stride, independent of the previous one: 44 bytes,
// validated against the geometry (single triangle, 3 vertices) of the real
// `a_c_coyote.xdd`. Same pattern of fixed fields at the start
// (Position/Color/BlendIdx/Normal) and at the end (Tangent), with 2 UV
// channels + 1 unidentified extra field in the middle (instead of 1 UV channel
// as in VertexWeapon36):
//   0x00 Position (12) | 0x0C Color (4) | 0x10 BlendIdx (4)
//   0x14 Normal DEC3N (4) | 0x18 Unknown (4, same unidentified field
//   as in VertexWeapon36) | 0x1C Unknown2 (4, seen as 0 in the only
//   real example -- could be BlendWeight or a 3rd UV giving (0,0))
//   | 0x20 UV0 (4) | 0x24 UV1 (4) | 0x28 Tangent DEC3N (4)
// Validated: Normal and Tangent give |.|=1.000 and 0.996 EXACT and IDENTICAL
// in the 3 vertices (flat face normal, consistent), and UV0/UV1 give
// values in range [0,1] in the 3 vertices.
struct VertexPed44 {
    float x, y, z;
    uint32_t ColorRaw;
    uint32_t BlendIdxRaw;
    Dec3N Normal;
    uint32_t UnknownRaw;
    uint32_t Unknown2Raw;
    float U0, V0;
    float U1, V1;
    Dec3N Tangent;

    static constexpr size_t STRIDE = 44;
};

VertexPed44 ReadVertexPed44(const PgBase& pg, const uint8_t* p);
void WriteVertexPed44(const PgBase& pg, uint8_t* p, const VertexPed44& v, bool outBE);
void ConvertVertexBufferPed44InPlace(std::vector<uint8_t>& virtual_,
    size_t offset, size_t vertexCount, bool sourceBE, bool targetBE);

// ---------------------------------------------------------------------
// Constant type IDs (wrongly called "VT"/vtable): it was confirmed,
// by comparing w_ar_carbinerifle.xdr and a_c_coyote.xdd (two totally
// independent resources), that the first 4-byte field of each
// low-level struct type of the Drawable is ALWAYS the same constant
// value, regardless of the content -- that is, it is NOT a runtime
// vtable pointer (that would vary), but a fixed type ID
// written by the resource compiler. Usable as a sanity check
// when navigating the pointer chain (to confirm that a resolved
// pointer really points to the expected struct type).
namespace TypeId {
    constexpr uint32_t Drawable        = 0x4c5b8100;
    constexpr uint32_t Model           = 0x144f8a00;
    constexpr uint32_t Geometry        = 0xa4b78a00;
    constexpr uint32_t ShaderGroup     = 0x34728a00;
    constexpr uint32_t VertexBufferDesc = 0x1cee8a00;
    constexpr uint32_t IndexBufferDesc  = 0x34ed8a00;
}

} // namespace gtac
