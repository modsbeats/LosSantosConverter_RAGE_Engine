// Gen8Reader.h - GTAConverter
//
// Reader of Gen8 Drawables (modern PC ydr, 64-bit pointers, EVERYTHING in the
// "system" block). It is the inverse of BuildGen8DrawableFile: the offsets of
// each struct are the same ones written by Gen8Drawable.cpp (ported from
// fivefury) and are validated against a genuine Rockstar PC ydr
// (des_vaultdoor001_skin001.ydr, 8 geometries, 11 parameters per shader).
//
// SCOPE: LOD HIGH, all models/geometries, shaders with parameters
// (hash + value or texture name), vertices decoded by the real
// VertexDeclaration. The skeleton, lights, bounds and embedded textures
// are NOT imported (a warning is given in the report).
#pragma once
#include <string>
#include <vector>
#include <cstdint>
#include "Gen8Drawable.h"

namespace gtac::gen8 {

struct ReadReport {
    std::string error;                  // empty if everything is OK
    std::vector<std::string> warnings;  // things that were omitted
    int models = 0, geometries = 0, shaders = 0;
    uint64_t vertices = 0, indices = 0;
};

bool ReadGen8Drawable(const std::vector<uint8_t>& sys, const std::vector<uint8_t>& gfx,
                      Gen8Drawable& out, ReadReport& rep);

// Base of a FragDrawable (no name/bound at the root: they are the fragment's own fields).
bool ReadGen8FragDrawable(const std::vector<uint8_t>& sys, const std::vector<uint8_t>& gfx, uint64_t rootPtr,
                          Gen8Drawable& out, ReadReport& rep);

struct Gen8DictEntry { uint32_t hash = 0; Gen8Drawable drawable; };

// Gen8 Drawable Dictionary (ydd): hashes at +0x20/+0x28, pointers to complete
// drawables (0xD0) at +0x30/+0x38.
bool ReadGen8Dictionary(const std::vector<uint8_t>& sys, const std::vector<uint8_t>& gfx,
                        std::vector<Gen8DictEntry>& out, ReadReport& rep);

// Writes a Gen8 Drawable Dictionary (ydd) with the given drawables.
std::vector<uint8_t> BuildGen8DictionaryFile(const std::vector<Gen8DictEntry>& entries, uint32_t version = 0xa5);

} // namespace gtac::gen8
