// ShaderPresets.h - GTAConverter
// Table of real GTA V PC shaders (CodeWalker's ShaderManager.xml). A REAL Gen8 resource carries in each
// shader exactly the parameters of its preset (textures first, then numeric, in XML order) and in
// each entry the XML's registerIndex (byte 1). The parameters that only exist on Xbox 360/PS3 (e.g. the
// 3 "globals" 0xd545098c/0x22249c46/0x34fcc1f6) do NOT exist in the PC engine and must be removed.
#pragma once
#include <cstdint>
#include <vector>
#include <string>
#include "Gen8Drawable.h"

namespace gtac::gen8 {

struct PcPresetParam { uint32_t hash; uint8_t reg, sampler, nvec; float def[20]; };
struct PcPreset { uint32_t fileHash, nameHash; uint8_t bucket; uint16_t first, count; };

const PcPreset* FindPcPreset(uint32_t fileHash);
const PcPresetParam* PcPresetParams(const PcPreset& p);
bool IsKnownPcParam(uint32_t hash);

// Adapts the shader to what the PC engine expects. Returns false if the preset is unknown (only the unknown
// parameters are filtered). `removed`/`added` count removed/added parameters.
bool ConformShaderToPC(Gen8Shader& sh, int* removed = nullptr, int* added = nullptr);

} // namespace gtac::gen8
