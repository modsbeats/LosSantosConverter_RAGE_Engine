// FragConv.cpp - GTAConverter. Ver FragConv.h.
#include "FragConv.h"
#include "LightConv.h"
#include "SMap.h"
#include "SMapDst8.h"
#include "SMapDst7.h"
#include "Gen7Writer.h"
#include "Gen7Builder.h"
#include "Gen8Reader.h"
#include "BoundsConv.h"
#include "ClothDefs.h"
#include "Gen8Drawable.h"
#include "Gen7Reader.h"
#include "../Endian.h"
#include <cstring>
#include <cmath>
#include <map>

namespace gtac::gen8 {
namespace {
using namespace sm;

Fld mk(char k, int o7, int o8, int n = 1) { Fld f; f.k = k; f.o7 = o7; f.o8 = o8; f.n = n; return f; }
Fld mkL(char k, int o7, int o8, int esz, int ew, int def = -1, int cf = -1) { Fld f; f.k = k; f.o7 = o7; f.o8 = o8; f.esz = esz; f.ew = ew; f.def = def; f.cf = cf; return f; }
Fld mkP(char k, int o7, int o8, int def) { Fld f; f.k = k; f.o7 = o7; f.o8 = o8; f.def = def; return f; }
Fld mkF(int o7, int o8, int n, uint32_t rep) { Fld f; f.k = 'F'; f.o7 = o7; f.o8 = o8; f.n = n; f.v8 = rep; return f; }
Fld mkH(int o7, int o8, int hook) { Fld f; f.k = 'H'; f.o7 = o7; f.o8 = o8; f.hook = hook; return f; }
void vft(Def& d, uint32_t v7, uint32_t v8) { d.v7[0] = v7 >> 24; d.v7[1] = v7 >> 16; d.v7[2] = v7 >> 8; d.v7[3] = v7; d.v8 = v8; d.f.push_back(mk('V', 0, 0)); }
int add(Def& d, Fld f) { d.f.push_back(f); return (int)d.f.size() - 1; }

enum Hk { H_BOUND, H_EVT, H_FRAG, H_JOINT, H_NAMES, H_XF, H_BONETR, H_VGLASS, H_UNSUP, H_MORPH, H_TUNING, H_VERLET };

struct Ids { int light, verletRaw, verlet, bridge, morph, cctrl, envcloth, bound, evt, frag, fragTail, j1, j3, joint, art, group, arch, child, lod, lodGroup, xf, boneTr, vglass, root; };

Ids Build(Registry& R) {
    Ids I{};
    auto hookDef = [&](const char* n, int hook) { Def d; d.name = n; d.hook = hook; return R.Add(d); };
    I.bound = hookDef("Bound", H_BOUND);
    I.evt = hookDef("EventSet", H_EVT);
    I.frag = hookDef("FragDrawable", H_FRAG);
    I.joint = hookDef("PhysJoint", H_JOINT);
    I.xf = hookDef("FragPhysTransforms", H_XF);
    I.boneTr = hookDef("FragBoneTransforms", H_BONETR);
    { // CLightAttr: 0x94 (Gen7) / 0xA8 (Gen8); table shared with LightConv.h
        Def d; d.name = "CLightAttr"; d.size7 = (int)kLight7Size; d.size8 = (int)kLight8Size;
        size_t nf; const LightField* lf = LightFields(nf);
        for (size_t i = 0; i < nf; i++) d.f.push_back(mk(lf[i].k, lf[i].o7, lf[i].o8, lf[i].n));
        d.tmpl8.assign(d.size8, 0); { float z = 0.1f; memcpy(&d.tmpl8[0x6C], &z, 4); }   // CoronaZBias
        I.light = R.Add(d); }
    I.vglass = hookDef("VehicleGlassWindows", H_VGLASS);
    { auto C = cdefs::AddCommon(R); I.verletRaw = C.verlet; I.bridge = C.bridge;
      Def& v = R.defs[(size_t)C.verlet];
      v.tmpl8.assign(v.size8, 0); { uint32_t mx = 0x7f7fffffu, mn = 0xff7fffffu; memcpy(&v.tmpl8[0x3C], &mx, 4); memcpy(&v.tmpl8[0x4C], &mn, 4); }   // AABB w (yft only)
      // The environment cloth uses other Gen8 classes than the character cloth (vfts of prop_flag_us_r.yft); the Gen7 vfts are the same
      R.defs[(size_t)C.bridge].v8 = 0x4060d180u; v.v8 = 0x4062af48u;
      for (auto& fl : v.f) if (fl.k == 'U') fl.v8 = 0x4062b7b8u;
      I.verlet = hookDef("VerletClothWrap", H_VERLET); }
    { // MorphController (G7 0x20 / G8 0x40): just a pointer to an array of 48 null pointers
        Def d; d.name = "MorphController"; d.size7 = 0x20; d.size8 = 0x40; vft(d, 0x1cdb8900, 0x406043f8);
        d.f.push_back(mkH(0xC, 0x18, H_MORPH));
        I.morph = R.Add(d); }
    { // ClothController base (G7 0x50 / G8 0x80); same offsets as CharacterClothController up to the name
        Def d; d.name = "ClothController"; d.size7 = 0x50; d.size8 = 0x80; vft(d, 0x3c3f8a00, 0x4060bb38);
        d.f.push_back(mkP('P', 0x8, 0x10, I.bridge)); d.f.push_back(mkP('P', 0xC, 0x18, I.morph));
        d.f.push_back(mkP('P', 0x10, 0x20, I.verlet)); d.f.push_back(mkP('P', 0x14, 0x28, I.verlet)); d.f.push_back(mkP('P', 0x18, 0x30, I.verlet));
        d.f.push_back(mk('4', 0x28, 0x50)); d.f.push_back(mk('1', 0x30, 0x58, 28)); d.f.push_back(mk('4', 0x4C, 0x7C));
        I.cctrl = R.Add(d); }
    { // EnvironmentCloth (G7 0x50 / G8 0x80)
        Def d; d.name = "EnvironmentCloth"; d.size7 = 0x50; d.size8 = 0x80; vft(d, 0xa4dc8900, 0x406045f8);
        d.tmpl7.assign(0x50, 0); { uint32_t t = 0xFFFFFFFFu; memcpy(&d.tmpl7[0x1C], &t, 4); }   // value from p_cloth_airdancer_s.cft
        d.f.push_back(mkH(0x8, 0x10, H_TUNING));
        d.f.push_back(mkP('P', 0xC, 0x18, I.frag)); d.f.push_back(mkP('P', 0x14, 0x28, I.cctrl));
        d.f.push_back(mk('4', 0x1C, -1));
        int cnt = add(d, mk('2', 0x44, 0x68, 2));
        d.f.push_back(mkL('A', 0x40, 0x60, 4, 4, -1, cnt));
        d.f.push_back(mk('4', 0x4C, 0x78));
        I.envcloth = R.Add(d); }
    { // tail of the FragDrawable (G7 0xF0 / G8 0x150): applied over the already written base
        Def d; d.name = "FragDrawableTail"; d.size7 = 0xF0; d.size8 = 0x150;
        d.f.push_back(mk('4', 0x80, 0xB0, 16));                       // FragMatrix
        d.f.push_back(mkP('P', 0xC0, 0xF0, I.bound));                 // bound (no propietario)
        d.f.push_back(mkP('M', 0xC4, 0xF8, I.bound));                 // bounds extra (n/cap en +0xC8)
        int cnt = add(d, mk('2', 0xD0, 0x110));                       // number of matrices
        d.f.push_back(mkL('A', 0xCC, 0x108, 64, 4, -1, cnt));         // matrices
        d.f.push_back(mk('R', 0xD2, 0x112, 2));
        d.f.push_back(mk('z', 0xD4, 0x118)); d.f.push_back(mk('z', 0xD8, 0x120)); d.f.push_back(mk('z', 0xDC, 0x128));
        d.f.push_back(mk('S', 0xE0, 0x130));                          // skeleton name
        I.fragTail = R.Add(d);
    }
    { Def d; d.name = "Joint1Dof"; d.size7 = 0xA0; d.size8 = 0xB0; vft(d, 0xa03e8b00, 0x4062BCB0);
      d.f.push_back(mk('4', 8, 0x10)); d.f.push_back(mk('R', 0xC, 0x14, 4)); d.f.push_back(mkF(0x10, 0x20, 32, 0x3f800000)); d.f.push_back(mk('4', 0x90, 0xA0, 4)); I.j1 = R.Add(d); }
    { Def d; d.name = "Joint3Dof"; d.size7 = 0xE0; d.size8 = 0xF0; vft(d, 0x4c3e8b00, 0x4062BC40);
      d.f.push_back(mk('4', 8, 0x10)); d.f.push_back(mk('R', 0xC, 0x14, 4)); d.f.push_back(mkF(0x10, 0x20, 32, 0x3f800000)); d.f.push_back(mk('4', 0x90, 0xA0, 4));
      d.f.push_back(mk('4', 0xA0, 0xB0)); d.f.push_back(mk('R', 0xA4, 0xB4, 4)); d.f.push_back(mk('4', 0xA8, 0xB8, 14)); I.j3 = R.Add(d); }
    { Def d; d.name = "ArticulatedBody"; d.size7 = 0x90; d.size8 = 0xB0; vft(d, 0xb83b8b00, 0x4062B8F8);
      d.f.push_back(mk('4', 0x08, 0x10, 26));
      int nl = add(d, mk('1', 0x74, 0x88)); int nj = add(d, mk('1', 0x75, 0x89));
      d.f.push_back(mkL('Q', 0x6C, 0x78, 4, 4, I.joint, nj));
      d.f.push_back(mkL('A', 0x70, 0x80, 16, 4, -1, nl));
      d.f.push_back(mk('R', 0x76, 0x8A, 22)); d.f.push_back(mk('R', 0x8C, 0xA0, 1));
      I.art = R.Add(d); }
    { Def d; d.name = "FragPhysTypeGroup"; d.size7 = 0xB0; d.size8 = 0xB0;
      // +0/+4 (Gen7) and +0..+0xF (Gen8) are uninitialized padding (in polmav.yft it contains garbage): they are written as zero
      d.f.push_back(mk('4', 0x08, 0x10, 15)); d.f.push_back(mk('R', 0x44, 0x4C, 8)); d.f.push_back(mk('4', 0x4C, 0x54, 11));
      d.f.push_back(mk('R', 0x78, 0x80, 40)); d.f.push_back(mk('4', 0xA0, 0xA8, 1));   // +0xA4 (Gen8 +0xAC) is 0 in all the real xft files (the mod yft files carry 1.0)
      I.group = R.Add(d); }
    { Def d; d.name = "PhArchetypeDamp"; d.size7 = 0xC0; d.size8 = 0xE0; vft(d, 0xac2c8b00, 0x4062A988);
      d.f.push_back(mk('4', 8, 0x10)); d.f.push_back(mk('S', 0xC, 0x18)); d.f.push_back(mkP('P', 0x10, 0x20, I.bound));
      d.f.push_back(mk('4', 0x14, 0x28, 2)); d.f.push_back(mk('2', 0x1C, 0x30, 2));
      d.f.push_back(mk('4', 0x20, 0x34)); d.f.push_back(mk('4', 0x24, 0x38));
      d.f.push_back(mk('4', 0x28, 0x40, 6)); d.f.push_back(mk('4', 0x40, 0x60, 32));
      I.arch = R.Add(d); }
    { Def d; d.name = "FragPhysTypeChild"; d.size7 = 0xC0; d.size8 = 0x100; vft(d, 0xd4e48900, 0x40604F10);
      d.f.push_back(mk('4', 4, 8, 2)); d.f.push_back(mk('R', 0xC, 0x10, 2)); d.f.push_back(mk('2', 0xE, 0x12)); d.f.push_back(mk('4', 0x10, 0x14));
      d.f.push_back(mkP('P', 0x90, 0xA0, I.frag)); d.f.push_back(mkP('P', 0x94, 0xA8, I.frag));
      d.f.push_back(mkP('P', 0x98, 0xB0, I.evt)); d.f.push_back(mkP('P', 0x9C, 0xB8, I.evt));
      d.f.push_back(mkP('P', 0xA0, 0xC0, I.evt)); d.f.push_back(mkP('P', 0xA4, 0xC8, I.evt));
      d.f.push_back(mk('z', 0xA8, 0xD0)); d.f.push_back(mk('z', 0xAC, 0xD8)); d.f.push_back(mk('z', 0xB0, 0xE0));
      I.child = R.Add(d); }
    { Def d; d.name = "FragPhysicsLOD"; d.size7 = 0xF0; d.size8 = 0x130; vft(d, 0x3ccd8900, 0x406036D8);
      d.f.push_back(mk('4', 8, 0x10)); d.f.push_back(mk('4', 0xC, 0x14, 3));
      int c1 = add(d, mk('1', 0xDC, 0x118)); int c2 = add(d, mk('1', 0xDD, 0x119)); int cg = add(d, mk('1', 0xDE, 0x11A));
      add(d, mk('1', 0xDF, 0x11B)); add(d, mk('1', 0xE0, 0x11C)); add(d, mk('1', 0xE1, 0x11D));
      int cc = add(d, mk('1', 0xE2, 0x11E)); add(d, mk('1', 0xE3, 0x11F));
      d.f.push_back(mkP('P', 0x18, 0x20, I.art));
      d.f.push_back(mkL('A', 0x1C, 0x28, 4, 4, -1, cc));
      d.f.push_back(mk('4', 0x20, 0x30, 36));
      d.f.push_back(mkH(0xB0, 0xC0, H_NAMES));
      d.f.push_back(mkL('Q', 0xB4, 0xC8, 4, 4, I.group, cg));
      d.f.push_back(mkL('Q', 0xB8, 0xD0, 4, 4, I.child, cc));
      d.f.push_back(mkP('P', 0xBC, 0xD8, I.arch)); d.f.push_back(mkP('P', 0xC0, 0xE0, I.arch)); d.f.push_back(mkP('P', 0xC4, 0xE8, I.bound));
      d.f.push_back(mkL('A', 0xC8, 0xF0, 16, 4, -1, cc)); d.f.push_back(mkL('A', 0xCC, 0xF8, 16, 4, -1, cc));
      d.f.push_back(mkP('P', 0xD0, 0x100, I.xf));
      d.f.push_back(mkL('A', 0xD4, 0x108, 1, 1, -1, c1)); d.f.push_back(mkL('A', 0xD8, 0x110, 1, 1, -1, c2));
      d.f.push_back(mk('z', 0xE4, 0x120)); d.f.push_back(mk('z', 0xE8, 0x128));
      I.lod = R.Add(d); }
    { Def d; d.name = "FragPhysicsLODGroup"; d.size7 = 0x20; d.size8 = 0x30; vft(d, 0x24cd8900, 0x406036B0);
      d.f.push_back(mkP('P', 8, 0x10, I.lod)); d.f.push_back(mkP('P', 0xC, 0x18, I.lod)); d.f.push_back(mkP('P', 0x10, 0x20, I.lod));
      d.f.push_back(mk('z', 0x14, 0x28));
      I.lodGroup = R.Add(d); }
    { Def d; d.name = "FragType"; d.size7 = 0xB0; d.size8 = 0x130; vft(d, 0x345b8100, 0x40571138);
      d.f.push_back(mk('4', 0x10, 0x20, 4));
      d.f.push_back(mkP('P', 0x20, 0x30, I.frag));
      int ne = add(d, mk('4', 0x2C, 0x48));
      d.f.push_back(mkL('Q', 0x24, 0x38, 4, 4, I.frag, ne));
      d.f.push_back(mkL('Q', 0x28, 0x40, 4, 4, -1, ne));
      d.f.push_back(mk('4', 0x30, 0x4C));
      d.f.push_back(mkP('P', 0x34, 0x50, I.child));
      d.f.push_back(mk('S', 0x38, 0x58));
      d.f.push_back(mkP('M', 0x3C, 0x60, I.envcloth)); d.f.push_back(mkH(0x44, 0x70, H_UNSUP));      // environment / character cloth (the latter not supported)
      d.f.push_back(mk('8', 0x4C, 0x80));
      d.f.push_back(mkP('P', 0x54, 0x88, I.evt)); d.f.push_back(mk('z', 0x58, 0x90)); d.f.push_back(mk('z', 0x5C, 0x98)); d.f.push_back(mk('z', 0x60, 0xA0));
      d.f.push_back(mkP('P', 0x64, 0xA8, I.boneTr));
      d.f.push_back(mk('z', 0x68, 0xB0)); d.f.push_back(mk('z', 0x6C, 0xB8));
      d.f.push_back(mk('R', 0x70, 0xC0, 4)); d.f.push_back(mk('2', 0x74, 0xC4)); d.f.push_back(mk('4', 0x78, 0xC8, 4));
      d.f.push_back(mk('R', 0x88, 0xD8, 4));
      d.f.push_back(mkH(0x8C, 0xE0, H_UNSUP));                                                // glass panels
      d.f.push_back(mk('z', 0x90, 0xE8));
      d.f.push_back(mkP('P', 0x94, 0xF0, I.lodGroup));
      d.f.push_back(mkP('P', 0x98, 0xF8, I.frag));                                            // drawable de cloth
      d.f.push_back(mk('z', 0x9C, 0x100));
      d.f.push_back(mkL('L', 0xA0, 0x110, 0x94, 4, I.light));                                 // lights (CLightAttr; Gen7 layout verified with hw1_22_build2.xdr)
      d.f.push_back(mkP('P', 0xA8, 0x120, I.vglass)); d.f.push_back(mk('z', 0xAC, 0x128));
      I.root = R.Add(d); }
    return I;
}

uint32_t BE32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
uint16_t BE16(const uint8_t* p) { return (uint16_t)((p[0] << 8) | p[1]); }
void PutLE32(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
void PutLE16(uint8_t* p, uint16_t v) { p[0] = v; p[1] = v >> 8; }
void Sw32(const uint8_t* s, uint8_t* d, size_t words) { for (size_t i = 0; i < words; i++) PutLE32(d + i * 4, BE32(s + i * 4)); }

} // namespace

bool ConvertFragGen7ToGen8(const gtac::Rsc7File& f, std::vector<uint8_t>& outFile, std::vector<std::string>& warnings, std::string& err) {
    if (f.SourcePlatform == gtac::Platform::PC) { err = "Fragment Type: the source is already PC."; return false; }
    try {
        Gen8Writer w(0x130);
        Dst8 dst(w);
        dst.Add(0);
        size_t pagesOff = w.Alloc(0x10, 16);
        Registry R;
        Ids I = Build(R);
        ReadReport brep;
        BoundCache bc;
        std::map<uint32_t, size_t> skelMap;
        uint64_t mainSG = 0;
        std::vector<std::string> warns;
        Conv* pc = nullptr;
        Conv conv(R, true, f.Physical, dst);
        pc = &conv;
        auto warnOnce = [&](const std::string& s) { for (auto& x : warns) if (x == s) return; warns.push_back(s); };

        conv.AddHook([&](Conv&, uint64_t p, const uint8_t*) -> int {            // H_BOUND
            if (!p) return -1;
            auto n = ReadGen7BoundAt(f, (uint32_t)p, brep, &bc);
            if (!n) { warnOnce("Bound not readable: " + brep.error); return -1; }
            return dst.Add(WriteGen8BoundInto(w, *n, &bc));
        });
        conv.AddHook([&](Conv&, uint64_t p, const uint8_t*) -> int {            // H_EVT (Gen7 -> Gen8): empty fragEventSet (0x20 B in Gen7 -> 0x30 B in Gen8)
            if (!p) return -1;
            int h = dst.Alloc(0x30, 16);
            static const uint8_t v[8] = { 0xA8, 0x48, 0x60, 0x40, 1, 0, 0, 0 };   // vft de CodeWalker (FragPhysEvtSet) y +4 = 1
            dst.Write(h, 0, v, 8);
            return h;
        });
        conv.AddHook([&](Conv& c, uint64_t p, const uint8_t*) -> int {          // H_FRAG
            if (!p) return -1;
            const uint8_t* s7 = c.At(p, 0xF0);
            Gen8Drawable d; ReadReport rr;
            if (!ReadGen7FragDrawable(f, (size_t)(p & 0x0FFFFFFF), d, rr)) throw std::runtime_error("FragDrawable: " + rr.error);
            for (auto& x : rr.warnings) warnOnce(x);
            uint32_t skelPtr = BE32(s7 + 0xC);
            bool shared = skelPtr && skelMap.count(skelPtr);
            if (shared) d.hadSkeleton = false;
            d.noShaderGroup = BE32(s7 + 8) == 0;
            size_t skelOut = 0;
            size_t r = WriteGen8FragDrawable(w, d, &skelOut);
            if (!shared && skelPtr && skelOut) skelMap[skelPtr] = skelOut;
            int h = dst.Add(r);
            if (shared) w.PackU64(r + 0x18, Gen8Writer::SYS_TAG | (uint64_t)skelMap[skelPtr]);
            c.StructOverlay(I.fragTail, p, h, 0xA8, 0x150);
            if (d.noShaderGroup) {                                               // the child shares the ShaderGroup of the main drawable
                // +0x128 stays NULL: the real carbonizzare.yft (game) leaves it at 0 in children without ShaderGroup; the game resolves it at runtime.
                // (Writing the main ShaderGroup here shared it as its own -> double free when unloading the vehicle.)
            } else if (!mainSG && w.Data().size() >= r + 0x18) { memcpy(&mainSG, w.Data().data() + r + 0x10, 8); }
            return h;
        });
        conv.AddHook([&](Conv& c, uint64_t p, const uint8_t*) -> int {          // H_JOINT
            if (!p) return -1;
            uint32_t v = BE32(c.At(p, 4));
            if (v == 0xa03e8b00u) return c.Struct(I.j1, p);
            if (v == 0x4c3e8b00u) return c.Struct(I.j3, p);
            throw std::runtime_error("Joint of unknown type (VFT 0x" + std::to_string(v) + ")");
        });
        conv.AddHook([&](Conv& c, uint64_t p, const uint8_t* par) -> int {      // H_NAMES
            if (!p) return -1;
            size_t n = par[0xDE];
            const uint8_t* a = c.At(p, n * 4);
            int arr = dst.Alloc(((n + 1) * 8 + 15) & ~(size_t)15, 16);
            for (size_t i = 0; i < n; i++) {
                uint32_t np = BE32(a + i * 4);
                int g = c.Struct(I.group, np - 0x78);                           // the name lives inside the group (+0x78 / +0x80)
                dst.Ptr(arr, i * 8, g, 0x80);
            }
            return arr;
        });
        conv.AddHook([&](Conv& c, uint64_t p, const uint8_t*) -> int {          // H_XF
            if (!p) return -1;
            const uint8_t* s = c.At(p, 0x10);
            uint32_t n = BE32(s + 8);
            const uint8_t* m = c.At(p + 0x10, (size_t)n * 64);
            std::vector<uint8_t> b(0x20 + (size_t)n * 64, 0);
            PutLE32(&b[0], 0x40600810u); PutLE32(&b[4], 1); PutLE32(&b[0x10], n);
            Sw32(m, &b[0x20], (size_t)n * 16);
            int h = dst.Alloc((b.size() + 15) & ~(size_t)15, 16);
            dst.Write(h, 0, b.data(), b.size());
            return h;
        });
        conv.AddHook([&](Conv& c, uint64_t p, const uint8_t*) -> int {          // H_BONETR
            if (!p) return -1;
            const uint8_t* s = c.At(p, 0x20);
            size_t n = s[0x10];
            const uint8_t* m = c.At(p + 0x20, n * 0x30);
            std::vector<uint8_t> b(0x20 + n * 0x30, 0);
            b[0x10] = s[0x10]; b[0x11] = s[0x11]; b[0x12] = s[0x12];
            memcpy(&b[0x20], m, n * 0x30);                                  // the bone matrices already come in little-endian in the Xbox dump
            int h = dst.Alloc((b.size() + 15) & ~(size_t)15, 16);
            dst.Write(h, 0, b.data(), b.size());
            return h;
        });
        conv.AddHook([&](Conv& c, uint64_t p, const uint8_t*) -> int {          // H_VGLASS
            if (!p) return -1;
            const uint8_t* s = c.At(p, 0x10);
            uint32_t total = BE32(s + 8);
            const uint8_t* src = c.At(p, total);
            std::vector<uint8_t> b(src, src + total);
            auto s32 = [&](size_t o) { if (o + 4 <= total) PutLE32(&b[o], BE32(src + o)); };
            auto s16 = [&](size_t o) { if (o + 2 <= total) PutLE16(&b[o], BE16(src + o)); };
            s32(0); s16(4); s16(6); s32(8);
            size_t cnt = BE16(src + 6), pairs = cnt + (cnt & 1);
            for (size_t i = 0; i < pairs; i++) { s32(0xC + i * 8); s32(0x10 + i * 8); }
            s32(0xC + pairs * 8);
            for (size_t i = 0; i < cnt; i++) {
                size_t o = BE32(src + 0x10 + i * 8);
                if (o + 0x70 > total) throw std::runtime_error("VehicleGlass: window out of range");
                for (size_t k = 0; k < 16; k++) s32(o + k * 4);                  // projection matrix
                s32(o + 0x40);
                for (size_t k = 0x44; k < 0x4C; k += 2) s16(o + k);              // component, geometry, columns, rows
                for (size_t k = 0x4C; k < 0x70; k += 4) s32(o + k);              // RLE size, floats, flags, scale
                size_t nrows = BE16(src + o + 0x4A);
                for (size_t k = 0; k < nrows; k++) s16(o + 0x70 + k * 2);        // row offsets (u16); the row data are bytes
            }
            int h = dst.Alloc((b.size() + 15) & ~(size_t)15, 16);
            dst.Write(h, 0, b.data(), b.size());
            return h;
        });
        conv.AddHook([&](Conv&, uint64_t p, const uint8_t*) -> int {            // H_UNSUP
            if (p) warnOnce("Character cloth and glass panels of the fragment not supported (omitted).");
            return -1;
        });
        conv.AddHook([&](Conv&, uint64_t p, const uint8_t*) -> int {            // H_MORPH: array of 48 null pointers
            if (!p) return -1;
            return dst.Alloc((size_t)48 * 8 + 15 & ~(size_t)15, 16);
        });
        conv.AddHook([&](Conv&, uint64_t p, const uint8_t*) -> int {            // H_TUNING
            if (p) warnOnce("Environment cloth ClothInstanceTuning omitted (the game uses the default values).");
            return -1;
        });
        conv.AddHook([&](Conv& c, uint64_t p, const uint8_t*) -> int {          // H_VERLET (Gen7 -> Gen8)
            if (!p) return -1;
            return c.Struct(I.verletRaw, p);
        });

        conv.StructInto(I.root, 0x50000000ull, 0);
        for (auto& kv : conv.uncovered) if (!kv.second.empty()) {
            std::string s = "unmapped fields in " + kv.first + ": "; bool any = false;
            for (int o : kv.second) {
                if (kv.first == "FragDrawableTail" && o < 0x80) continue;      // the drawable base is written by the drawable converter
                if (kv.first == "FragType" && o == 0x4) continue;              // pgBase
                char b[16]; snprintf(b, sizeof b, "+0x%X ", o); s += b; any = true; }
            if (any) warnOnce(s);
        }
        for (auto& x : conv.warnings) warnOnce(x);
        for (auto& x : brep.warnings) warnOnce(x);
        w.PackU64(8, Gen8Writer::SYS_TAG | (uint64_t)pagesOff);
        Gen8Writer::Paged pg; std::string e2;
        if (!w.Finalize(pg, pagesOff, e2)) { err = "Gen8: " + e2; return false; }
        outFile = BuildRsc7Gen8Paged(pg, 0xA2);
        warnings = warns;
        return true;
    } catch (const std::exception& ex) { err = ex.what(); return false; }
}


// ============================================================================
// Gen8 (yft PC) -> Gen7 (xft Xbox 360)
// ============================================================================
namespace {
uint32_t LE32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
uint64_t LE64(const uint8_t* p) { return (uint64_t)LE32(p) | ((uint64_t)LE32(p + 4) << 32); }
void PutBE32(uint8_t* p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
void PutBE16(uint8_t* p, uint16_t v) { p[0] = v >> 8; p[1] = v; }
}

bool ConvertFragGen8ToGen7(const gtac::Rsc7File& f, gtac::Rsc7File& outF, std::vector<std::string>& warnings, std::string& err, gtac::Platform target) {
    const bool cellT = target == gtac::Platform::Cell;
    if (f.SourcePlatform != gtac::Platform::PC) { err = "Fragment Type: the source is not PC."; return false; }
    try {
        Builder B(true);
        int rootBlk = B.New(false, 0xB0, 16);          // the root must be the first physical block
        int pages = B.New(false, 0x10, 16);
        B.pageInfoBlk = pages;
        Dst7 dst(B);
        Registry R;
        Ids I = Build(R);
        ReadReport brep;
        BoundCache bc;
        std::map<uint64_t, int> skelMap;
        std::vector<std::string> warns;
        auto warnOnce = [&](const std::string& s) { for (auto& x : warns) if (x == s) return; warns.push_back(s); };
        Conv conv(R, false, f.Physical, dst);

        conv.AddHook([&](Conv&, uint64_t p, const uint8_t*) -> int {            // H_BOUND
            if (!p) return -1;
            auto n = ReadGen8BoundAt(f.Physical, f.Virtual, p, brep, &bc);
            if (!n) { warnOnce("Bound not readable/supported on Xbox 360: " + brep.error); return -1; }
            return WriteGen7BoundInto(B, *n, &bc);
        });
        conv.AddHook([&](Conv&, uint64_t p, const uint8_t*) -> int {            // H_EVT (Gen8 -> Gen7): the content is always zero; only the object is kept
            if (!p) return -1;
            int h = dst.Alloc(0x20, 16);
            static const uint8_t v[4] = { 0x2C, 0xDF, 0x89, 0x00 };            // Gen7 vft observed in carbonizzare.xft
            dst.Write(h, 0, v, 4);
            return h;
        });
        conv.AddHook([&](Conv& c, uint64_t p, const uint8_t*) -> int {          // H_FRAG
            if (!p) return -1;
            const uint8_t* s8 = c.At(p, 0x150);
            if (LE64(s8 + 0x50) == 0) {                                          // child without mesh (only bound/skeleton): 20 of 20 in a_c_coyote
                int root = dst.Alloc(0xF0, 16);
                static const uint8_t VT_FRAGDRAW[4] = { 0xec, 0xe1, 0x89, 0x00 };
                dst.Write(root, 0, VT_FRAGDRAW, 4);
                uint64_t skp = LE64(s8 + 0x18);
                if (skp && skelMap.count(skp)) B.P(root, 0xC, skelMap[skp]);
                else if (skp) warnOnce("Drawable without mesh with its own skeleton: the skeleton is omitted.");
                c.StructOverlay(I.fragTail, p, root, 0x80, 0xF0);
                uint32_t z = 0; dst.Write(root, 0xDC, &z, 4);
                return root;
            }
            Gen8Drawable d; ReadReport rr;
            if (!ReadGen8FragDrawable(f.Physical, f.Virtual, p, d, rr)) { char pb[32]; snprintf(pb, sizeof pb, " [ptr 0x%llx]", (unsigned long long)p); throw std::runtime_error("FragDrawable: " + rr.error + pb); }
            for (auto& x : rr.warnings) warnOnce(x);
            uint64_t skp = LE64(s8 + 0x18);
            bool shared = skp && skelMap.count(skp);
            if (shared) d.hadSkeleton = false;
            d.noShaderGroup = LE64(s8 + 0x10) == 0;
            WriteReport wr; int root = -1, skel = -1;
            if (!BuildGen7FragDrawableBlocks(B, d, wr, root, skel, cellT)) throw std::runtime_error("FragDrawable Gen7: " + wr.error);
            for (auto& x : wr.warnings) warnOnce(x);
            if (!shared && skp && skel >= 0) skelMap[skp] = skel;
            if (shared) B.P(root, 0xC, skelMap[skp]);
            c.StructOverlay(I.fragTail, p, root, 0x80, 0xF0);
            uint32_t z = 0; dst.Write(root, 0xDC, &z, 4);                       // the "common shader group" is Gen8 only
            return root;
        });
        conv.AddHook([&](Conv& c, uint64_t p, const uint8_t*) -> int {          // H_JOINT
            if (!p) return -1;
            uint32_t v = LE32(c.At(p, 4));
            if (v == 0x4062BCB0u) return c.Struct(I.j1, p);
            if (v == 0x4062BC40u) return c.Struct(I.j3, p);
            throw std::runtime_error("Joint of unknown type (Gen8 VFT 0x" + std::to_string(v) + ")");
        });
        conv.AddHook([&](Conv& c, uint64_t p, const uint8_t* par) -> int {      // H_NAMES
            if (!p) return -1;
            size_t n = par[0x11A];
            const uint8_t* a = c.At(p, n * 8);
            int arr = dst.Alloc(((n + 1) * 4 + 15) & ~(size_t)15, 16);
            // In Gen8 the names are separate blocks (string at +0x00) and the real group comes from the group list (+0xC8).
            // In Gen7 the name goes inside the group (+0x78) and the name list points to it: otherwise the game does not find
            // the groups by name (wheel_lf, chassis, ...).
            uint64_t garr = LE64(par + 0xC8);
            const uint8_t* ga = garr ? c.At(garr, n * 8) : nullptr;
            for (size_t i = 0; i < n; i++) {
                uint64_t np = LE64(a + i * 8);
                int g;
                if (ga) {
                    g = c.Struct(I.group, LE64(ga + i * 8));
                    const uint8_t* nm = c.At(np, 40);
                    if (g >= 0 && nm) dst.Write(g, 0x78, nm, 40);
                } else g = c.Struct(I.group, np - 0x80);
                dst.Ptr(arr, i * 4, g, 0x78);
            }
            return arr;
        });
        conv.AddHook([&](Conv& c, uint64_t p, const uint8_t*) -> int {          // H_XF
            if (!p) return -1;
            const uint8_t* s = c.At(p, 0x20);
            uint32_t n = LE32(s + 0x10);
            const uint8_t* m = c.At(p + 0x20, (size_t)n * 64);
            std::vector<uint8_t> b(0x10 + (size_t)n * 64, 0);
            PutBE32(&b[0], 0x74a98900u); PutBE32(&b[8], n);
            for (size_t i = 0; i < (size_t)n * 16; i++) PutBE32(&b[0x10 + i * 4], LE32(m + i * 4));
            int h = dst.Alloc((b.size() + 15) & ~(size_t)15, 16);
            dst.Write(h, 0, b.data(), b.size());
            return h;
        });
        conv.AddHook([&](Conv& c, uint64_t p, const uint8_t*) -> int {          // H_BONETR
            if (!p) return -1;
            const uint8_t* s = c.At(p, 0x20);
            size_t n = s[0x10];
            const uint8_t* m = c.At(p + 0x20, n * 0x30);
            std::vector<uint8_t> b(0x20 + n * 0x30, 0);
            b[0x10] = s[0x10]; b[0x11] = s[0x11]; b[0x12] = s[0x12];
            memcpy(&b[0x20], m, n * 0x30);                                  // in the Xbox dump they are already little-endian
            int h = dst.Alloc((b.size() + 15) & ~(size_t)15, 16);
            dst.Write(h, 0, b.data(), b.size());
            return h;
        });
        conv.AddHook([&](Conv& c, uint64_t p, const uint8_t*) -> int {          // H_VGLASS (same byte exchange as on the way there)
            if (!p) return -1;
            const uint8_t* s = c.At(p, 0x10);
            uint32_t total = LE32(s + 8);
            const uint8_t* src = c.At(p, total);
            std::vector<uint8_t> b(src, src + total);
            auto s32 = [&](size_t o) { if (o + 4 <= total) PutBE32(&b[o], LE32(src + o)); };
            auto s16 = [&](size_t o) { if (o + 2 <= total) PutBE16(&b[o], (uint16_t)(src[o] | src[o + 1] << 8)); };
            s32(0); s16(4); s16(6); s32(8);
            size_t cnt = src[6] | src[7] << 8, pairs = cnt + (cnt & 1);
            for (size_t i = 0; i < pairs; i++) { s32(0xC + i * 8); s32(0x10 + i * 8); }
            s32(0xC + pairs * 8);
            for (size_t i = 0; i < cnt; i++) {
                size_t o = LE32(src + 0x10 + i * 8);
                if (o + 0x70 > total) throw std::runtime_error("VehicleGlass: window out of range");
                for (size_t k = 0; k < 16; k++) s32(o + k * 4);
                s32(o + 0x40);
                for (size_t k = 0x44; k < 0x4C; k += 2) s16(o + k);
                for (size_t k = 0x4C; k < 0x70; k += 4) s32(o + k);
                size_t nrows = src[o + 0x4A] | src[o + 0x4B] << 8;
                for (size_t k = 0; k < nrows; k++) s16(o + 0x70 + k * 2);
            }
            int h = dst.Alloc((b.size() + 15) & ~(size_t)15, 16);
            dst.Write(h, 0, b.data(), b.size());
            return h;
        });
        conv.AddHook([&](Conv&, uint64_t p, const uint8_t*) -> int {            // H_UNSUP
            if (p) warnOnce("Character cloth and glass panels of the fragment not supported (omitted).");
            return -1;
        });
        conv.AddHook([&](Conv&, uint64_t p, const uint8_t*) -> int {            // H_MORPH: array of 48 null pointers
            if (!p) return -1;
            return dst.Alloc((size_t)48 * 4 + 15 & ~(size_t)15, 16);
        });
        conv.AddHook([&](Conv&, uint64_t p, const uint8_t*) -> int {            // H_TUNING
            if (p) warnOnce("Environment cloth ClothInstanceTuning omitted (the game uses the default values).");
            return -1;
        });
        conv.AddHook([&](Conv& c, uint64_t p, const uint8_t*) -> int {          // H_VERLET (Gen8 -> Gen7): also computes the bounding sphere
            if (!p) return -1;
            int h = c.Struct(I.verletRaw, p);
            if (h >= 0) {
                const uint8_t* s = c.At(p, 0x50);
                float mn[3], mx[3];
                for (int k = 0; k < 3; k++) { uint32_t a = (uint32_t)s[0x30 + 4 * k] | (uint32_t)s[0x31 + 4 * k] << 8 | (uint32_t)s[0x32 + 4 * k] << 16 | (uint32_t)s[0x33 + 4 * k] << 24;
                                              uint32_t b = (uint32_t)s[0x40 + 4 * k] | (uint32_t)s[0x41 + 4 * k] << 8 | (uint32_t)s[0x42 + 4 * k] << 16 | (uint32_t)s[0x43 + 4 * k] << 24;
                                              memcpy(&mn[k], &a, 4); memcpy(&mx[k], &b, 4); }
                float cen[3], r2 = 0;
                for (int k = 0; k < 3; k++) { cen[k] = 0.5f * (mn[k] + mx[k]); float e = 0.5f * (mx[k] - mn[k]); r2 += e * e; }
                float out[4] = { cen[0], cen[1], cen[2], std::sqrt(r2) };
                uint8_t be[16];
                for (int k = 0; k < 4; k++) { uint32_t u; memcpy(&u, &out[k], 4); be[4 * k] = u >> 24; be[4 * k + 1] = u >> 16; be[4 * k + 2] = u >> 8; be[4 * k + 3] = u; }
                dst.Write(h, 0x10, be, 16);
                const uint8_t one[4] = { 0x3f, 0x80, 0, 0 }; dst.Write(h, 0x80, one, 4);          // f32 1.0 (Gen7 only)
                // second reserve list (+0xCC / +0xD0): copy of the one at +0x88 / +0x8C (n, cap = no. of vertices), with zeroed data
                const uint8_t* l = c.At(p, 0x150);
                uint16_t n = (uint16_t)(l[0x148] | l[0x149] << 8), cap = (uint16_t)(l[0x14A] | l[0x14B] << 8);
                if (cap) {
                    int b2 = dst.Alloc(((size_t)cap * 4 + 15) & ~(size_t)15, 16);
                    dst.Ptr(h, 0xCC, b2, 0);
                    const uint8_t nc[4] = { (uint8_t)(n >> 8), (uint8_t)n, (uint8_t)(cap >> 8), (uint8_t)cap }; dst.Write(h, 0xD0, nc, 4);
                }
            }
            return h;
        });

        conv.StructInto(I.root, 0x50000000ull, rootBlk);
        B.P(rootBlk, 4, pages);
        for (auto& kv : conv.uncovered) if (!kv.second.empty()) {
            std::string s = "Gen8 fields without Gen7 equivalent in " + kv.first + ": "; bool any = false;
            for (int o : kv.second) {
                if (kv.first == "FragDrawableTail" && o < 0xB0) continue;      // the drawable base is written by the drawable converter
                if (kv.first == "FragType" && o == 0x8) continue;               // pgBase
                if (kv.first == "FragPhysTypeGroup" && (o == 0x0 || o == 0x4 || o == 0x8)) continue;   // padding / unused class tag
                char b[16]; snprintf(b, sizeof b, "+0x%X ", o); s += b; any = true;
            }
            if (any) warnOnce(s);
        }
        for (auto& x : conv.warnings) warnOnce(x);
        for (auto& x : brep.warnings) warnOnce(x);
        uint32_t fp = 0, fv = 0; std::string e2;
        if (!(cellT ? B.Layout(4096, fp, fv, e2, 5504) : B.Layout(8192, fp, fv, e2))) { err = "Gen7: " + e2; return false; }
        outF = gtac::Rsc7File{};
        outF.SourcePlatform = target;
        B.Emit(outF.Physical, outF.Virtual);
        outF.Header.Version = 0xA0;
        outF.Header.FlagsPhys = fp | (0xAu << 28);
        outF.Header.FlagsVirt = fv;
        warnings = warns;
        return true;
    } catch (const std::exception& ex) { err = ex.what(); return false; }
}

} // namespace gtac::gen8
