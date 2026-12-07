// Geometry.cpp - GTAConverter
#include "Geometry.h"
#include "VertexXenos.h"
#include "VertexDecl.h"
#include <set>
#include <map>
#include <tuple>

namespace gtac {

// Structs shared by several geometries (vertex declaration,
// fetch constant) must NOT be converted twice (a double swap would
// leave them in the source endianness). They are remembered by (buffer base, ptr).
enum Kind { K_DECL = 1, K_FETCH = 2, K_VBDESC = 3, K_IBDESC = 4, K_GEO = 5 };
using Key = std::tuple<const uint8_t*, uint32_t, int>;
static std::set<Key>& ConvertedSet() { static std::set<Key> s; return s; }
static std::map<Key, VertexDecl>& DeclCache() { static std::map<Key, VertexDecl> m; return m; }
void ResetGeometryConversionState() { ConvertedSet().clear(); DeclCache().clear(); }

GeometryBuffers ReadGeometryBuffers(const PgBase& pg, const uint8_t* geometryPtr) {
    GeometryBuffers g{};
    g.VertexBufferDescPtr = pg.ReadU32(geometryPtr + 0x0C);
    g.IndexBufferDescPtr  = pg.ReadU32(geometryPtr + 0x1C);

    uint8_t* vbDesc = const_cast<PgBase&>(pg).Resolve(g.VertexBufferDescPtr);
    if (vbDesc) {
        g.VertexStride   = pg.ReadU32(vbDesc + 0x04) >> 16;
        g.VertexDataPtr  = pg.ReadU32(vbDesc + 0x08);
        g.VertexCount    = pg.ReadU32(vbDesc + 0x0C);
    }
    uint8_t* ibDesc = const_cast<PgBase&>(pg).Resolve(g.IndexBufferDescPtr);
    if (ibDesc) {
        g.IndexCount    = pg.ReadU32(ibDesc + 0x04);
        g.IndexDataPtr  = pg.ReadU32(ibDesc + 0x08);
    }
    return g;
}

GeometryConvertResult ConvertGeometryBuffersInPlace(std::vector<uint8_t>& physical,
    std::vector<uint8_t>& virtual_, uint8_t* geometryPtr, bool sourceBE, bool targetBE) {

    // REAL BUG FIXED, EXTENDED: the first version of this fix only
    // converted DataPtr inside VertexBufferDesc/IndexBufferDesc, but
    // it was found (with the real w_am_brfcase.ydr, comparing 3 independent
    // VBDesc/IBDesc pairs from the same file) that THERE ARE SEVERAL
    // MORE POINTERS inside each descriptor that are also left
    // unconverted. See the full layout documented in Geometry.h
    // (struct DescExtra).
    GeometryConvertResult result;
    // A geometry reached twice (LODs that share a model) is not
    // converted twice: a second swap would return it to the source endianness.
    if (!ConvertedSet().insert(Key{geometryPtr, 0, K_GEO}).second) {
        result.AlreadyConverted = true;
        return result;
    }
    Platform srcPlat = sourceBE ? Platform::Xenon : Platform::PC;
    Platform dstPlat = targetBE ? Platform::Xenon : Platform::PC;
    PgBase pgIn(physical, virtual_, srcPlat);

    uint32_t geoVT          = pgIn.ReadRaw32(geometryPtr + 0x00); // tag, no swap
    uint32_t vbDescPtrRaw   = pgIn.ReadU32(geometryPtr + 0x0C);
    uint32_t ibDescPtrRaw   = pgIn.ReadU32(geometryPtr + 0x1C);
    uint32_t indexCountGeo  = pgIn.ReadU32(geometryPtr + 0x2C);
    uint32_t triCountGeo    = pgIn.ReadU32(geometryPtr + 0x30);

    GeometryBuffers g = ReadGeometryBuffers(pgIn, geometryPtr);
    result.VertexStride = g.VertexStride;

    uint8_t* vbDesc = pgIn.Resolve(vbDescPtrRaw);
    uint32_t vbVT = 0, vbStrideWord = 0, vbDataPtr = 0, vbCount = 0;
    uint32_t vbPtr10 = 0, vbPtr18 = 0, vbPtr1C = 0, vbPtr38 = 0;
    if (vbDesc) {
        vbVT         = pgIn.ReadRaw32(vbDesc + 0x00); // tag, no swap
        vbStrideWord = pgIn.ReadU32(vbDesc + 0x04);   // already LE, rewritten the same
        vbDataPtr    = pgIn.ReadU32(vbDesc + 0x08);
        vbCount      = pgIn.ReadU32(vbDesc + 0x0C);   // already LE, rewritten the same
        vbPtr10      = pgIn.ReadU32(vbDesc + 0x10);
        vbPtr18      = pgIn.ReadU32(vbDesc + 0x18);
        vbPtr1C      = pgIn.ReadU32(vbDesc + 0x1C);
        vbPtr38      = pgIn.ReadU32(vbDesc + 0x38);
    }
    uint8_t* ibDesc = pgIn.Resolve(ibDescPtrRaw);
    uint32_t ibVT = 0, ibCount = 0, ibDataPtr = 0;
    uint32_t ibPtr0C = 0, ibPtr28 = 0, ibVT2 = 0, ibPtr38 = 0, ibPtr3C = 0;
    if (ibDesc) {
        ibVT      = pgIn.ReadRaw32(ibDesc + 0x00); // tag, no swap
        ibCount   = pgIn.ReadU32(ibDesc + 0x04);   // already LE, rewritten the same
        ibDataPtr = pgIn.ReadU32(ibDesc + 0x08);
        ibPtr0C   = pgIn.ReadU32(ibDesc + 0x0C);
        ibPtr28   = pgIn.ReadU32(ibDesc + 0x28);
        ibVT2     = pgIn.ReadRaw32(ibDesc + 0x30); // duplicated tag, no swap
        ibPtr38   = pgIn.ReadU32(ibDesc + 0x38);
        ibPtr3C   = pgIn.ReadU32(ibDesc + 0x3C);
    }

    if (g.IndexDataPtr != 0 && g.IndexCount > 0 && g.IndexCount < 1000000) {
        uint8_t* idxPtr = pgIn.Resolve(g.IndexDataPtr);
        if (idxPtr) {
            bool inVirtual = (g.IndexDataPtr & 0xF0000000u) == PG_GRAPHICS_BASE;
            std::vector<uint8_t>& buf = inVirtual ? virtual_ : physical;
            size_t offset = (size_t)(idxPtr - buf.data());

            if (offset + (size_t)g.IndexCount * 2 <= buf.size()) {
                PgBase pgInLocal(physical, virtual_, srcPlat);
                PgBase pgOutLocal(physical, virtual_, dstPlat);
                for (uint32_t i = 0; i < g.IndexCount; i++) {
                    uint16_t v = pgInLocal.ReadU16(buf.data() + offset + i * 2);
                    pgOutLocal.WriteU16(buf.data() + offset + i * 2, v, targetBE);
                }
                result.IndexBufferConverted = true;
            }
        }
    }

    if (g.VertexDataPtr != 0 && g.VertexCount > 0 && g.VertexCount < 1000000 && g.VertexStride > 0) {
        uint8_t* vtxPtr = pgIn.Resolve(g.VertexDataPtr);
        if (vtxPtr) {
            bool inVirtual = (g.VertexDataPtr & 0xF0000000u) == PG_GRAPHICS_BASE;
            std::vector<uint8_t>& buf = inVirtual ? virtual_ : physical;
            size_t offset = (size_t)(vtxPtr - buf.data());

            // Preferred path: the real VertexDeclaration of the buffer
            // (VBDesc+0x18). Covers ANY combination of semantics.
            bool done = false;
            uint8_t* declPtr = pgIn.Resolve(vbPtr18);
            if (declPtr) {
                Key dk{physical.data(), vbPtr18, K_DECL};
                auto it = DeclCache().find(dk);
                if (it == DeclCache().end())
                    it = DeclCache().emplace(dk, ParseVertexDecl(declPtr, sourceBE)).first;
                const VertexDecl& d = it->second;
                result.DeclValid = d.Valid;
                if (d.Valid && d.Stride == g.VertexStride &&
                    offset + (size_t)g.VertexCount * d.Stride <= buf.size()) {
                    ConvertVertexBufferByDecl(buf.data() + offset, g.VertexCount, d, sourceBE, targetBE);
                    result.VertexBufferConverted = true;
                    result.ConvertedByDecl = true;
                    done = true;
                }
            }
            if (!done) {
                if (g.VertexStride == VertexWeapon36::STRIDE) {
                    ConvertVertexBufferWeapon36InPlace(buf, offset, g.VertexCount, sourceBE, targetBE);
                    result.VertexBufferConverted = true;
                } else if (g.VertexStride == VertexPed44::STRIDE) {
                    ConvertVertexBufferPed44InPlace(buf, offset, g.VertexCount, sourceBE, targetBE);
                    result.VertexBufferConverted = true;
                }
            }
        }
    }

    // Vertex declaration (Flags/Types) and fetch constant, once each
    // one even if shared by several geometries.
    if (sourceBE != targetBE) {
        if (uint8_t* declPtr = pgIn.Resolve(vbPtr18)) {
            if (ConvertedSet().insert(Key{physical.data(), vbPtr18, K_DECL}).second) {
                // If the decl is already in the target endianness (partially
                // corrupt file, --repair mode) it is not swapped again.
                VertexDecl asSrc = ParseVertexDecl(declPtr, sourceBE);
                VertexDecl asDst = ParseVertexDecl(declPtr, targetBE);
                if (asSrc.Valid || !asDst.Valid)
                    ConvertVertexDeclInPlace(declPtr, sourceBE, targetBE);
            }
        }
        if (uint8_t* fp = pgIn.Resolve(vbPtr1C)) {
            result.FetchEndian = ReadFetchEndian(fp, sourceBE);
            if (ConvertedSet().insert(Key{physical.data(), vbPtr1C, K_FETCH}).second) {
                for (int o = 0; o < 0x20; o += 4) {
                    uint32_t w = sourceBE ? ((uint32_t)fp[o]<<24)|((uint32_t)fp[o+1]<<16)|((uint32_t)fp[o+2]<<8)|fp[o+3]
                                          : ((uint32_t)fp[o+3]<<24)|((uint32_t)fp[o+2]<<16)|((uint32_t)fp[o+1]<<8)|fp[o];
                    if (targetBE) { fp[o]=w>>24; fp[o+1]=w>>16; fp[o+2]=w>>8; fp[o+3]=w; }
                    else          { fp[o+3]=w>>24; fp[o+2]=w>>16; fp[o+1]=w>>8; fp[o]=w; }
                }
            }
        }
    }

    // --- Rewrite ALL the identified headers and pointers ---
    PgBase pgOut(physical, virtual_, dstPlat);

    pgOut.WriteRaw32(geometryPtr + 0x00, geoVT);
    pgOut.WriteU32(geometryPtr + 0x0C, vbDescPtrRaw, targetBE);
    pgOut.WriteU32(geometryPtr + 0x1C, ibDescPtrRaw, targetBE);
    pgOut.WriteU32(geometryPtr + 0x2C, indexCountGeo, targetBE);
    pgOut.WriteU32(geometryPtr + 0x30, triCountGeo, targetBE);

    if (vbDesc) {
        pgOut.WriteRaw32(vbDesc + 0x00, vbVT);
        pgOut.WriteU32(vbDesc + 0x04, vbStrideWord, targetBE);
        pgOut.WriteU32(vbDesc + 0x08, vbDataPtr, targetBE);
        pgOut.WriteU32(vbDesc + 0x0C, vbCount, targetBE);
        pgOut.WriteU32(vbDesc + 0x10, vbPtr10, targetBE);
        pgOut.WriteU32(vbDesc + 0x18, vbPtr18, targetBE);
        pgOut.WriteU32(vbDesc + 0x1C, vbPtr1C, targetBE);
        pgOut.WriteU32(vbDesc + 0x38, vbPtr38, targetBE);
    }
    if (ibDesc) {
        pgOut.WriteRaw32(ibDesc + 0x00, ibVT);
        pgOut.WriteU32(ibDesc + 0x04, ibCount, targetBE);
        pgOut.WriteU32(ibDesc + 0x08, ibDataPtr, targetBE);
        pgOut.WriteU32(ibDesc + 0x0C, ibPtr0C, targetBE);
        pgOut.WriteU32(ibDesc + 0x28, ibPtr28, targetBE);
        pgOut.WriteRaw32(ibDesc + 0x30, ibVT2);
        pgOut.WriteU32(ibDesc + 0x38, ibPtr38, targetBE);
        pgOut.WriteU32(ibDesc + 0x3C, ibPtr3C, targetBE);
    }

    return result;
}

} // namespace gtac
