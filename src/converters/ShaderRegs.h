// ShaderRegs.h - GTAConverter
//
// REAL GPU registers of the shader parameters of the 2013 format (Xbox 360).
// In Gen8 they do not exist; they are recovered as follows:
//  1) EXACT (shader, parameter) -> register table, extracted from real Xbox
//     360 files (rifle, coyote, carbonizzare...). No conflicts between files.
//  2) If the shader/parameter is not in the exact table: rule derived from
//     ShaderManager.xml (verified against the real files):
//       samplers  : the first 0, the k-th next one k+1 (0,2,3,4,5...)
//       floats <128 (vertex): same as the XML
//       floats >=160 (pixel): XML reg + 56 - XML parameter registers
//                 absent in the shader
//     It is an ESTIMATE and a warning is given in the report.
//  3) The 3 global parameters d545098c/22249c46/34fcc1f6 (regs 255/254/253,
//     value 0) are in all real shaders: they are added if missing.
#pragma once
#include <cstdint>
#include <utility>
#include <vector>

namespace gtac::gen8 {

struct ShaderRegQuery { uint32_t hash; bool isTexture; int vecCount; };
struct ShaderRegResult { uint8_t reg; bool exact; };

// Returns one register per parameter (same order as `params`).
std::vector<ShaderRegResult> AssignShaderRegs(uint32_t shaderNameHash, const std::vector<ShaderRegQuery>& params);

// Parameters (hash, register) carried by the REAL shader according to the exact table; empty if the shader is not in the table.
std::vector<std::pair<uint32_t, uint8_t>> ShaderKnownParams(uint32_t shaderNameHash);

// true if the real shader carries the 3 globals (ped ones do not).
bool ShaderHasGlobalParams(uint32_t shaderNameHash);

constexpr uint32_t kGlobalParamHash[3] = { 0xd545098cu, 0x22249c46u, 0x34fcc1f6u };
constexpr uint8_t  kGlobalParamReg[3]  = { 255, 254, 253 };

} // namespace gtac::gen8
