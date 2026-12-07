// Geometry.h - GTAConverter
//
// Reads the VertexBuffer/IndexBuffer descriptors of a grmGeometryGCM
// and converts their real buffers (not just headers) between platforms.
//
// Formula independently validated against THREE real and completely
// different geometries (w_ar_carbinerifle.xdr, a_c_coyote.xdd,
// a_c_coyote.xft):
//   Stride        = VertexBufferDesc[+0x04] >> 16
//   VertexCount   = VertexBufferDesc[+0x0C]
//   VertexDataPtr = VertexBufferDesc[+0x08]  (pgPtr, normally to Virtual)
//   IndexCount    = IndexBufferDesc[+0x04]
//   IndexDataPtr  = IndexBufferDesc[+0x08]   (pgPtr, normally to Virtual)
// The pointers to the descriptors themselves live in the Geometry:
//   VertexBufferDescPtr = Geometry[+0x0C]
//   IndexBufferDescPtr  = Geometry[+0x1C]
//
// The INDEX buffer is simple and unambiguous: an array of uint16,
// direct swap, ALWAYS safe regardless of the vertex stride.
//
// The VERTEX buffer is only converted if the stride matches one
// of the ALREADY VALIDATED cases (36 or 44 bytes, see VertexXenos.h). For
// any other stride, it is left UNTOUCHED and clearly reported --
// converting it blindly would silently corrupt the data, which is
// worse than leaving it pending.
#pragma once
#include <cstdint>
#include <vector>
#include <string>
#include "../PgBase.h"

namespace gtac {

struct GeometryBuffers {
    uint32_t VertexBufferDescPtr = 0;
    uint32_t IndexBufferDescPtr = 0;
    uint32_t VertexStride = 0;
    uint32_t VertexCount = 0;
    uint32_t VertexDataPtr = 0;
    uint32_t IndexCount = 0;
    uint32_t IndexDataPtr = 0;
};

// Extended layout of VertexBufferDesc/IndexBufferDesc (64 bytes each
// one), completed after finding that the real corruption of
// w_am_brfcase.ydr was not limited to the DataPtr field -- THERE ARE SEVERAL
// MORE POINTERS inside each descriptor that were also left
// unconverted. Offsets confirmed by comparing 3 independent VBDesc/IBDesc
// pairs from the same real file (all consistent):
//   VBDesc: +0x00 VT(raw) +0x04 stride-word(already LE, not touched)
//           +0x08 DataPtr +0x0C count(already LE) +0x10 DataPtr2(duplicate)
//           +0x14 (0, not touched) +0x18 ptr +0x1C ptr(self-reference +0x20)
//           +0x20..0x34 (small values/sentinel 0xffff, not touched)
//           +0x38 ptr +0x3C (not a pointer, not touched)
//   IBDesc: +0x00 VT(raw) +0x04 count(already LE) +0x08 DataPtr +0x0C ptr
//           +0x10..0x24 (not touched) +0x28 ptr(duplicate of DataPtr)
//           +0x2C (not touched) +0x30 VT2(raw, duplicated sub-header)
//           +0x34 (not touched) +0x38 ptr +0x3C ptr (0 in some cases)
struct DescExtra {
    uint32_t Ptr10 = 0, Ptr18 = 0, Ptr1C = 0, Ptr38 = 0; // VBDesc extras
    uint32_t Ptr0C = 0, Ptr28 = 0, VT2 = 0, Ptr3C = 0;   // IBDesc extras
};

// Clears the registry of already converted structs (shared decl/fetch).
void ResetGeometryConversionState();

GeometryBuffers ReadGeometryBuffers(const PgBase& pg, const uint8_t* geometryPtr);

// Result of trying to convert a geometry: to report to the user
// precisely what was done and what was not.
struct GeometryConvertResult {
    bool IndexBufferConverted = false;
    bool VertexBufferConverted = false;
    uint32_t VertexStride = 0; // 0 if it could not be read
    bool AlreadyConverted = false; // the geometry had already been processed
    bool DeclValid = false;        // valid and consistent VertexDeclaration
    bool ConvertedByDecl = false;  // converted following the declaration
    int  FetchEndian = -1;         // endian mode of the fetch constant (2 = 8in32)
};

// Converts the buffers of ONE geometry (resolves VertexBufferDesc/
// IndexBufferDesc from the already resolved pointer to the Geometry, and
// converts indices always + vertices if the stride is known).
GeometryConvertResult ConvertGeometryBuffersInPlace(std::vector<uint8_t>& physical,
    std::vector<uint8_t>& virtual_, uint8_t* geometryPtr, bool sourceBE, bool targetBE);

} // namespace gtac
