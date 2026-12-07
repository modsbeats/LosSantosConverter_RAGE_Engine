#include "ShaderPresets.h"
#include <algorithm>
#include <set>
namespace gtac::gen8 {
#include "ShaderPresets.inc"

const PcPreset* FindPcPreset(uint32_t fileHash) {
    const PcPreset* b = kPcPresets; const PcPreset* e = kPcPresets + sizeof(kPcPresets) / sizeof(kPcPresets[0]);
    const PcPreset* it = std::lower_bound(b, e, fileHash, [](const PcPreset& p, uint32_t h) { return p.fileHash < h; });
    return (it != e && it->fileHash == fileHash) ? it : nullptr;
}
const PcPresetParam* PcPresetParams(const PcPreset& p) { return kPcParams + p.first; }

bool IsKnownPcParam(uint32_t hash) {
    static const std::set<uint32_t> s = [] {
        std::set<uint32_t> r;
        for (const auto& p : kPcParams) r.insert(p.hash);
        return r;
    }();
    return s.count(hash) != 0;
}

static uint32_t ParamHash(const Gen8ShaderParam& p) { return p.hasHash ? p.hash : JenkinsHash([&] { std::string s = p.name; for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }()); }

bool ConformShaderToPC(Gen8Shader& sh, int* removed, int* added) {
    int rm = 0, ad = 0;
    const PcPreset* pre = FindPcPreset(sh.fileHash);
    std::vector<Gen8ShaderParam> out;
    if (!pre) {
        for (auto& p : sh.params) {
            uint32_t h = ParamHash(p);
            if (IsKnownPcParam(h)) { p.hasHash = true; p.hash = h; out.push_back(p); } else rm++;
        }
        sh.params = out;
        if (removed) *removed += rm;
        return false;
    }
    const PcPresetParam* pp = PcPresetParams(*pre);
    std::vector<bool> used(sh.params.size(), false);
    for (int i = 0; i < pre->count; i++) {
        const PcPresetParam& d = pp[i];
        int found = -1;
        for (size_t k = 0; k < sh.params.size(); k++)
            if (!used[k] && ParamHash(sh.params[k]) == d.hash && sh.params[k].isTexture == (d.sampler != 0)) { found = (int)k; break; }
        if (d.sampler) {
            if (found < 0) continue;                      // texture missing: it is not added (like fivefury/Sollumz)
            used[found] = true;
            Gen8ShaderParam p = sh.params[found]; p.hasHash = true; p.hash = d.hash; p.reg = d.reg;
            out.push_back(p);
        } else {
            Gen8ShaderParam p;
            p.isTexture = false; p.hasHash = true; p.hash = d.hash; p.reg = d.reg;
            const float* src = d.def;
            std::vector<float> all(src, src + 4 * d.nvec);
            if (found >= 0) {
                used[found] = true;
                const Gen8ShaderParam& s = sh.params[found];
                for (int k = 0; k < 4; k++) all[k] = s.vec4[k];
                for (size_t k = 0; k < s.extraVec4.size() && 4 + k < all.size(); k++) all[4 + k] = s.extraVec4[k];
            } else ad++;
            for (int k = 0; k < 4; k++) p.vec4[k] = all[k];
            p.extraVec4.assign(all.begin() + 4, all.end());
            out.push_back(p);
        }
    }
    // textures first (the XML already groups them that way, but it is guaranteed here)
    std::stable_partition(out.begin(), out.end(), [](const Gen8ShaderParam& p) { return p.isTexture; });
    for (size_t k = 0; k < used.size(); k++) if (!used[k]) rm++;
    sh.params = out;
    sh.renderBucket = pre->bucket;
    sh.nameHash = pre->nameHash;
    if (removed) *removed += rm;
    if (added) *added += ad;
    return true;
}

} // namespace gtac::gen8
