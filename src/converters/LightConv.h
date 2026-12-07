// LightConv.h - GTAConverter
// CLightAttr: Gen7 (Xbox 360 / PS3, BE) = 0x94 bytes, Gen8 (PC, LE) = 0xA8 bytes. The layouts DIFFER (verified with the
// real hw1_22_build2.xdr: 6 lights, stride 0x94, type at +0x1E). The table is the single source of truth: it is used by this
// converter and by the "CLightAttr" Def of FragConv.cpp.
// Gen7 fields without a direct counterpart (Unknown_4h/14h, ZBias, A0/A4 of Gen8) are left at 0 (ZBias = 0.1).
// ShadowBlur: float in Gen7 (+0x5C, assumed: always 0 in the samples) and byte in Gen8 (+0x44).
#pragma once
#include <cstdint>
#include <cstring>

namespace gtac::gen8 {

constexpr size_t kLight7Size = 0x94, kLight8Size = 0xA8;
constexpr size_t kLightSize = kLight8Size;   // size of the "Gen8" buffer stored by Gen8Drawable::lights

struct LightField { char k; int o7, o8, n; };   // k: '4' 32-bit words, '2' u16, '1' bytes, 'B' float(Gen7)<->byte(Gen8)
inline const LightField* LightFields(size_t& count) {
    static const LightField t[] = {
        {'4', 0x04, 0x08, 3},    // position
        {'1', 0x10, 0x18, 4},    // color RGB + flashiness
        {'4', 0x14, 0x1C, 2},    // intensity, flags
        {'2', 0x1C, 0x24, 1},    // boneId
        {'1', 0x1E, 0x26, 2},    // type, group
        {'4', 0x20, 0x28, 3},    // timeFlags, falloff, falloffExponent
        {'4', 0x2C, 0x34, 4},    // plano de culling (normal + offset)
        {'4', 0x3C, 0x48, 2},    // volumeIntensity, volumeSizeScale
        {'1', 0x44, 0x50, 4},    // outer color of the volume + hash
        {'4', 0x48, 0x54, 3},    // volOuterIntensity, coronaSize, volOuterExponent
        {'1', 0x54, 0x60, 4},    // fade distances
        {'4', 0x58, 0x68, 1},    // coronaIntensity
        {'B', 0x5C, 0x44, 1},    // shadowBlur
        {'4', 0x60, 0x64, 1},    // shadowNearClip
        {'4', 0x64, 0x70, 6},    // direction + tangent
        {'4', 0x7C, 0x88, 5},    // conos + extent
        {'4', 0x90, 0x9C, 1},    // projected texture hash
    };
    count = sizeof(t) / sizeof(t[0]);
    return t;
}

inline uint32_t LightBE32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
inline void LightPutBE32(uint8_t* p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = (uint8_t)v; }

// toG8: src = 0x94 bytes BE -> dst = 0xA8 bytes LE. Si no: src = 0xA8 LE -> dst = 0x94 BE.
inline void ConvertLight(const uint8_t* s, uint8_t* d, bool toG8) {
    memset(d, 0, toG8 ? kLight8Size : kLight7Size);
    if (toG8) { const float z = 0.1f; memcpy(d + 0x6C, &z, 4); }   // CoronaZBias by default
    size_t n; const LightField* t = LightFields(n);
    for (size_t i = 0; i < n; i++) {
        const LightField& f = t[i];
        const uint8_t* sp = s + (toG8 ? f.o7 : f.o8);
        uint8_t* dp = d + (toG8 ? f.o8 : f.o7);
        switch (f.k) {
            case '4': for (int j = 0; j < f.n; j++) {
                uint32_t v = toG8 ? LightBE32(sp + j * 4) : (uint32_t)(sp[j * 4] | (sp[j * 4 + 1] << 8) | (sp[j * 4 + 2] << 16) | ((uint32_t)sp[j * 4 + 3] << 24));
                if (toG8) { dp[j * 4] = v; dp[j * 4 + 1] = v >> 8; dp[j * 4 + 2] = v >> 16; dp[j * 4 + 3] = v >> 24; } else LightPutBE32(dp + j * 4, v);
            } break;
            case '2': if (toG8) { dp[0] = sp[1]; dp[1] = sp[0]; } else { dp[0] = sp[1]; dp[1] = sp[0]; } break;
            case '1': memcpy(dp, sp, (size_t)f.n); break;
            case 'B':
                if (toG8) { float fl; uint32_t u = LightBE32(sp); memcpy(&fl, &u, 4); int v = (fl != fl) ? 0 : (int)(fl + 0.5f); dp[0] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }
                else { float fl = (float)sp[0]; uint32_t u; memcpy(&u, &fl, 4); LightPutBE32(dp, u); }
                break;
        }
    }
}

} // namespace gtac::gen8
