// VertexDecl.cpp - GTAConverter
#include "VertexDecl.h"
#include <algorithm>

namespace gtac {

static uint32_t Rd32(const uint8_t* p, bool be) {
    return be ? ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3]
              : ((uint32_t)p[3]<<24)|((uint32_t)p[2]<<16)|((uint32_t)p[1]<<8)|p[0];
}
static void Wr32(uint8_t* p, uint32_t v, bool be) {
    if (be) { p[0]=v>>24; p[1]=v>>16; p[2]=v>>8; p[3]=v; }
    else    { p[3]=v>>24; p[2]=v>>16; p[1]=v>>8; p[0]=v; }
}

uint32_t VCompSize(VComp t) {
    switch (t) {
        case VComp::Half2: case VComp::Float: case VComp::UByte4:
        case VComp::Colour: case VComp::Dec3N: return 4;
        case VComp::Half4: case VComp::Float2: return 8;
        case VComp::Float3: return 12;
        case VComp::Float4: return 16;
        default: return 0;
    }
}

VertexDecl ParseVertexDecl(const uint8_t* p, bool srcBE) {
    VertexDecl d;
    if (!p) return d;
    d.Flags  = Rd32(p, srcBE);
    d.Stride = (uint16_t)(p[4] | (p[5] << 8)); // raw, LE on both platforms
    d.Count  = p[7];
    uint32_t lo = Rd32(p + 8, srcBE), hi = Rd32(p + 12, srcBE);
    // Types is u64 in the platform endianness: on BE the 8 bytes are a BE u64.
    if (srcBE) d.Types = ((uint64_t)Rd32(p + 8, true) << 32) | Rd32(p + 12, true);
    else       d.Types = ((uint64_t)hi << 32) | lo;
    uint32_t off = 0;
    bool ok = (d.Flags & 0xFFFF0000u) == 0 && d.Flags != 0;
    int n = 0;
    for (int s = 0; s < 16 && ok; s++) {
        if (!((d.Flags >> s) & 1)) continue;
        VComp t = (VComp)((d.Types >> (4 * s)) & 0xF);
        uint32_t sz = VCompSize(t);
        if (sz == 0) { ok = false; break; }
        d.Elements.push_back({s, t, off, sz});
        off += sz; n++;
    }
    d.ComputedStride = off;
    d.Valid = ok && d.ComputedStride == d.Stride && d.Stride > 0 && n == d.Count;
    return d;
}

void ConvertVertexDeclInPlace(uint8_t* p, bool srcBE, bool dstBE) {
    if (!p || srcBE == dstBE) return;
    uint32_t flags = Rd32(p, srcBE);
    uint64_t types;
    if (srcBE) types = ((uint64_t)Rd32(p + 8, true) << 32) | Rd32(p + 12, true);
    else       types = ((uint64_t)Rd32(p + 12, false) << 32) | Rd32(p + 8, false);
    Wr32(p, flags, dstBE);
    if (dstBE) { Wr32(p + 8, (uint32_t)(types >> 32), true); Wr32(p + 12, (uint32_t)types, true); }
    else       { Wr32(p + 12, (uint32_t)(types >> 32), false); Wr32(p + 8, (uint32_t)types, false); }
}

void ConvertVertexBufferByDecl(uint8_t* base, size_t vertexCount,
    const VertexDecl& d, bool srcBE, bool dstBE) {
    if (srcBE == dstBE) return;
    for (size_t v = 0; v < vertexCount; v++) {
        uint8_t* vp = base + v * d.Stride;
        for (const VElement& e : d.Elements) {
            uint8_t* ep = vp + e.Offset;
            if (e.Type == VComp::Half2 || e.Type == VComp::Half4) {
                for (uint32_t k = 0; k < e.Size; k += 2) std::swap(ep[k], ep[k + 1]);
            } else {
                for (uint32_t k = 0; k < e.Size; k += 4) {
                    std::swap(ep[k], ep[k + 3]);
                    std::swap(ep[k + 1], ep[k + 2]);
                }
            }
        }
    }
}

int ReadFetchEndian(const uint8_t* s, bool srcBE) {
    if (!s) return -1;
    uint32_t d0 = Rd32(s + 0x18, srcBE), d1 = Rd32(s + 0x1C, srcBE);
    if ((d0 & 3) != 3) return -1; // type 3 = vertex fetch
    return (int)(d1 & 3);
}

const VElement* FindElement(const VertexDecl& d, int semantic) {
    for (const VElement& e : d.Elements) if (e.Semantic == semantic) return &e;
    return nullptr;
}

} // namespace gtac
