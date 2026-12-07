// ClothConv.cpp - GTAConverter. Ver ClothConv.h.
// Layouts deduced from the real csb_bride.xld (Gen7, v8) and uppr_000_u.yld (Gen8, v8). See tables below.
#include "ClothConv.h"
#include "ClothDefs.h"
#include "SMap.h"
#include "BoundsConv.h"
#include "Gen7Builder.h"
#include "SMapDst8.h"
#include "SMapDst7.h"
#include <cstring>

namespace gtac::gen8 {
namespace {

using namespace sm;

Fld F(char k, int o7, int o8, int n = 1) { Fld f; f.k = k; f.o7 = o7; f.o8 = o8; f.n = n; return f; }
Fld FL(int o7, int o8, int esz, int ew, int def = -1) { Fld f; f.k = 'L'; f.o7 = o7; f.o8 = o8; f.esz = esz; f.ew = ew; f.def = def; return f; }

struct Ids { int constraint, verlet, bridge, ctrl, cloth, root; };

Ids BuildRegistry(Registry& R, int boundHook, int morphHook, int ctrlHook = -1, int verletHook = -1) {
    Ids I{};
    { auto C = cdefs::AddCommon(R); I.constraint = C.constraint; I.verlet = C.verlet; I.bridge = C.bridge; }
    { // CharacterClothController (G7 0x90 / G8 0xF0)
        Def d; d.name = "CharClothController"; d.size7 = 0x90; d.size8 = 0xF0;
        const uint8_t v7[4] = { 0xcc, 0xcb, 0x89, 0x00 }; memcpy(d.v7, v7, 4); d.v8 = 0x40605570;
        d.tmpl8.assign(0xF0, 0); { uint32_t t = 0x3d23d70a; memcpy(&d.tmpl8[0xA0], &t, 4); }   // 0.04 (value from uppr_000_u.yld)
        d.f.push_back(F('V', 0, 0));
        { Fld f; f.k = 'P'; f.o7 = 8; f.o8 = 0x10; f.def = I.bridge; d.f.push_back(f); }
        { Fld f; f.k = 'H'; f.o7 = 0xC; f.o8 = 0x18; f.hook = morphHook; d.f.push_back(f); }
        if (verletHook >= 0) { Fld f; f.k = 'H'; f.o7 = 0x10; f.o8 = 0x20; f.hook = verletHook; d.f.push_back(f); }   // Gen8 -> Gen7: also sphere, 1.0 and reserve list
        else { Fld f; f.k = 'P'; f.o7 = 0x10; f.o8 = 0x20; f.def = I.verlet; d.f.push_back(f); }
        d.f.push_back(F('4', 0x28, 0x50));             // type
        d.f.push_back(F('1', 0x30, 0x58, 28));         // name (28 bytes G7 -> 32 G8)
        d.f.push_back(F('4', 0x50, 0x78));
        d.f.push_back(F('4', 0x4C, 0x7C));
        d.f.push_back(FL(0x54, 0x80, 2, 2));           // indices
        d.f.push_back(FL(0x5C, 0x90, 16, 4));          // vertices
        d.f.push_back(FL(0x6C, 0xB0, 4, 4));
        d.f.push_back(FL(0x74, 0xC0, 32, 4));          // weights (4 f32) + indices (4 u32)
        d.f.push_back(F('4', 0x84, 0xDC));
        d.f.push_back(FL(0x88, 0xE0, 4, 4));           // bone hashes
        // 0x64: 7 bone matrices (48 bytes) only exist in Gen7
        I.ctrl = R.Add(d);
    }
    { // CharacterCloth (G7 0x90 / G8 0xD0)
        Def d; d.name = "CharacterCloth"; d.size7 = 0x90; d.size8 = 0xD0;
        const uint8_t v7[4] = { 0xd4, 0xb5, 0x89, 0x00 }; memcpy(d.v7, v7, 4); d.v8 = 0x40603670;
        d.f.push_back(F('V', 0, 0));
        d.f.push_back(FL(8, 0x10, 16, 4));
        if (ctrlHook >= 0) { Fld f; f.k = 'H'; f.o7 = 0x10; f.o8 = 0x20; f.hook = ctrlHook; d.f.push_back(f); }   // Gen8 -> Gen7: also the bone matrices
        else { Fld f; f.k = 'P'; f.o7 = 0x10; f.o8 = 0x20; f.def = I.ctrl; d.f.push_back(f); }
        { Fld f; f.k = 'H'; f.o7 = 0x14; f.o8 = 0x28; f.hook = boundHook; d.f.push_back(f); }
        d.f.push_back(FL(0x18, 0x30, 4, 4));           // hashes
        d.f.push_back(F('4', 0x30, 0x50, 16));         // 4x4 matrix
        d.f.push_back(FL(0x70, 0x90, 4, 4));
        d.f.push_back(F('R', 0x88, 0xC0, 4));          // flag (01 00 00 00)
        I.cloth = R.Add(d);
    }
    { // Root (G7 0x20 / G8 0x40)
        Def d; d.name = "ClothDictionary"; d.size7 = 0x20; d.size8 = 0x40;
        const uint8_t v7[4] = { 0xcc, 0x67, 0x81, 0x00 }; memcpy(d.v7, v7, 4); d.v8 = 0x405734e8;
        d.f.push_back(F('V', 0, 0));
        d.f.push_back(F('4', 0xC, 0x18));
        d.f.push_back(FL(0x10, 0x20, 4, 4));           // hashes
        { Fld f; f.k = 'M'; f.o7 = 0x18; f.o8 = 0x30; f.def = I.cloth; d.f.push_back(f); }
        I.root = R.Add(d);
    }
    return I;
}


} // namespace

bool ConvertClothGen7ToGen8(const gtac::Rsc7File& f, std::vector<uint8_t>& outFile, std::vector<std::string>& warnings, std::string& err) {
    if (f.SourcePlatform == gtac::Platform::PC) { err = "Cloth Dictionary: the source is already PC."; return false; }
    try {
        Gen8Writer w(0x40);
        Dst8 dst(w);
        dst.Add(0);                                      // handle 0 = root
        size_t pagesOff = w.Alloc(0x10, 16);
        Registry R;
        ReadReport brep;
        BoundCache bc;
        int boundHook = -1, morphHook = -1;
        Conv* pc = nullptr;
        // The hooks need the Conv; they are declared beforehand with pointer capture.
        auto hb = [&](Conv&, uint64_t p, const uint8_t*) -> int {
            if (!p) return -1;
            auto n = ReadGen7BoundAt(f, (uint32_t)p, brep, &bc);
            if (!n) { pc->warnings.push_back("Cloth bound not readable: " + brep.error); return -1; }
            return dst.Add(WriteGen8BoundInto(w, *n, &bc));
        };
        auto hm = [&](Conv&, uint64_t p, const uint8_t*) -> int {
            if (p) pc->warnings.push_back("MorphController present in the source: not supported (omitted).");
            return -1;
        };
        // The registry needs the hook ids; they are created after building the Conv, so it is reserved beforehand.
        boundHook = 0; morphHook = 1;
        Ids I = BuildRegistry(R, boundHook, morphHook);
        Conv conv(R, true, f.Physical, dst);
        pc = &conv;
        conv.AddHook(hb); conv.AddHook(hm);
        conv.StructInto(I.root, 0x50000000ull, 0);
        for (auto& kv : conv.uncovered) if (!kv.second.empty()) {
            std::string s = "unmapped fields in " + kv.first + ": ";
            for (int o : kv.second) { char b[16]; snprintf(b, sizeof b, "+0x%X ", o); s += b; }
            conv.warnings.push_back(s);
        }
        w.PackU64(8, Gen8Writer::SYS_TAG | (uint64_t)pagesOff);
        Gen8Writer::Paged pg; std::string e2;
        if (!w.Finalize(pg, pagesOff, e2)) { err = "Gen8: " + e2; return false; }
        outFile = BuildRsc7Gen8Paged(pg, 0x08);
        warnings = conv.warnings;
        for (auto& x : brep.warnings) warnings.push_back(x);
        return true;
    } catch (const std::exception& ex) { err = ex.what(); return false; }
}

// ---- Gen8 (PC) -> Gen7 (Xbox 360) ----
// The Gen7 controller stores at +0x64 a 3x4 matrix (48 bytes, big endian) per cloth bone. In real xld files (a_f_y_beach_01.xld) it is the
// identity with floating-point noise (~1e-14), so the identity is written: one matrix per bone hash.
bool ConvertClothGen8ToGen7(const gtac::Rsc7File& f, gtac::Rsc7File& outF, std::vector<std::string>& warnings, std::string& err) {
    if (f.SourcePlatform != gtac::Platform::PC) { err = "Cloth Dictionary: the source is not PC."; return false; }
    try {
        Builder B(true);
        int rootBlk = B.New(false, 0x20, 16);
        int pages = B.New(false, 0x10, 16);
        B.pageInfoBlk = pages;
        Dst7 dst(B);
        Registry R;
        ReadReport brep;
        BoundCache bc;
        Conv* pc = nullptr;
        Ids* pI = nullptr;
        auto LE16 = [](const uint8_t* p) { return (uint32_t)(p[0] | p[1] << 8); };
        auto LE64 = [](const uint8_t* p) { uint64_t v = 0; for (int i = 7; i >= 0; i--) v = v << 8 | p[i]; return v; };
        auto hb = [&](Conv&, uint64_t p, const uint8_t*) -> int {
            if (!p) return -1;
            auto n = ReadGen8BoundAt(f.Physical, f.Virtual, p, brep, &bc);
            if (!n) { pc->warnings.push_back("Cloth bound not readable: " + brep.error); return -1; }
            return WriteGen7BoundInto(B, *n, &bc);
        };
        auto hm = [&](Conv&, uint64_t p, const uint8_t*) -> int {
            if (p) pc->warnings.push_back("MorphController present in the source: not supported (omitted).");
            return -1;
        };
        auto hctrl = [&](Conv& c, uint64_t p, const uint8_t*) -> int {
            if (!p) return -1;
            int h = c.Struct(pI->ctrl, p);
            if (h < 0) return h;
            const uint8_t* s = c.At(p, 0xF0);
            uint32_t n = LE16(s + 0xE8);                          // number of bones (hashes)
            if (n > 0 && n < 256) {
                int mb = dst.Alloc((size_t)n * 48, 16);
                for (uint32_t i = 0; i < n; i++) {
                    uint8_t m[48] = {};
                    const uint32_t one = 0x3F800000u;
                    for (int r = 0; r < 3; r++) { size_t o = (size_t)r * 16 + (size_t)r * 4; m[o] = one >> 24; m[o + 1] = one >> 16; }
                    dst.Write(mb, (size_t)i * 48, m, 48);
                }
                dst.Ptr(h, 0x64, mb, 0);
                const uint8_t cnt[4] = { (uint8_t)(n >> 8), (uint8_t)n, (uint8_t)(n >> 8), (uint8_t)n };
                dst.Write(h, 0x68, cnt, 4);
            }
            return h;
        };
        auto hverlet = [&](Conv& c, uint64_t p, const uint8_t*) -> int {
            if (!p) return -1;
            int h = c.Struct(pI->verlet, p);
            if (h >= 0) {
                cdefs::VerletExtrasG7(c, dst, h, p);
                const uint8_t nan4[16] = { 0x7f,0x80,0,1, 0x7f,0x80,0,1, 0x7f,0x80,0,1, 0x7f,0x80,0,1 };   // the real character cloth (xld) does not compute the sphere
                dst.Write(h, 0x10, nan4, 16);
            }
            return h;
        };
        int boundHook = 0, morphHook = 1, ctrlHook = 2, verletHook = 3;
        Ids I = BuildRegistry(R, boundHook, morphHook, ctrlHook, verletHook);
        pI = &I;
        Conv conv(R, false, f.Physical, dst);
        pc = &conv;
        conv.AddHook(hb); conv.AddHook(hm); conv.AddHook(hctrl); conv.AddHook(hverlet);
        conv.StructInto(I.root, 0x50000000ull, rootBlk);
        B.P(rootBlk, 4, pages);
        for (auto& kv : conv.uncovered) if (!kv.second.empty()) {
            std::string s = "Gen8 fields without Gen7 equivalent in " + kv.first + ": "; bool any = false;
            for (int o : kv.second) { if (kv.first == "ClothDictionary" && o == 0x8) continue; char b[16]; snprintf(b, sizeof b, "+0x%X ", o); s += b; any = true; }
            if (any) conv.warnings.push_back(s);
        }
        uint32_t fp = 0, fv = 0; std::string e2;
        if (!B.Layout(8192, fp, fv, e2)) { err = "Gen7: " + e2; return false; }
        outF = gtac::Rsc7File{};
        outF.SourcePlatform = gtac::Platform::Xenon;
        B.Emit(outF.Physical, outF.Virtual);
        outF.Header.Version = 0x8;                                   // same as a_f_y_beach_01.xld / csb_bride.xld
        outF.Header.FlagsPhys = fp | (0x8u << 28);
        outF.Header.FlagsVirt = fv;
        warnings = conv.warnings;
        for (auto& x : brep.warnings) warnings.push_back(x);
        return true;
    } catch (const std::exception& ex) { err = ex.what(); return false; }
}

} // namespace gtac::gen8
