// TextureDict.h - GTAConverter
// Texture dictionaries: Gen7 (xtd, Xbox 360, 2013) <-> Gen8 (ytd, PC).
// Neutral model: each texture stores its "flat" mip chain (DDS order,
// standard little endian). The Gen7 reader/writer takes care of tiling,
// swapping bytes (8in16/8in32) and placing the mips like the real editor.
#pragma once
#include <map>
#include <string>
#include <vector>
#include <cstdint>
#include "../Rsc7.h"
#include "Gen8Reader.h"
#include "Gen7Writer.h"
#include "TexModel.h"
#include "Gen8Resource.h"
#include "Gen7Builder.h"

namespace gtac::gen8 {

inline std::string LowerName(std::string s) { for (auto& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c + 32); return s; }

bool ReadGen7TexDict(const Rsc7File& f, std::vector<Gen8Texture>& out, ReadReport& rep);
bool ReadGen8TexDict(const std::vector<uint8_t>& sys, const std::vector<uint8_t>& gfx,
                     std::vector<Gen8Texture>& out, ReadReport& rep);
std::vector<uint8_t> BuildGen8TexDictFile(const std::vector<Gen8Texture>& tex, WriteReport& rep);
bool BuildGen7TexDictFile(const std::vector<Gen8Texture>& tex, gtac::Platform target,
                          gtac::Rsc7File& out, WriteReport& rep);

// Variants for textures EMBEDDED in drawables/fragments/particles (the dictionary
// goes inside the same file; different VFT and without pgBase).
bool ReadGen7TexDictAt(const gtac::Rsc7File& f, uint32_t ptr, std::vector<Gen8Texture>& out, ReadReport& rep);
bool ReadGen8TexDictAt(const std::vector<uint8_t>& sys, const std::vector<uint8_t>& gfx, uint64_t ptr,
                       std::vector<Gen8Texture>& out, ReadReport& rep);
// They write the dictionary + textures into the Builder/Writer and return the root (block / offset).
extern int g_texBudgetKB;          // total texture data budget per Gen7 dictionary (0 = no limit)
extern std::map<std::string, uint32_t> g_texUsageHint;   // name (lowercase) -> usage 20/22/23 according to the shader slot (DiffuseSampler/BumpSampler/SpecSampler) that uses it
// Creates normal (flat) / spec (mid gray) 64x64 textures for those that the sibling model's shaders reference (BumpSampler/SpecSampler) and the .ytd does not carry: without them they come out black on console.
int SynthesizeMissingMaps(std::vector<Gen8Texture>& tx, std::vector<std::string>* added = nullptr);
extern std::string g_texKeepBlob;  // if not empty: only the textures whose name appears here are kept (lowercase)
extern int g_maxTexSize;   // texture side limit for Gen7 (0 = no limit)
int WriteGen7TexDict(Builder& B, const std::vector<Gen8Texture>& tex, bool embedded, int pagesBlk, int rootBlk = -1, std::map<std::string, int>* texBlocks = nullptr, bool cell = false);
size_t WriteGen8TexDict(Gen8Writer& w, const std::vector<Gen8Texture>& tex, bool embedded, size_t pagesOff, size_t rootOff = (size_t)-1, std::map<std::string, size_t>* texOffsets = nullptr);

// DDS header + data (to extract/inspect). Empty if the format has no DDS.
std::vector<uint8_t> MakeDds(const Gen8Texture& t);

} // namespace gtac::gen8
