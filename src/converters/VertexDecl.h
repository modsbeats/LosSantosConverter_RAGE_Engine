// VertexDecl.h - GTAConverter
//
// VertexDeclaration (16 bytes) of the 2013 VertexBuffer (Xenon/Cell/PC-32bit),
// pointed to by VertexBufferDesc+0x18. Layout confirmed against
// real w_ar_carbinerifle.xdr and a_c_coyote.xdd, and against
// CodeWalker `VertexDeclaration` (Drawable.cs):
//   +0x00 u32  Flags  -- semantics mask (bit i = semantic i)
//   +0x04 u16  Stride -- (raw bytes, IDENTICAL in BE and LE: they are not swapped)
//   +0x06 u8   0
//   +0x07 u8   Count
//   +0x08 u64  Types  -- 4 bits per semantic (VertexComponentType)
// Flags and Types ARE in the platform's endianness. Real example
// Xenon (rifle): Flags=0x405F (Position,BlendWeights,BlendIndices,Normal,
// Colour0,Texcoord0,Tangent0), Types=0xAA1111111199A996 -> stride 36.
// Semantics (CodeWalker VertexSemantics): 0 Position, 1 BlendWeights,
// 2 BlendIndices, 3 Normal, 4 Colour0, 5 Colour1, 6..13 Texcoord0..7,
// 14 Tangent0, 15 Tangent1. The elements are packed in that order.
//
// Xenos fetch constant (validated with Xenia xenos.h): the struct pointed to
// by VertexBufferDesc+0x1C contains at +0x18/+0x1C the vertex fetch
// constant: dword1 & 3 = endian mode (2 = k8in32, the only one seen in
// the real files), (dword1 >> 2) & 0xFFFFFF = size in dwords.
#pragma once
#include <cstdint>
#include <vector>
#include "../PgBase.h"

namespace gtac {

enum class VComp : uint8_t {
    Nothing = 0, Half2 = 1, Float = 2, Half4 = 3, FloatUnk = 4, Float2 = 5,
    Float3 = 6, Float4 = 7, UByte4 = 8, Colour = 9, Dec3N = 10, // 10 = DEC3N on console (RGBA8SNorm on PC)
};

struct VElement {
    int      Semantic;  // 0..15
    VComp    Type;
    uint32_t Offset;
    uint32_t Size;
};

struct VertexDecl {
    bool     Valid = false;
    uint32_t Flags = 0;
    uint16_t Stride = 0;   // the one declared in the struct
    uint8_t  Count = 0;
    uint64_t Types = 0;
    std::vector<VElement> Elements;
    uint32_t ComputedStride = 0; // sum of element sizes
};

uint32_t VCompSize(VComp t); // 0 if unknown

// Reads the declaration in the given endianness and computes the layout. Valid=false if
// some element has an unknown type, or if ComputedStride != Stride.
VertexDecl ParseVertexDecl(const uint8_t* p, bool srcBE);

// Rewrites in-place Flags and Types to the target endianness (Stride/Count
// stay intact). Idempotent only if called once per struct.
void ConvertVertexDeclInPlace(uint8_t* p, bool srcBE, bool dstBE);

// Converts the vertex buffer element by element according to the decl.
// Half2/Half4 = swap by u16; everything else = swap by u32.
void ConvertVertexBufferByDecl(uint8_t* base, size_t vertexCount,
    const VertexDecl& d, bool srcBE, bool dstBE);

// Endian mode of the fetch constant (0 none,1 8in16,2 8in32,3 16in32);
// -1 if it could not be read.
int ReadFetchEndian(const uint8_t* fetchStruct, bool srcBE);

const VElement* FindElement(const VertexDecl& d, int semantic);

} // namespace gtac
