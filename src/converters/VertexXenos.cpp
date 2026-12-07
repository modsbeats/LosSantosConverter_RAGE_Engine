// VertexXenos.cpp - GTAConverter
#include "VertexXenos.h"
#include <cstring>
#include <cmath>

namespace gtac {

Dec3N DecodeDec3N(uint32_t raw) {
    auto signext10 = [](uint32_t v) -> int32_t {
        int32_t r = (int32_t)(v & 0x3FF);
        if (r & 0x200) r -= 0x400;
        return r;
    };
    auto signext2 = [](uint32_t v) -> int8_t {
        int8_t r = (int8_t)(v & 0x3);
        if (r & 0x2) r -= 0x4;
        return r;
    };
    Dec3N d;
    d.x = signext10(raw) / 511.0f;
    d.y = signext10(raw >> 10) / 511.0f;
    d.z = signext10(raw >> 20) / 511.0f;
    d.w = signext2(raw >> 30);
    return d;
}

uint32_t EncodeDec3N(const Dec3N& v) {
    auto clamp = [](float f) { return f < -1.0f ? -1.0f : (f > 1.0f ? 1.0f : f); };
    uint32_t x = (uint32_t)(int32_t)(clamp(v.x) * 511.0f) & 0x3FF;
    uint32_t y = (uint32_t)(int32_t)(clamp(v.y) * 511.0f) & 0x3FF;
    uint32_t z = (uint32_t)(int32_t)(clamp(v.z) * 511.0f) & 0x3FF;
    uint32_t w = (uint32_t)(int8_t)v.w & 0x3;
    return x | (y << 10) | (z << 20) | (w << 30);
}

float DecodeHalf(uint16_t raw) {
    uint32_t sign = (raw >> 15) & 1;
    uint32_t exp = (raw >> 10) & 0x1F;
    uint32_t frac = raw & 0x3FF;
    float val;
    if (exp == 0) val = (frac / 1024.0f) * (float)pow(2.0, -14);
    else if (exp == 31) val = (frac == 0) ? INFINITY : NAN;
    else val = (1.0f + frac / 1024.0f) * (float)pow(2.0, (int)exp - 15);
    return sign ? -val : val;
}

uint16_t EncodeHalf(float v) {
    uint32_t bits;
    memcpy(&bits, &v, 4);
    uint32_t sign = (bits >> 31) & 1;
    int32_t exp = (int32_t)((bits >> 23) & 0xFF) - 127 + 15;
    uint32_t frac = bits & 0x7FFFFF;
    if (exp <= 0) return (uint16_t)(sign << 15); // subnormal/zero: approximated to 0
    if (exp >= 31) return (uint16_t)((sign << 15) | (31 << 10)); // overflow: infinito
    return (uint16_t)((sign << 15) | ((uint32_t)exp << 10) | (frac >> 13));
}

VertexWeapon36 ReadVertexWeapon36(const PgBase& pg, const uint8_t* p) {
    VertexWeapon36 v{};
    v.x = pg.ReadF32(p + 0x00);
    v.y = pg.ReadF32(p + 0x04);
    v.z = pg.ReadF32(p + 0x08);
    v.ColorRaw = pg.ReadU32(p + 0x0C);
    v.BlendIdxRaw = pg.ReadU32(p + 0x10);
    v.Normal = DecodeDec3N(pg.ReadU32(p + 0x14));
    v.UnknownRaw = pg.ReadU32(p + 0x18);
    v.U0 = DecodeHalf(pg.ReadU16(p + 0x1C));
    v.V0 = DecodeHalf(pg.ReadU16(p + 0x1E));
    v.Tangent = DecodeDec3N(pg.ReadU32(p + 0x20));
    return v;
}

void WriteVertexWeapon36(const PgBase& pg, uint8_t* p, const VertexWeapon36& v, bool outBE) {
    pg.WriteF32(p + 0x00, v.x, outBE);
    pg.WriteF32(p + 0x04, v.y, outBE);
    pg.WriteF32(p + 0x08, v.z, outBE);
    pg.WriteU32(p + 0x0C, v.ColorRaw, outBE);
    pg.WriteU32(p + 0x10, v.BlendIdxRaw, outBE);
    pg.WriteU32(p + 0x14, EncodeDec3N(v.Normal), outBE);
    pg.WriteU32(p + 0x18, v.UnknownRaw, outBE);
    pg.WriteU16(p + 0x1C, EncodeHalf(v.U0), outBE);
    pg.WriteU16(p + 0x1E, EncodeHalf(v.V0), outBE);
    pg.WriteU32(p + 0x20, EncodeDec3N(v.Tangent), outBE);
}

void ConvertVertexBufferWeapon36InPlace(std::vector<uint8_t>& virtual_,
    size_t offset, size_t vertexCount, bool sourceBE, bool targetBE) {

    // IMPORTANT: for a pure PLATFORM conversion (not rebuilding
    // the vertex from scratch), it is NOT necessary to decode DEC3N/half-float
    // to float and encode again -- that risks losing the last bit
    // through rounding in the round trip. DEC3N and half-float are BIT
    // patterns: that pattern is identical on any platform, the ONLY thing
    // that changes is the BYTE order of the 16/32-bit integer that
    // contains it. That is why this function directly swaps each field
    // as a raw integer, without going through Decode/Encode -- it is mathematically
    // lossless by construction (a byte swap is its own inverse).
    // ReadVertexWeapon36/WriteVertexWeapon36 (with Decode/Encode) exist
    // separately, only for human inspection/validation of the values.
    if (offset + vertexCount * VertexWeapon36::STRIDE > virtual_.size()) return;

    std::vector<uint8_t> dummyPhysical;
    PgBase pgIn(dummyPhysical, virtual_, sourceBE ? Platform::Xenon : Platform::PC);
    PgBase pgOut(dummyPhysical, virtual_, targetBE ? Platform::Xenon : Platform::PC);

    for (size_t i = 0; i < vertexCount; i++) {
        uint8_t* p = virtual_.data() + offset + i * VertexWeapon36::STRIDE;

        // The 3 position floats and the 2 halves of UV0 are read/written
        // as what they are (float32 / uint16), normal swap.
        float x = pgIn.ReadF32(p + 0x00);
        float y = pgIn.ReadF32(p + 0x04);
        float z = pgIn.ReadF32(p + 0x08);
        uint32_t colorRaw   = pgIn.ReadU32(p + 0x0C);
        uint32_t blendRaw   = pgIn.ReadU32(p + 0x10);
        uint32_t normalRaw  = pgIn.ReadU32(p + 0x14);
        uint32_t unknownRaw = pgIn.ReadU32(p + 0x18);
        uint16_t u0Raw      = pgIn.ReadU16(p + 0x1C);
        uint16_t v0Raw      = pgIn.ReadU16(p + 0x1E);
        uint32_t tangentRaw = pgIn.ReadU32(p + 0x20);

        pgOut.WriteF32(p + 0x00, x, targetBE);
        pgOut.WriteF32(p + 0x04, y, targetBE);
        pgOut.WriteF32(p + 0x08, z, targetBE);
        pgOut.WriteU32(p + 0x0C, colorRaw, targetBE);
        pgOut.WriteU32(p + 0x10, blendRaw, targetBE);
        pgOut.WriteU32(p + 0x14, normalRaw, targetBE);
        pgOut.WriteU32(p + 0x18, unknownRaw, targetBE);
        pgOut.WriteU16(p + 0x1C, u0Raw, targetBE);
        pgOut.WriteU16(p + 0x1E, v0Raw, targetBE);
        pgOut.WriteU32(p + 0x20, tangentRaw, targetBE);
    }
}


VertexPed44 ReadVertexPed44(const PgBase& pg, const uint8_t* p) {
    VertexPed44 v{};
    v.x = pg.ReadF32(p + 0x00);
    v.y = pg.ReadF32(p + 0x04);
    v.z = pg.ReadF32(p + 0x08);
    v.ColorRaw = pg.ReadU32(p + 0x0C);
    v.BlendIdxRaw = pg.ReadU32(p + 0x10);
    v.Normal = DecodeDec3N(pg.ReadU32(p + 0x14));
    v.UnknownRaw = pg.ReadU32(p + 0x18);
    v.Unknown2Raw = pg.ReadU32(p + 0x1C);
    v.U0 = DecodeHalf(pg.ReadU16(p + 0x20));
    v.V0 = DecodeHalf(pg.ReadU16(p + 0x22));
    v.U1 = DecodeHalf(pg.ReadU16(p + 0x24));
    v.V1 = DecodeHalf(pg.ReadU16(p + 0x26));
    v.Tangent = DecodeDec3N(pg.ReadU32(p + 0x28));
    return v;
}

void WriteVertexPed44(const PgBase& pg, uint8_t* p, const VertexPed44& v, bool outBE) {
    pg.WriteF32(p + 0x00, v.x, outBE);
    pg.WriteF32(p + 0x04, v.y, outBE);
    pg.WriteF32(p + 0x08, v.z, outBE);
    pg.WriteU32(p + 0x0C, v.ColorRaw, outBE);
    pg.WriteU32(p + 0x10, v.BlendIdxRaw, outBE);
    pg.WriteU32(p + 0x14, EncodeDec3N(v.Normal), outBE);
    pg.WriteU32(p + 0x18, v.UnknownRaw, outBE);
    pg.WriteU32(p + 0x1C, v.Unknown2Raw, outBE);
    pg.WriteU16(p + 0x20, EncodeHalf(v.U0), outBE);
    pg.WriteU16(p + 0x22, EncodeHalf(v.V0), outBE);
    pg.WriteU16(p + 0x24, EncodeHalf(v.U1), outBE);
    pg.WriteU16(p + 0x26, EncodeHalf(v.V1), outBE);
    pg.WriteU32(p + 0x28, EncodeDec3N(v.Tangent), outBE);
}

void ConvertVertexBufferPed44InPlace(std::vector<uint8_t>& virtual_,
    size_t offset, size_t vertexCount, bool sourceBE, bool targetBE) {

    if (offset + vertexCount * VertexPed44::STRIDE > virtual_.size()) return;

    std::vector<uint8_t> dummyPhysical;
    PgBase pgIn(dummyPhysical, virtual_, sourceBE ? Platform::Xenon : Platform::PC);
    PgBase pgOut(dummyPhysical, virtual_, targetBE ? Platform::Xenon : Platform::PC);

    for (size_t i = 0; i < vertexCount; i++) {
        uint8_t* p = virtual_.data() + offset + i * VertexPed44::STRIDE;

        float x = pgIn.ReadF32(p + 0x00);
        float y = pgIn.ReadF32(p + 0x04);
        float z = pgIn.ReadF32(p + 0x08);
        uint32_t colorRaw    = pgIn.ReadU32(p + 0x0C);
        uint32_t blendRaw    = pgIn.ReadU32(p + 0x10);
        uint32_t normalRaw   = pgIn.ReadU32(p + 0x14);
        uint32_t unknownRaw  = pgIn.ReadU32(p + 0x18);
        uint32_t unknown2Raw = pgIn.ReadU32(p + 0x1C);
        uint16_t u0Raw = pgIn.ReadU16(p + 0x20);
        uint16_t v0Raw = pgIn.ReadU16(p + 0x22);
        uint16_t u1Raw = pgIn.ReadU16(p + 0x24);
        uint16_t v1Raw = pgIn.ReadU16(p + 0x26);
        uint32_t tangentRaw = pgIn.ReadU32(p + 0x28);

        pgOut.WriteF32(p + 0x00, x, targetBE);
        pgOut.WriteF32(p + 0x04, y, targetBE);
        pgOut.WriteF32(p + 0x08, z, targetBE);
        pgOut.WriteU32(p + 0x0C, colorRaw, targetBE);
        pgOut.WriteU32(p + 0x10, blendRaw, targetBE);
        pgOut.WriteU32(p + 0x14, normalRaw, targetBE);
        pgOut.WriteU32(p + 0x18, unknownRaw, targetBE);
        pgOut.WriteU32(p + 0x1C, unknown2Raw, targetBE);
        pgOut.WriteU16(p + 0x20, u0Raw, targetBE);
        pgOut.WriteU16(p + 0x22, v0Raw, targetBE);
        pgOut.WriteU16(p + 0x24, u1Raw, targetBE);
        pgOut.WriteU16(p + 0x26, v1Raw, targetBE);
        pgOut.WriteU32(p + 0x28, tangentRaw, targetBE);
    }
}

} // namespace gtac
