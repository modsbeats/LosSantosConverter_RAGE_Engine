// ShaderRegs.cpp - GTAConverter
#include "ShaderRegs.h"
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace gtac::gen8 {
namespace {
struct ShaderRegExact { uint32_t shader, param; uint8_t reg; };
struct ShaderRegXml { uint32_t shader, param; int16_t reg; uint8_t vec; uint8_t sampler; };
struct ShaderRegAlias { uint32_t from, to; };
#include "ShaderRegs.inc"

uint32_t Canon(uint32_t h) {
    for (const auto& a : kShaderRegAlias) if (a.from == h) return a.to;
    return h;
}
} // namespace

bool ShaderHasGlobalParams(uint32_t h) {
    uint32_t c = Canon(h);
    for (uint32_t x : kShaderNoGlobals) if (x == c) return false;
    return true;
}

std::vector<std::pair<uint32_t, uint8_t>> ShaderKnownParams(uint32_t nameHash) {
    const uint32_t canon = Canon(nameHash);
    std::vector<std::pair<uint32_t, uint8_t>> v;
    for (const auto& e : kShaderRegExact) if (e.shader == canon) v.push_back({ e.param, e.reg });
    return v;
}

std::vector<ShaderRegResult> AssignShaderRegs(uint32_t nameHash, const std::vector<ShaderRegQuery>& params) {
    const uint32_t canon = Canon(nameHash);
    std::vector<ShaderRegResult> out(params.size(), ShaderRegResult{0, false});

    std::unordered_map<uint32_t, uint8_t> exact;
    for (const auto& e : kShaderRegExact) if (e.shader == canon) exact[e.param] = e.reg;
    std::unordered_map<uint32_t, const ShaderRegXml*> xml;
    for (const auto& x : kShaderRegXml) if (x.shader == canon) xml[x.param] = &x;
    std::unordered_set<uint32_t> present;
    for (auto& p : params) present.insert(p.hash);

    int samplerIdx = 0;
    int fallback = 207; // for parameters that not even the XML knows
    for (size_t i = 0; i < params.size(); i++) {
        const auto& p = params[i];
        auto ex = exact.find(p.hash);
        int samplerPos = p.isTexture ? samplerIdx++ : -1;
        if (ex != exact.end()) { out[i] = { ex->second, true }; continue; }
        if (p.isTexture) { out[i] = { (uint8_t)(samplerPos == 0 ? 0 : samplerPos + 1), false }; continue; }
        auto xi = xml.find(p.hash);
        if (xi == xml.end()) { out[i] = { (uint8_t)fallback, false }; fallback -= std::max(1, p.vecCount); continue; }
        int x = xi->second->reg;
        if (x < 128) { out[i] = { (uint8_t)x, false }; continue; }
        int absent = 0;
        for (const auto& o : kShaderRegXml) {
            if (o.shader != canon || o.sampler || o.reg < 160 || o.reg >= x) continue;
            if (!present.count(o.param)) absent += o.vec;
        }
        out[i] = { (uint8_t)std::clamp(x + 56 - absent, 0, 252), false };
    }
    return out;
}

} // namespace gtac::gen8
