// Dictionary.h - GTAConverter
//
// 2013 DrawableDictionary (ydd/xdd/cdd), 32-bit layout VERIFIED with
// a_c_coyote.xdd (3 drawables) and CodeWalker DrawableDictionary:
//   +0x00 VT(raw)  +0x04 PagesInfoPtr (bytes: u32, u8, u8, u16 -> NOT swapped)
//   +0x08 u32 (0)  +0x0C u32 (1)
//   +0x10 HashesPtr  +0x14 u16 count1, u16 count2
//   +0x18 DrawablesPtr (array of pointers to Drawable)  +0x1C u16 count1, u16 count2
//   Hashes: count1 * u32.   Drawables: count1 * u32 (pointers), each one
//   points to a complete Drawable (same layout as a .ydr, see Drawable.h).
#pragma once
#include <cstdint>
#include <vector>

namespace gtac {

struct DictionaryInfo {
    bool     ok = false;
    uint32_t hashesPtr = 0, drawablesPtr = 0;
    uint16_t hashCount = 0, drawableCount = 0;
    std::vector<uint32_t> drawablePtrs; // pointers already in native value (endian-neutral)
};

// Converts the header, the hash array and the array of pointers to
// drawables (NOT the drawables themselves). Returns the list of pointers.
DictionaryInfo ConvertDictionaryHeaderInPlace(std::vector<uint8_t>& physical,
    bool sourceBE, bool targetBE);

} // namespace gtac
