// PgBase.h - GTAConverter
//
// Resolution of RAGE "pgPtr" pointers: inside a resource, the
// pointers are not file offsets, they are "fake" addresses with a
// high bit indicating which block they belong to:
//   0x50000000 | offset  -> "system"/physical block
//   0x60000000 | offset  -> "graphics"/virtual block
// (confirmed 1:1 against CodeWalker: CodeWalker.Core/GameFiles/Resources/
// ResourceData.cs, ResourceDataReader::SYSTEM_BASE/GRAPHICS_BASE).
//
// This class is the infrastructure piece needed by ANY
// structural format converter (Drawable, Bounds, Fragment, etc.):
// given a 32- or 64-bit pointer read from inside Physical/Virtual,
// it gives you a valid host pointer to the corresponding real bytes
// (whether in Physical or in Virtual), ready to keep reading/writing
// fields with the correct endianness.
#pragma once
#include <cstdint>
#include <vector>
#include "Endian.h"

namespace gtac {

constexpr uint64_t PG_SYSTEM_BASE   = 0x50000000ull;
constexpr uint64_t PG_GRAPHICS_BASE = 0x60000000ull;

class PgBase {
public:
    PgBase(std::vector<uint8_t>& physical, std::vector<uint8_t>& virtual_, Platform platform)
        : Physical(physical), Virtual(virtual_), IsBE(IsBigEndian(platform)) {}

    // Resolves a pgPtr pointer (as stored in the file,
    // in the platform's native endianness) to a host pointer inside
    // Physical or Virtual. Returns nullptr if the pointer is 0 (valid
    // NULL in RAGE) or if it falls out of range (corrupt pointer).
    uint8_t* Resolve(uint64_t pgPtr) {
        if (pgPtr == 0) return nullptr;
        if ((pgPtr & 0xF0000000ull) == PG_SYSTEM_BASE) {
            uint64_t off = pgPtr & 0x0FFFFFFFull;
            if (off >= Physical.size()) return nullptr;
            return Physical.data() + off;
        }
        if ((pgPtr & 0xF0000000ull) == PG_GRAPHICS_BASE) {
            uint64_t off = pgPtr & 0x0FFFFFFFull;
            if (off >= Virtual.size()) return nullptr;
            return Virtual.data() + off;
        }
        return nullptr; // pointer with an unknown block -> do not continue
    }

    // Reading of individual fields with swap as appropriate. All of them
    // take an ALREADY RESOLVED pointer (from Resolve() or from a direct offset
    // inside Physical/Virtual).
    // The "VT" fields (Type ID) are NEVER swapped -- it was confirmed
    // against a genuine Rockstar PC file (w_am_brfcase.ydr) that
    // their bytes on disk are IDENTICAL to those of a Xenon (BE) file
    // for the same struct type: they are a fixed type tag, not a
    // numeric value dependent on endianness. See PgBase::ReadRaw32/
    // WriteRaw32.
    uint8_t  ReadU8 (const uint8_t* p) const { return *p; }
    uint16_t ReadU16(const uint8_t* p) const { uint16_t v; memcpy(&v,p,2); return IsBE?Swap16(v):v; }
    uint32_t ReadU32(const uint8_t* p) const { uint32_t v; memcpy(&v,p,4); return IsBE?Swap32(v):v; }
    uint64_t ReadU64(const uint8_t* p) const { uint64_t v; memcpy(&v,p,8); return IsBE?Swap64(v):v; }
    float    ReadF32(const uint8_t* p) const { float v; memcpy(&v,p,4); return IsBE?SwapFloat(v):v; }
    // Reads/writes 4 bytes WITHOUT ever applying swap (for "VT"/tag fields).
    uint32_t ReadRaw32(const uint8_t* p) const { uint32_t v; memcpy(&v,p,4); return v; }
    void WriteRaw32(uint8_t* p, uint32_t v) const { memcpy(p,&v,4); }

    void WriteU8 (uint8_t* p, uint8_t  v) const { *p = v; }
    void WriteU16(uint8_t* p, uint16_t v, bool outBE) const { uint16_t w = outBE?Swap16(v):v; memcpy(p,&w,2); }
    void WriteU32(uint8_t* p, uint32_t v, bool outBE) const { uint32_t w = outBE?Swap32(v):v; memcpy(p,&w,4); }
    void WriteU64(uint8_t* p, uint64_t v, bool outBE) const { uint64_t w = outBE?Swap64(v):v; memcpy(p,&w,8); }
    void WriteF32(uint8_t* p, float    v, bool outBE) const { float    w = outBE?SwapFloat(v):v; memcpy(p,&w,4); }

    std::vector<uint8_t>& Physical;
    std::vector<uint8_t>& Virtual;
    bool IsBE;
};

} // namespace gtac
