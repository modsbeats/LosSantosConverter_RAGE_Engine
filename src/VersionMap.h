// VersionMap.h - GTAConverter
//
// The Version field of the RSC7 header does NOT only change endianness between platforms:
// for several families it is a different number on PC/new generation (Gen8) and on
// the original 2013 game (Xbox 360 / PS3), because Rockstar changed the internal
// layout. E.g.: drawable 0xA5 (PC) <-> 0xA4 (X360/PS3).
// Values verified against real files (see the user's VersionMap.cs).
// Version = (nibble of the system block << 4) | nibble of the graphics block, and
// those nibbles also travel in bits 28-31 of FlagsPhys/FlagsVirt.
#pragma once
#include <cstdint>
#include <string>
#include <cstring>
#include "Endian.h"
#include "Rsc7.h"

namespace gtac {

struct VersionPair { const char* family; uint32_t pc; uint32_t legacy; };

inline constexpr VersionPair kVersionMap[] = {
    {"dd", 0xA5, 0xA4}, {"dr", 0xA5, 0xA4}, {"td", 0x0D, 0x0D}, {"ft", 0xA2, 0xA0},
    {"bn", 0x2B, 0x2A}, {"nv", 0x02, 0x02}, {"typ", 0x02, 0x02}, {"cd", 0x2E, 0x2D},
    {"map", 0x02, 0x02}, {"mt", 0x02, 0x02}, {"vr", 0x01, 0x01}, {"ld", 0x08, 0x08},
    {"pt", 0x44, 0x44}, {"mf", 0x00, 0x00}, {"nd", 0x01, 0x01}, {"wr", 0x01, 0x01},
    {"bd", 0x2B, 0x2A}, {"sc", 0x0C, 0x0C}, {"ed", 0x19, 0x19}, {"fd", 0x04, 0x04},
};

// `ext` = extension with or without dot (ydr, xdr, cdr...): the family is what
// remains after removing the first platform letter.
inline uint32_t RemapVersion(const std::string& ext, uint32_t sourceVersion, Platform source,
                             Platform target, bool* known = nullptr) {
    if (known) *known = false;
    std::string e = ext;
    for (auto& c : e) c = (char)tolower((unsigned char)c);
    if (!e.empty() && e[0] == '.') e = e.substr(1);
    if (e.size() < 2) return sourceVersion;
    std::string fam = e.substr(1);
    bool srcPc = source == Platform::PC, dstPc = target == Platform::PC;
    if (srcPc == dstPc) return sourceVersion;
    for (const auto& r : kVersionMap) {
        if (fam != r.family) continue;
        if (srcPc && sourceVersion == r.pc) { if (known) *known = true; return r.legacy; }
        if (!srcPc && sourceVersion == r.legacy) { if (known) *known = true; return r.pc; }
        return sourceVersion;
    }
    return sourceVersion;
}

// Applies the version to the header and to the high nibbles of the flags.
inline void SetHeaderVersion(Rsc7File& f, uint32_t v) {
    f.Header.Version = v;
    f.Header.FlagsPhys = (f.Header.FlagsPhys & 0x0FFFFFFFu) | (((v >> 4) & 0xFu) << 28);
    f.Header.FlagsVirt = (f.Header.FlagsVirt & 0x0FFFFFFFu) | ((v & 0xFu) << 28);
}

} // namespace gtac
