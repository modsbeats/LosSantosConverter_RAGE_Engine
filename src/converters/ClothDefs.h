// ClothDefs.h - GTAConverter. Gen7 <-> Gen8 definitions shared by the Cloth Dictionary (yld/xld) and the environment cloth of the
// fragment (yft/xft): constraint, VerletCloth and ClothBridge. Layouts deduced from csb_bride.xld / uppr_000_u.yld /
// p_cloth_airdancer_s.cft (Gen7) and prop_flag_us_r.yft (Gen8), with the field names from CodeWalker (Clothes.cs).
#pragma once
#include "SMap.h"
#include <cstring>
#include <cmath>

namespace gtac::gen8::cdefs {

struct Common { int constraint, verlet, bridge; };

inline sm::Fld F(char k, int o7, int o8, int n = 1) { sm::Fld f; f.k = k; f.o7 = o7; f.o8 = o8; f.n = n; return f; }
inline sm::Fld FL(int o7, int o8, int esz, int ew, int def = -1) { sm::Fld f; f.k = 'L'; f.o7 = o7; f.o8 = o8; f.esz = esz; f.ew = ew; f.def = def; return f; }

inline Common AddCommon(sm::Registry& R) {
    using namespace sm;
    Common I{};
    { // Verlet constraint (16 bytes in both): 2 x u16 + 3 x f32
        Def d; d.name = "ClothConstraint"; d.size7 = d.size8 = 16;
        d.f = { F('2', 0, 0, 2), F('4', 4, 4, 3) };
        I.constraint = R.Add(d);
    }
    { // VerletCloth (G7 0xF0 / G8 0x180)
        Def d; d.name = "VerletCloth"; d.size7 = 0xF0; d.size8 = 0x180;
        const uint8_t v7[4] = { 0x4c, 0x33, 0x8b, 0x00 }; memcpy(d.v7, v7, 4); d.v8 = 0x4062cf68;
        d.f.push_back(F('V', 0, 0));
        // Gen7: +0x10 sphere (center + radius), +0x20 BBMin, +0x30 BBMax (p_cloth_airdancer_s.cft); Gen8: +0x30 BBMin, +0x40 BBMax (prop_flag_us_r.yft)
        d.f.push_back(F('4', 0x20, 0x30, 3));          // BBMin
        d.f.push_back(F('4', 0x30, 0x40, 3));          // BBMax
        d.f.push_back(F('4', 0x10, -1, 4));            // sphere (Gen7 only)
        Fld u = F('U', 0x40, 0x50); const uint8_t e7[4] = { 0xc0, 0x3a, 0x8b, 0x00 }; memcpy(u.v7, e7, 4); u.v8 = 0x4062d7e8; d.f.push_back(u);
        d.f.push_back(FL(0x50, 0x70, 16, 4));          // vertices (vec4)
        d.f.push_back(FL(0x58, 0x80, 16, 4));          // vertices (vec4)
        d.f.push_back(F('4', 0x6C, 0xA8, 2));          // 9999.0f x2
        d.f.push_back(F('4', 0x94, 0xE8));
        d.f.push_back(F('4', 0x98, 0xEC));             // number of constraints
        d.f.push_back(F('4', 0x9C, 0xF0));             // number of vertices
        d.f.push_back(F('2', 0xA4, 0xF8, 2));
        d.f.push_back(FL(0xAC, 0x100, 16, 4, I.constraint));   // constraints (second list, Constraints2 in CodeWalker)
        d.f.push_back(FL(0xB4, 0x110, 16, 4, I.constraint));   // constraints
        d.f.push_back(FL(0xC4, 0x130, 4, 4));          // reserve (n=0, cap=16)
        d.f.push_back(FL(0x88, 0x140, 4, 4));
        d.f.push_back(F('4', 0xDC, 0x158));
        d.f.push_back(F('R', 0xE0, 0x15C, 4));
        // 0xCC (second list) and 0x80 (f32 1.0) have no known counterpart in Gen8
        I.verlet = R.Add(d);
    }
    { // ClothBridge (G7 0xB0 / G8 0x140)
        Def d; d.name = "ClothBridge"; d.size7 = 0xB0; d.size8 = 0x140;
        const uint8_t v7[4] = { 0x0c, 0x3d, 0x8a, 0x00 }; memcpy(d.v7, v7, 4); d.v8 = 0x4060f1a0;
        d.f.push_back(F('V', 0, 0));
        d.f.push_back(F('4', 8, 0x10));                // number of vertices
        d.f.push_back(FL(0x18, 0x20, 4, 4));
        d.f.push_back(FL(0x38, 0x60, 4, 4));
        d.f.push_back(FL(0x58, 0xA0, 4, 4));
        d.f.push_back(FL(0x78, 0xE0, 2, 2));
        d.f.push_back(FL(0x9C, 0x128, 4, 4));
        I.bridge = R.Add(d);
    }
    return I;
}


// Gen7-only fields of the VerletCloth (bounding sphere at +0x10, f32 1.0 at +0x80 and second reserve list at +0xCC/+0xD0),
// derived from the Gen8 box (+0x30 / +0x40) and from the lists +0x148 / +0x14A. `C` = Conv, `D` = Dst7, `h` = already converted Gen7 block.
template <class C, class D> inline void VerletExtrasG7(C& c, D& dst, int h, uint64_t p) {
    const uint8_t* s = c.At(p, 0x180);
    auto f32 = [&](size_t o) { uint32_t a = (uint32_t)s[o] | (uint32_t)s[o + 1] << 8 | (uint32_t)s[o + 2] << 16 | (uint32_t)s[o + 3] << 24; float v; memcpy(&v, &a, 4); return v; };
    float mn[3], mx[3];
    for (int k = 0; k < 3; k++) { mn[k] = f32(0x30 + 4 * k); mx[k] = f32(0x40 + 4 * k); }
    float cen[3], r2 = 0;
    for (int k = 0; k < 3; k++) { cen[k] = 0.5f * (mn[k] + mx[k]); float e = 0.5f * (mx[k] - mn[k]); r2 += e * e; }
    float out[4] = { cen[0], cen[1], cen[2], std::sqrt(r2) };
    uint8_t be[16];
    for (int k = 0; k < 4; k++) { uint32_t u; memcpy(&u, &out[k], 4); be[4 * k] = u >> 24; be[4 * k + 1] = u >> 16; be[4 * k + 2] = u >> 8; be[4 * k + 3] = u; }
    dst.Write(h, 0x10, be, 16);
    const uint8_t one[4] = { 0x3f, 0x80, 0, 0 }; dst.Write(h, 0x80, one, 4);
    uint16_t n = (uint16_t)(s[0x148] | s[0x149] << 8), cap = (uint16_t)(s[0x14A] | s[0x14B] << 8);
    if (cap) {
        int b2 = dst.Alloc(((size_t)cap * 4 + 15) & ~(size_t)15, 16);
        dst.Ptr(h, 0xCC, b2, 0);
        const uint8_t nc[4] = { (uint8_t)(n >> 8), (uint8_t)n, (uint8_t)(cap >> 8), (uint8_t)cap }; dst.Write(h, 0xD0, nc, 4);
    }
}

} // namespace gtac::gen8::cdefs
