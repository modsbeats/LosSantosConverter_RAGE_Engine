// TextureDict.cpp - GTAConverter
// See TextureDict.h. Layouts verified with a_c_pig.xtd (Xbox 360) and
// des_vaultdoor001_end+hidr.ytd (PC Gen8); field details in the
// comments of each function.
#include "TextureDict.h"
#include "Gen8Resource.h"
#include "Gen7Builder.h"
#include "../Endian.h"
#include "../texdec/bcn.h"
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

namespace gtac::gen8 {

int g_texBudgetKB = 0;
std::map<std::string, uint32_t> g_texUsageHint;
std::string g_texKeepBlob;
int g_maxTexSize = 512;   // 0 = no limit (option --max-tex N)

namespace {

struct FmtInfo {
    TexFmt fmt; uint32_t fourcc; uint32_t bytes; uint32_t block; uint8_t xenos; int swap; // swap: 0 none, 2 = 8in16, 4 = 8in32
};
const FmtInfo kFmts[] = {
    { TexFmt::DXT1,     0x31545844u, 8,  4, 0x52, 2 },
    { TexFmt::DXT3,     0x33545844u, 16, 4, 0x53, 2 },
    { TexFmt::DXT5,     0x35545844u, 16, 4, 0x54, 2 },
    { TexFmt::ATI1,     0x31495441u, 8,  4, 0x7B, 2 },
    { TexFmt::ATI2,     0x32495441u, 16, 4, 0x71, 2 },
    { TexFmt::A8R8G8B8, 21,          4,  1, 0x86, 4 },
    { TexFmt::L8,       50,          1,  1, 0x02, 0 },
};
const FmtInfo* ByFmt(TexFmt f) { for (auto& i : kFmts) if (i.fmt == f) return &i; return nullptr; }
const FmtInfo* ByFourcc(uint32_t c) { for (auto& i : kFmts) if (i.fourcc == c) return &i; return nullptr; }
const FmtInfo* ByXenos(uint32_t f6) { for (auto& i : kFmts) if ((i.xenos & 0x3F) == f6) return &i; return nullptr; }

uint32_t Pad128(uint32_t v) { return (v + 127) / 128 * 128; }
uint32_t Blocks(uint32_t v, uint32_t b) { return std::max<uint32_t>(1, (v + b - 1) / b); }

// Size of a level in the flat chain (DDS).
size_t TightSize(const FmtInfo& fi, uint32_t w, uint32_t h) {
    return (size_t)Blocks(w, fi.block) * Blocks(h, fi.block) * fi.bytes;
}
// Size of a level on Xbox 360 (padded to 128 texels, rule of the real editor).
size_t PaddedSize(const FmtInfo& fi, uint32_t w, uint32_t h) {
    // Padding to 32 units (blocks or texels) in both dimensions: 128 texels in DXT,
    // 32 in uncompressed formats (verified: 8888 64x32 = 8192 bytes in w_ar_carbinerifle.xdr).
    // 1-byte/texel formats (L8/A8): the real tile spans 64x64 and the editor pads to 128.
    const uint32_t al = fi.bytes == 1 ? 128u : 32u;
    auto pad32 = [al](uint32_t v) { return (v + al - 1) / al * al; };
    return (size_t)pad32(Blocks(w, fi.block)) * pad32(Blocks(h, fi.block)) * fi.bytes;
}

// XGAddress2DTiledOffset (Xbox 360), in texel/block units.
uint32_t TiledOff(uint32_t x, uint32_t y, uint32_t w, uint32_t tp) {
    uint32_t aw = (w + 31) & ~31u;
    uint32_t logBpp = (tp >> 2) + ((tp >> 1) >> (tp >> 2));
    uint32_t macro = ((x >> 5) + (y >> 5) * (aw >> 5)) << (logBpp + 7);
    uint32_t micro = ((x & 7) + ((y & 6) << 2)) << logBpp;
    uint32_t off = macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 8) << (3 + logBpp)) + ((y & 1) << 4);
    return ((((off & ~511u) << 3) + ((off & 448) << 2) + (off & 63) + ((y & 16) << 7) + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6)) >> logBpp);
}

void SwapUnits(uint8_t* p, size_t n, int unit) {
    if (unit == 2) for (size_t i = 0; i + 1 < n; i += 2) std::swap(p[i], p[i + 1]);
    else if (unit == 4) for (size_t i = 0; i + 3 < n; i += 4) { std::swap(p[i], p[i + 3]); std::swap(p[i + 1], p[i + 2]); }
}

// Xbox 360 tiled level -> flat bytes (wb*hb blocks).
bool Untile(const uint8_t* src, size_t avail, const FmtInfo& fi, uint32_t w, uint32_t h, std::vector<uint8_t>& out) {
    uint32_t wb = Blocks(w, fi.block), hb = Blocks(h, fi.block), T = fi.bytes;
    out.assign((size_t)wb * hb * T, 0);
    for (uint32_t y = 0; y < hb; y++) for (uint32_t x = 0; x < wb; x++) {
        size_t o = (size_t)TiledOff(x, y, wb, T) * T;
        if (o + T > avail) return false;
        memcpy(&out[((size_t)y * wb + x) * T], src + o, T);
    }
    SwapUnits(out.data(), out.size(), fi.swap);
    return true;
}
// Flat bytes -> tiled level (of size PaddedSize).
void Tile(const uint8_t* flat, const FmtInfo& fi, uint32_t w, uint32_t h, uint8_t* dst, size_t dstSize) {
    uint32_t wb = Blocks(w, fi.block), hb = Blocks(h, fi.block), T = fi.bytes;
    std::vector<uint8_t> tmp(flat, flat + (size_t)wb * hb * T);
    SwapUnits(tmp.data(), tmp.size(), fi.swap);
    for (uint32_t y = 0; y < hb; y++) for (uint32_t x = 0; x < wb; x++) {
        size_t o = (size_t)TiledOff(x, y, wb, T) * T;
        if (o + T <= dstSize) memcpy(dst + o, &tmp[((size_t)y * wb + x) * T], T);
    }
}

uint32_t JoaatLower(const std::string& s) {
    uint32_t h = 0;
    for (unsigned char c : s) { if (c >= 'A' && c <= 'Z') c += 32; h += c; h += h << 10; h ^= h >> 6; }
    h += h << 3; h ^= h >> 11; h += h << 15; return h;
}


// ---- Transcoding of PC formats without an Xbox 360 equivalent (BC7, RGBA, A8, ...) ----
struct Px { uint8_t r, g, b, a; };
static void EncDxt1Block(const Px* p, uint8_t* o) {
    int mn[3] = { 255, 255, 255 }, mx[3] = { 0, 0, 0 };
    for (int i = 0; i < 16; i++) { int c[3] = { p[i].r, p[i].g, p[i].b }; for (int k = 0; k < 3; k++) { mn[k] = std::min(mn[k], c[k]); mx[k] = std::max(mx[k], c[k]); } }
    for (int k = 0; k < 3; k++) { int in = (mx[k] - mn[k]) >> 4; mn[k] = std::min(255, mn[k] + in); mx[k] = std::max(0, mx[k] - in); }
    auto q = [](int r, int g, int b) { return (uint16_t)(((r * 31 + 127) / 255) << 11 | ((g * 63 + 127) / 255) << 5 | ((b * 31 + 127) / 255)); };
    uint16_t c0 = q(mx[0], mx[1], mx[2]), c1 = q(mn[0], mn[1], mn[2]);
    if (c0 < c1) std::swap(c0, c1);
    auto ex = [](uint16_t c, int pal[3]) { int r = c >> 11, g = (c >> 5) & 63, b = c & 31; pal[0] = r << 3 | r >> 2; pal[1] = g << 2 | g >> 4; pal[2] = b << 3 | b >> 2; };
    int e0[3], e1[3]; ex(c0, e0); ex(c1, e1);
    int pal[4][3];
    for (int k = 0; k < 3; k++) { pal[0][k] = e0[k]; pal[1][k] = e1[k]; pal[2][k] = (2 * e0[k] + e1[k]) / 3; pal[3][k] = (e0[k] + 2 * e1[k]) / 3; }
    uint32_t idx = 0;
    if (c0 != c1) for (int i = 0; i < 16; i++) {
        int best = 0, bd = 1 << 30;
        for (int j = 0; j < 4; j++) { int d = 0; int c[3] = { p[i].r, p[i].g, p[i].b }; for (int k = 0; k < 3; k++) d += (c[k] - pal[j][k]) * (c[k] - pal[j][k]); if (d < bd) { bd = d; best = j; } }
        idx |= (uint32_t)best << (2 * i);
    }
    memcpy(o, &c0, 2); memcpy(o + 2, &c1, 2); memcpy(o + 4, &idx, 4);
}
static void EncAlphaBlock(const uint8_t* v, uint8_t* o) { // BC4/DXT5 alpha: 16 values -> 8 bytes
    int mn = 255, mx = 0; for (int i = 0; i < 16; i++) { mn = std::min<int>(mn, v[i]); mx = std::max<int>(mx, v[i]); }
    uint8_t a0 = (uint8_t)mx, a1 = (uint8_t)mn; int pal[8];
    pal[0] = a0; pal[1] = a1;
    if (a0 > a1) for (int k = 1; k <= 6; k++) pal[1 + k] = ((7 - k) * a0 + k * a1) / 7;
    else { for (int k = 1; k <= 4; k++) pal[1 + k] = ((5 - k) * a0 + k * a1) / 5; pal[6] = 0; pal[7] = 255; }
    uint64_t bits = 0;
    for (int i = 0; i < 16; i++) { int best = 0, bd = 1 << 30; for (int j = 0; j < 8; j++) { int d = std::abs((int)v[i] - pal[j]); if (d < bd) { bd = d; best = j; } } bits |= (uint64_t)best << (3 * i); }
    o[0] = a0; o[1] = a1; for (int i = 0; i < 6; i++) o[2 + i] = (uint8_t)(bits >> (8 * i));
}
// RGBA image (w*h) -> DXT1 (alpha=false) or DXT5 blocks.
static void EncodeDxt(const std::vector<Px>& img, uint32_t w, uint32_t h, bool alpha, std::vector<uint8_t>& out) {
    uint32_t bw = Blocks(w, 4), bh = Blocks(h, 4);
    size_t bs = alpha ? 16 : 8; size_t base = out.size(); out.resize(base + (size_t)bw * bh * bs);
    for (uint32_t by = 0; by < bh; by++) for (uint32_t bx = 0; bx < bw; bx++) {
        Px blk[16]; uint8_t al[16];
        for (int i = 0; i < 16; i++) { uint32_t x = std::min(bx * 4 + i % 4, w - 1), y = std::min(by * 4 + i / 4, h - 1); blk[i] = img[(size_t)y * w + x]; al[i] = blk[i].a; }
        uint8_t* o = &out[base + ((size_t)by * bw + bx) * bs];
        if (alpha) { EncAlphaBlock(al, o); EncDxt1Block(blk, o + 8); } else EncDxt1Block(blk, o);
    }
}
// Converts a PC texture with a format without equivalent. Returns false if it is not known.
static bool TranscodeTexture(Gen8Texture& t, uint32_t fmt, const uint8_t* d, size_t avail, std::string& note) {
    uint32_t bw = 1, bsz = 1;
    bool isBc7 = fmt == 0x20374342u;
    if (isBc7) { bw = 4; bsz = 16; } else if (fmt == 32 || fmt == 22 || fmt == 21) { bsz = 4; } else if (fmt == 28) { bsz = 1; } else if (fmt == 25) { bsz = 2; } else return false;
    size_t total = 0; { uint32_t w = t.width, h = t.height; for (uint32_t L = 0; L < t.levels; L++) { total += (size_t)Blocks(w, bw) * Blocks(h, bw) * bsz; w = std::max(1u, w / 2); h = std::max(1u, h / 2); } }
    if (total > avail) return false;
    // 1) all levels to RGBA
    std::vector<std::vector<Px>> lv; bool anyAlpha = false;
    { uint32_t w = t.width, h = t.height; size_t off = 0;
      for (uint32_t L = 0; L < t.levels; L++) {
        std::vector<Px> im((size_t)w * h);
        if (isBc7) {
            std::vector<uint32_t> buf((size_t)Blocks(w, 4) * 4 * Blocks(h, 4) * 4);
            // decode_bc7 writes w*h BGRA pixels (uint32)
            std::vector<uint32_t> img((size_t)w * h);
            decode_bc7(d + off, w, h, img.data());
            for (size_t i = 0; i < im.size(); i++) { uint32_t c = img[i]; im[i] = { (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c, (uint8_t)(c >> 24) }; }
        } else for (size_t i = 0; i < im.size(); i++) {
            const uint8_t* s = d + off + i * bsz;
            if (fmt == 32) im[i] = { s[0], s[1], s[2], s[3] };
            else if (fmt == 21) im[i] = { s[2], s[1], s[0], s[3] };
            else if (fmt == 22) im[i] = { s[2], s[1], s[0], 255 };
            else if (fmt == 28) im[i] = { 255, 255, 255, s[0] };
            else { uint16_t v = s[0] | s[1] << 8; auto e5 = [](int x) { return (uint8_t)(x << 3 | x >> 2); }; im[i] = { e5((v >> 10) & 31), e5((v >> 5) & 31), e5(v & 31), (uint8_t)((v & 0x8000) ? 255 : 0) }; }
            if (im[i].a != 255) anyAlpha = true;
        }
        if (isBc7) for (auto& p : im) if (p.a != 255) { anyAlpha = true; break; }
        off += (size_t)Blocks(w, bw) * Blocks(h, bw) * bsz; lv.push_back(std::move(im)); w = std::max(1u, w / 2); h = std::max(1u, h / 2);
      } }
    t.data.clear();
    uint32_t w = t.width, h = t.height;
    if (fmt == 28) {   // A8 -> L8 (the alpha channel becomes luminance)
        t.fmt = TexFmt::L8; for (auto& im : lv) for (auto& p : im) t.data.push_back(p.a);
        note = "A8 -> L8";
    } else if (isBc7) {
        t.fmt = anyAlpha ? TexFmt::DXT5 : TexFmt::DXT1;
        for (auto& im : lv) { EncodeDxt(im, w, h, anyAlpha, t.data); w = std::max(1u, w / 2); h = std::max(1u, h / 2); }
        note = std::string("BC7 -> ") + (anyAlpha ? "DXT5" : "DXT1");
    } else {
        t.fmt = TexFmt::A8R8G8B8;
        for (auto& im : lv) for (auto& p : im) { t.data.push_back(p.b); t.data.push_back(p.g); t.data.push_back(p.r); t.data.push_back(p.a); }
        note = "PC format " + std::to_string(fmt) + " -> A8R8G8B8";
    }
    return true;
}

} // namespace

// ============================== Gen7 Reader ==============================
// Dictionary (0x20): +4 pgbase, +0xC=1, +0x10 hashes (+count/cap), +0x18 pointers.
// Texture (0x40): +0x20 name, +0x2C usage (low 5 bits), +0x34 D3DBaseTexture,
// +0x38 width/height u16, +0x3F levels. D3D (0x40): fetch constant from +0x1C.
static bool ReadGen7TexDictRoot(const Rsc7File& f, uint32_t rootPtr, std::vector<Gen8Texture>& out, ReadReport& rep);
bool ReadGen7TexDict(const Rsc7File& f, std::vector<Gen8Texture>& out, ReadReport& rep) {
    return ReadGen7TexDictRoot(f, 0x50000000u, out, rep);
}
bool ReadGen7TexDictAt(const Rsc7File& f, uint32_t ptr, std::vector<Gen8Texture>& out, ReadReport& rep) {
    return ReadGen7TexDictRoot(f, ptr, out, rep);
}
static bool ReadGen7TexDictRoot(const Rsc7File& f, uint32_t rootPtr, std::vector<Gen8Texture>& out, ReadReport& rep) {
    rep = ReadReport{}; out.clear();
    if (f.SourcePlatform == Platform::PC) { rep.error = "2013 little-endian (PC) textures not supported."; return false; }
    auto at = [&](uint32_t ptr, size_t need) -> const uint8_t* {
        if (!ptr) return nullptr;
        uint32_t base = ptr & 0xF0000000u, off = ptr & 0x0FFFFFFFu;
        const std::vector<uint8_t>* b = base == 0x50000000u ? &f.Physical : base == 0x60000000u ? &f.Virtual : nullptr;
        if (!b || (uint64_t)off + need > b->size()) return nullptr;
        return b->data() + off;
    };
    auto u32 = [](const uint8_t* p, size_t o) { uint32_t v; memcpy(&v, p + o, 4); return Swap32(v); };
    auto u16 = [](const uint8_t* p, size_t o) { uint16_t v; memcpy(&v, p + o, 2); return Swap16(v); };
    const uint8_t* root = at(rootPtr, 0x20);
    if (!root) { rep.error = "Physical block too small."; return false; }
    uint32_t hp = u32(root, 0x10), tp = u32(root, 0x18);
    uint16_t hn = u16(root, 0x14), tn = u16(root, 0x1C);
    const uint8_t* hashes = hn ? at(hp, (size_t)hn * 4) : nullptr;
    const uint8_t* ptrs = tn ? at(tp, (size_t)tn * 4) : nullptr;
    if (!tn || !ptrs || hn != tn || !hashes) { rep.error = "Does not look like a 2013 Texture Dictionary (invalid arrays)."; return false; }
    for (uint16_t i = 0; i < tn; i++) {
        Gen8Texture t; t.hash = u32(hashes, (size_t)i * 4);
        if (f.SourcePlatform == Platform::Cell) {
            // grcTextureGCM (RSX): +8 GCM format, +9 mips, +0x10/+0x12 width/height, +0x1C data (graphics),
            // +0x20 name. The DXT blocks are linear and the mips contiguous (verified with
            // pOffsets of head_000_u.cdd: 0,131072,163840,... = standard DDS chain).
            const uint8_t* tx = at(u32(ptrs, (size_t)i * 4), 0x40);
            if (!tx) { rep.warnings.push_back("Texture #" + std::to_string(i) + ": invalid pointer; skipped."); continue; }
            if (const uint8_t* nm = at(u32(tx, 0x20), 1)) { size_t n = 0; while (n < 256 && nm[n]) n++; t.name.assign((const char*)nm, n); }
            uint8_t gf = tx[8] & 0x9F;   // without LN(0x20)/UN(0x40) flags
            t.width = u16(tx, 0x10); t.height = u16(tx, 0x12); t.levels = tx[9];
            if (gf == 0x86) t.fmt = TexFmt::DXT1; else if (gf == 0x87) t.fmt = TexFmt::DXT3; else if (gf == 0x88) t.fmt = TexFmt::DXT5;
            else { rep.warnings.push_back("PS3 texture '" + t.name + "': GCM format 0x" + std::to_string(tx[8]) + " not supported (DXT1/3/5 only; RSX RGBA ones are swizzled); skipped."); continue; }
            if (!t.width || !t.height || t.levels == 0 || t.levels > 16) { rep.warnings.push_back("Texture '" + t.name + "': invalid header; skipped."); continue; }
            size_t bsz = t.fmt == TexFmt::DXT1 ? 8 : 16, total = 0; uint32_t w = t.width, h = t.height;
            for (uint32_t L = 0; L < t.levels; L++) { total += (size_t)Blocks(w, 4) * Blocks(h, 4) * bsz; w = std::max(1u, w / 2); h = std::max(1u, h / 2); }
            uint32_t dp = u32(tx, 0x1C);
            const uint8_t* src = at(dp, total);
            if (!src) { rep.warnings.push_back("Texture '" + t.name + "': data out of range; skipped."); continue; }
            t.data.assign(src, src + total);
            out.push_back(std::move(t));
            continue;
        }
        const uint8_t* tx = at(u32(ptrs, (size_t)i * 4), 0x40);
        if (!tx) { rep.warnings.push_back("Texture #" + std::to_string(i) + ": invalid pointer; skipped."); continue; }
        if (const uint8_t* nm = at(u32(tx, 0x20), 1)) {
            size_t n = 0; while (n < 256 && nm[n]) n++; t.name.assign((const char*)nm, n);
        }
        t.usage = u32(tx, 0x2C) & 0x1F;
        t.width = u16(tx, 0x38); t.height = u16(tx, 0x3A); t.levels = tx[0x3F];
        const uint8_t* d3 = at(u32(tx, 0x34), 0x40);
        if (!d3 || !t.width || !t.height || t.levels == 0 || t.levels > 16) {
            rep.warnings.push_back("Texture '" + t.name + "': invalid header; skipped."); continue;
        }
        uint32_t dw1 = u32(d3, 0x20), dw5 = u32(d3, 0x30);
        const FmtInfo* fi = ByXenos(dw1 & 0x3F);
        if (!fi) { rep.warnings.push_back("Texture '" + t.name + "': Xenos format 0x" + std::to_string(dw1 & 0x3F) + " not supported; skipped."); continue; }
        t.fmt = fi->fmt;
        uint32_t base = dw1 & 0x0FFFF000u, mip = dw5 & 0x0FFFF000u;
        uint32_t w = t.width, h = t.height;
        bool ok = true;
        uint32_t mipCursor = mip;
        for (uint32_t L = 0; L < t.levels && ok; L++) {
            size_t padded = PaddedSize(*fi, w, h);
            uint32_t addr = (L == 0) ? base : mipCursor;
            const uint8_t* src = at(0x60000000u | addr, std::min<size_t>(padded, 1));
            size_t avail = f.Virtual.size() > addr ? f.Virtual.size() - addr : 0;
            std::vector<uint8_t> flat;
            if (!src || !Untile(src, avail, *fi, w, h, flat)) {
                if (L == 0) { ok = false; break; }
                rep.warnings.push_back("Texture '" + t.name + "': mips out of range; " + std::to_string(L) + " levels are kept.");
                t.levels = (uint8_t)L; break;
            }
            t.data.insert(t.data.end(), flat.begin(), flat.end());
            if (L >= 1) mipCursor += (uint32_t)padded;
            w = std::max(1u, w / 2); h = std::max(1u, h / 2);
        }
        if (!ok) { rep.warnings.push_back("Texture '" + t.name + "': data out of range; skipped."); continue; }
        out.push_back(std::move(t));
    }
    if (out.empty()) { rep.error = "No valid texture in the dictionary."; return false; }
    return true;
}

// ============================== Gen8 Reader ==============================
// Dictionary (0x40): +0x20 hashes (+u16 count/cap), +0x30 pointers.
// Texture (0x90): +0x28 name, +0x40 usage, +0x50 w,h,depth,stride u16,
// +0x58 fourcc, +0x5D levels, +0x70 data (graphics, flat mip chain).
static bool ReadGen8TexDictRoot(const std::vector<uint8_t>& sys, const std::vector<uint8_t>& gfx, uint64_t rootPtr,
                                std::vector<Gen8Texture>& out, ReadReport& rep);
bool ReadGen8TexDict(const std::vector<uint8_t>& sys, const std::vector<uint8_t>& gfx,
                     std::vector<Gen8Texture>& out, ReadReport& rep) {
    return ReadGen8TexDictRoot(sys, gfx, 0x50000000ull, out, rep);
}
bool ReadGen8TexDictAt(const std::vector<uint8_t>& sys, const std::vector<uint8_t>& gfx, uint64_t ptr,
                       std::vector<Gen8Texture>& out, ReadReport& rep) {
    return ReadGen8TexDictRoot(sys, gfx, ptr, out, rep);
}
static bool ReadGen8TexDictRoot(const std::vector<uint8_t>& sys, const std::vector<uint8_t>& gfx, uint64_t rootPtr,
                                std::vector<Gen8Texture>& out, ReadReport& rep) {
    rep = ReadReport{}; out.clear();
    auto at = [&](uint64_t ptr, size_t need) -> const uint8_t* {
        if (!ptr) return nullptr;
        uint64_t base = ptr & 0xF0000000ull, off = ptr & 0x0FFFFFFFull;
        const std::vector<uint8_t>* b = base == 0x50000000ull ? &sys : base == 0x60000000ull ? &gfx : nullptr;
        if (!b || off + need > b->size()) return nullptr;
        return b->data() + off;
    };
    auto rd = [](const uint8_t* p, size_t o, auto& v) { memcpy(&v, p + o, sizeof(v)); };
    const uint8_t* root = at(rootPtr, 0x40);
    if (!root) { rep.error = "System block too small."; return false; }
    uint64_t hp, tp; uint16_t hn, tn;
    rd(root, 0x20, hp); rd(root, 0x28, hn); rd(root, 0x30, tp); rd(root, 0x38, tn);
    const uint8_t* hashes = hn ? at(hp, (size_t)hn * 4) : nullptr;
    const uint8_t* ptrs = tn ? at(tp, (size_t)tn * 8) : nullptr;
    if (!tn || !ptrs || hn != tn || !hashes) { rep.error = "Does not look like a Gen8 Texture Dictionary (invalid arrays)."; return false; }
    for (uint16_t i = 0; i < tn; i++) {
        Gen8Texture t; rd(hashes, (size_t)i * 4, t.hash);
        uint64_t tpp; rd(ptrs, (size_t)i * 8, tpp);
        const uint8_t* tx = at(tpp, 0x90);
        if (!tx) { rep.warnings.push_back("Texture #" + std::to_string(i) + ": invalid pointer; skipped."); continue; }
        uint64_t np; rd(tx, 0x28, np);
        if (const uint8_t* nm = at(np, 1)) { size_t n = 0; while (n < 256 && nm[n]) n++; t.name.assign((const char*)nm, n); }
        uint32_t us; rd(tx, 0x40, us); t.usage = us & 0x1F;
        rd(tx, 0x50, t.width); rd(tx, 0x52, t.height);
        uint32_t fourcc; rd(tx, 0x58, fourcc); t.levels = tx[0x5D];
        uint64_t dp; rd(tx, 0x70, dp);
        const FmtInfo* fi = ByFourcc(fourcc);
        if (!fi && t.width && t.height && t.levels >= 1 && t.levels <= 16) {
            const uint8_t* dd = at(dp, 1);
            size_t av = 0; { uint64_t b = dp & 0xF0000000ull, o = dp & 0x0FFFFFFFull; if (b == 0x60000000ull && o < gfx.size()) av = gfx.size() - o; }
            std::string note;
            if (dd && TranscodeTexture(t, fourcc, dd, av, note)) {
                rep.warnings.push_back("Texture '" + t.name + "': " + note + " (transcoded for Xbox 360).");
                out.push_back(std::move(t)); continue;
            }
        }
        if (!fi) {
            char cc[5] = { (char)fourcc, (char)(fourcc >> 8), (char)(fourcc >> 16), (char)(fourcc >> 24), 0 };
            rep.warnings.push_back("Texture '" + t.name + "': format " + (fourcc > 255 ? std::string(cc) : std::to_string(fourcc)) + " not supported on Xbox 360 (e.g. BC7); skipped.");
            continue;
        }
        t.fmt = fi->fmt;
        if (!t.width || !t.height || t.levels == 0 || t.levels > 16) { rep.warnings.push_back("Texture '" + t.name + "': invalid header; skipped."); continue; }
        size_t total = 0; uint32_t w = t.width, h = t.height;
        for (uint32_t L = 0; L < t.levels; L++) { total += TightSize(*fi, w, h); w = std::max(1u, w / 2); h = std::max(1u, h / 2); }
        const uint8_t* d = at(dp, total);
        if (!d) { rep.warnings.push_back("Texture '" + t.name + "': data out of range; skipped."); continue; }
        t.data.assign(d, d + total);
        out.push_back(std::move(t));
    }
    if (out.empty()) { rep.error = "No valid texture in the dictionary."; return false; }
    return true;
}

std::vector<uint8_t> MakeDds(const Gen8Texture& t) {
    const FmtInfo* fi = ByFmt(t.fmt);
    if (!fi) return {};
    std::vector<uint8_t> o(128, 0);
    auto p32 = [&](size_t off, uint32_t v) { memcpy(&o[off], &v, 4); };
    memcpy(&o[0], "DDS ", 4);
    p32(4, 124);
    p32(8, 0x1 | 0x2 | 0x4 | 0x1000 | (t.levels > 1 ? 0x20000u : 0u) | 0x80000u);
    p32(12, t.height); p32(16, t.width);
    p32(20, (uint32_t)TightSize(*fi, t.width, t.height));
    p32(28, t.levels);
    p32(76, 32);
    if (fi->block == 4) { p32(80, 4); p32(84, fi->fourcc); }
    else if (t.fmt == TexFmt::A8R8G8B8) { p32(80, 0x41); p32(88, 32); p32(92, 0xFF0000); p32(96, 0xFF00); p32(100, 0xFF); p32(104, 0xFF000000u); }
    else { p32(80, 0x20000); p32(88, 8); p32(92, 0xFF); }
    p32(108, 0x1000 | (t.levels > 1 ? 0x400008u : 0u));
    o.insert(o.end(), t.data.begin(), t.data.end());
    return o;
}

// ============================== Gen8 Writer ==============================
// Root 0x40: +0 VFT (0x40571500 standalone / 0x40577598 embedded), +4 = 1, +8 pgBase (standalone only),
// +0x18 = 1, +0x20 hashes, +0x30 pointers to textures. Texture 0x90 (see ReadGen8TexDict).
size_t WriteGen8TexDict(Gen8Writer& sys, const std::vector<Gen8Texture>& texIn, bool embedded, size_t pagesOff, size_t rootOff, std::map<std::string, size_t>* texOffsets) {
    std::vector<const Gen8Texture*> tex;
    for (auto& t : texIn) tex.push_back(&t);
    std::stable_sort(tex.begin(), tex.end(), [](const Gen8Texture* a, const Gen8Texture* b) { return a->hash < b->hash; });
    const size_t n = tex.size();
    if (rootOff == (size_t)-1) rootOff = sys.Alloc(0x40, 16);
    size_t hashesOff = sys.Alloc(std::max<size_t>(n * 4, 4), 16);
    size_t ptrsOff = sys.Alloc(std::max<size_t>(n * 8, 8), 16);
    for (size_t i = 0; i < n; i++) {
        const Gen8Texture& t = *tex[i];
        const FmtInfo* fi = ByFmt(t.fmt);
        size_t to = sys.Alloc(0x90, 16);
        size_t nameOff = sys.Alloc(t.name.size() + 1, 1);
        sys.Write(nameOff, (const uint8_t*)t.name.c_str(), t.name.size() + 1);
        size_t g = sys.AllocGfx(std::max<size_t>(t.data.size(), 16), 16);
        sys.WriteGfx(g, t.data.data(), t.data.size());
        // usage dword = 0x20000000 | 4K pages | 0x40 | usage (matches the 4 of the real ytd)
        uint32_t pages = (uint32_t)((t.data.size() + 4095) / 4096);
        if (texOffsets) (*texOffsets)[LowerName(t.name)] = to;
        sys.PackU32(to + 0x00, 0x40617568u);
        sys.PackU32(to + 0x04, 1);
        sys.PackU64(to + 0x28, Gen8Writer::SystemPtr(nameOff));
        sys.PackU16(to + 0x30, 1); sys.PackU16(to + 0x32, 0x80);
        sys.PackU32(to + 0x40, 0x20000000u | (pages << 12) | 0x40u | (t.usage & 0x1F));
        sys.PackU16(to + 0x50, t.width); sys.PackU16(to + 0x52, t.height);
        sys.PackU16(to + 0x54, 1);
        sys.PackU16(to + 0x56, (uint16_t)((size_t)t.width * fi->bytes / (fi->block * fi->block)));
        sys.PackU32(to + 0x58, fi->fourcc);
        sys.PackU8(to + 0x5D, t.levels);
        sys.PackU64(to + 0x70, Gen8Writer::GraphicsPtr(g));
        sys.PackU32(hashesOff + i * 4, t.hash);
        sys.PackU64(ptrsOff + i * 8, Gen8Writer::SystemPtr(to));
    }
    sys.PackU32(rootOff + 0x00, embedded ? 0x40577598u : 0x40571500u);
    sys.PackU32(rootOff + 0x04, 1);
    if (!embedded && pagesOff != (size_t)-1) sys.PackU64(rootOff + 0x08, Gen8Writer::SystemPtr(pagesOff));
    sys.PackU64(rootOff + 0x18, 1);
    sys.PackU64(rootOff + 0x20, Gen8Writer::SystemPtr(hashesOff));
    sys.PackU16(rootOff + 0x28, (uint16_t)n); sys.PackU16(rootOff + 0x2A, (uint16_t)n);
    sys.PackU64(rootOff + 0x30, Gen8Writer::SystemPtr(ptrsOff));
    sys.PackU16(rootOff + 0x38, (uint16_t)n); sys.PackU16(rootOff + 0x3A, (uint16_t)n);
    return rootOff;
}

std::vector<uint8_t> BuildGen8TexDictFile(const std::vector<Gen8Texture>& texIn, WriteReport& rep) {
    (void)rep;
    Gen8Writer sys(0x40);
    size_t pagesOff = sys.Alloc(0x10, 16);
    WriteGen8TexDict(sys, texIn, false, pagesOff, 0);
    Gen8Writer::Paged pg; std::string err;
    if (!sys.Finalize(pg, pagesOff, err)) throw std::runtime_error("Gen8: " + err);
    return BuildRsc7Gen8Paged(pg, 0x0D);
}

// ============================== Gen7 Writer ================================
// 2013 usage dword: (0x20000000 if usage != 0) | 4K pages of the padded size (<<12) | usage (5 bits);
// bit 27 if 1 level or side >= 256 (rule that matches the 7 textures of a_c_pig.xtd).
static uint32_t TexUsageDword(const Gen8Texture& t, size_t padTotal) {
    uint32_t pages = (uint32_t)((padTotal + 4095) / 4096);
    bool flagged = t.usage != 0;
    return (flagged ? 0x20000000u : 0u) | ((flagged && (t.levels == 1 || std::max(t.width, t.height) >= 256)) ? 0x08000000u : 0u) | (pages << 12) | (t.usage & 0x1F);
}

// Fetch dword 3: DXT/others use 0x1510 (0x1690 for normal maps); A8R8G8B8 uses 0xC14 (carbinerifle.xdr).
static uint32_t FetchDw3(const Gen8Texture& t) {
    if (t.fmt == TexFmt::A8R8G8B8) return 0xC14;
    return t.usage == 22 ? 0x1690u : 0x1510u;
}

// ---- powers of 2 (Xbox 360 does not handle NPOT textures well with tiling/mips: they came out black in the game) ----
static bool IsPot(uint32_t v) { return v && !(v & (v - 1)); }
static uint32_t PotTarget(uint32_t v, int cap) {
    uint32_t m = (uint32_t)((cap > 0 && (int)v > cap) ? cap : v);
    if (m < 4) m = 4;
    uint32_t lo = 4; while (lo * 2 <= m) lo *= 2;
    if (lo == m) return lo;
    uint32_t hi = lo * 2;
    if ((double)m >= lo * 1.41421356 && (cap <= 0 || (int)hi <= cap)) return hi;
    return lo;
}
// Rescales with area average (fractional boxes) and re-encodes; generates mip chain (down to 4x4) if `mips`.
static bool ResizeDxtPot(Gen8Texture& t, uint32_t nw, uint32_t nh, bool mips, std::string& note, const char* what) {
    const FmtInfo* fi = ByFmt(t.fmt);
    if (!fi || (t.fmt != TexFmt::DXT1 && t.fmt != TexFmt::DXT5)) return false;
    uint32_t w = t.width, h = t.height;
    if (t.data.size() < TightSize(*fi, w, h)) return false;
    std::vector<uint32_t> img((size_t)w * h);
    if (!(t.fmt == TexFmt::DXT1 ? decode_bc1(t.data.data(), w, h, img.data()) : decode_bc3(t.data.data(), w, h, img.data()))) return false;
    auto resize = [](const std::vector<uint32_t>& in, uint32_t iw, uint32_t ih, uint32_t ow, uint32_t oh) {
        std::vector<uint32_t> out((size_t)ow * oh);
        for (uint32_t y = 0; y < oh; y++) {
            double y0 = (double)y * ih / oh, y1 = (double)(y + 1) * ih / oh;
            for (uint32_t x = 0; x < ow; x++) {
                double x0 = (double)x * iw / ow, x1 = (double)(x + 1) * iw / ow, acc[4] = { 0, 0, 0, 0 }, wt = 0;
                for (uint32_t sy = (uint32_t)y0; sy < ih && sy < y1; sy++) {
                    double wy = std::min<double>(sy + 1, y1) - std::max<double>(sy, y0);
                    for (uint32_t sx = (uint32_t)x0; sx < iw && sx < x1; sx++) {
                        double wx = std::min<double>(sx + 1, x1) - std::max<double>(sx, x0), ww = wx * wy;
                        uint32_t c = in[(size_t)sy * iw + sx];
                        for (int k = 0; k < 4; k++) acc[k] += ww * ((c >> (8 * k)) & 255);
                        wt += ww;
                    }
                }
                uint32_t r = 0; for (int k = 0; k < 4; k++) { int v = wt > 0 ? (int)(acc[k] / wt + 0.5) : 0; r |= (uint32_t)std::min(255, v) << (8 * k); }
                out[(size_t)y * ow + x] = r;
            }
        }
        return out;
    };
    std::vector<uint8_t> all; uint32_t cw = nw, ch = nh; int lv = 0;
    std::vector<uint32_t> cur = (cw == w && ch == h) ? img : resize(img, w, h, cw, ch);
    for (;;) {
        std::vector<Px> px((size_t)cw * ch);
        for (size_t i = 0; i < px.size(); i++) { color_bgra c; memcpy(&c, &cur[i], 4); px[i] = { c.r, c.g, c.b, c.a }; }
        std::vector<uint8_t> o; EncodeDxt(px, cw, ch, t.fmt == TexFmt::DXT5, o);
        all.insert(all.end(), o.begin(), o.end()); lv++;
        if (!mips || std::max(cw, ch) <= 4 || lv >= 13) break;
        uint32_t nw2 = std::max(1u, cw / 2), nh2 = std::max(1u, ch / 2);
        cur = resize(cur, cw, ch, nw2, nh2); cw = nw2; ch = nh2;
    }
    char b[128]; snprintf(b, sizeof b, "%ux%u -> %ux%u (%s)", t.width, t.height, nw, nh, what); note = b;
    t.data.swap(all); t.width = (uint16_t)nw; t.height = (uint16_t)nh; t.levels = (uint8_t)lv;
    return true;
}

// Texture size limit for Xbox 360 / PS3 (little RAM): a texture larger than the limit is reduced by removing the upper mips
// (exact, lossless) or, if it has no mips, by rescaling with a 2x2 average and re-encoding (DXT1/DXT5).
static bool LimitTexSize(Gen8Texture& t, int cap, std::string& note) {
    if (cap <= 0) return false;
    const FmtInfo* fi = ByFmt(t.fmt);
    if (!fi || (int)std::max(t.width, t.height) <= cap) return false;
    uint32_t w = t.width, h = t.height; size_t off = 0; int lv = t.levels;
    while ((int)std::max(w, h) > cap && lv > 1) { off += TightSize(*fi, w, h); w = std::max(1u, w / 2); h = std::max(1u, h / 2); lv--; }
    if ((int)std::max(w, h) <= cap || lv > 1) {
        if (off > t.data.size()) return false;
        char b[96]; snprintf(b, sizeof b, "%ux%u -> %ux%u", t.width, t.height, w, h); note = b;
        t.data.erase(t.data.begin(), t.data.begin() + off);
        t.width = (uint16_t)w; t.height = (uint16_t)h; t.levels = (uint8_t)lv;
        return true;
    }
    // no mips (lv == 1) and still large: rescale to a power of 2
    return ResizeDxtPot(t, PotTarget(t.width, cap), PotTarget(t.height, cap), false, note, "rescaled");
}


// Uncompressed textures (A8R8G8B8) take 4x-8x more RAM than DXT; the Xbox 360/PS3 have very little streaming
// memory (a car with a 512x512 A8R8G8B8 + mips takes 1.4 MB in that texture alone and the game stays
// loading and crashes). Those >= 64x64 are converted to DXT1 (opaque) or DXT5.
static bool A8ToDxt(Gen8Texture& t) {
    if (t.fmt != TexFmt::A8R8G8B8 || t.width < 64 || t.height < 64 || t.data.empty()) return false;
    size_t need = 0; { uint32_t w = t.width, h = t.height; for (uint32_t L = 0; L < t.levels; L++) { need += (size_t)w * h * 4; w = std::max(1u, w / 2); h = std::max(1u, h / 2); } }
    if (t.data.size() < need) return false;
    bool anyAlpha = false; for (size_t i = 3; i < need; i += 4) if (t.data[i] != 255) { anyAlpha = true; break; }
    std::vector<uint8_t> out; size_t off = 0; uint32_t w = t.width, h = t.height;
    for (uint32_t L = 0; L < t.levels; L++) {
        std::vector<Px> im((size_t)w * h);
        for (size_t i = 0; i < im.size(); i++) { const uint8_t* q = &t.data[off + i * 4]; im[i] = { q[2], q[1], q[0], q[3] }; }
        EncodeDxt(im, w, h, anyAlpha, out);
        off += (size_t)w * h * 4; w = std::max(1u, w / 2); h = std::max(1u, h / 2);
    }
    t.data.swap(out); t.fmt = anyAlpha ? TexFmt::DXT5 : TexFmt::DXT1;
    return true;
}

// Memory saving (Xbox 360 / PS3 have very little streaming RAM; unnecessarily large textures make the
// game lower the LODs / models of the area): a DXT5 texture whose alpha is 255 in all blocks is saved as DXT1
// (half the size, same visual result). Returns true if it converted.
static bool Dxt5OpaqueToDxt1(Gen8Texture& t) {
    if (t.fmt != TexFmt::DXT5 || t.data.empty() || (t.data.size() & 15)) return false;
    const size_t nb = t.data.size() / 16;
    for (size_t i = 0; i < nb; i++) {                         // BC4 alpha: a0=a1=255 and all indices at 0 (everything = 255)
        const uint8_t* b = &t.data[i * 16];
        if (b[0] != 255) return false;
        if (b[1] == 255) {                                    // a0 == a1 == 255 (6-value mode): only index 6 would give alpha 0
            uint64_t bits = 0; for (int k = 0; k < 6; k++) bits |= (uint64_t)b[2 + k] << (8 * k);
            for (int p = 0; p < 16; p++) if (((bits >> (3 * p)) & 7) == 6) return false;
            continue;
        }
        // a0 = 255, a1 < 255: index 0 -> 255 ; it is only opaque if all 16 indices (3 bits) are 0
        for (int k = 2; k < 8; k++) if (b[k]) return false;
    }
    std::vector<uint8_t> o(nb * 8);
    for (size_t i = 0; i < nb; i++) {
        const uint8_t* c = &t.data[i * 16 + 8];
        uint16_t c0 = (uint16_t)(c[0] | (c[1] << 8)), c1 = (uint16_t)(c[2] | (c[3] << 8));
        uint32_t idx = (uint32_t)c[4] | ((uint32_t)c[5] << 8) | ((uint32_t)c[6] << 16) | ((uint32_t)c[7] << 24);
        if (c0 < c1) {                                        // DXT5 always uses 4 colors; in DXT1 c0<=c1 would be 3: the endpoints are swapped
            std::swap(c0, c1);
            uint32_t n = 0;
            for (int p = 0; p < 16; p++) { uint32_t v = (idx >> (2 * p)) & 3; v = v == 0 ? 1 : v == 1 ? 0 : v == 2 ? 3 : 2; n |= v << (2 * p); }
            idx = n;
        } else if (c0 == c1) {                                // 4 equal colors: index 3 would be transparent in DXT1
            idx = 0;
        }
        uint8_t* d = &o[i * 8];
        d[0] = (uint8_t)c0; d[1] = (uint8_t)(c0 >> 8); d[2] = (uint8_t)c1; d[3] = (uint8_t)(c1 >> 8);
        d[4] = (uint8_t)idx; d[5] = (uint8_t)(idx >> 8); d[6] = (uint8_t)(idx >> 16); d[7] = (uint8_t)(idx >> 24);
    }
    t.data.swap(o); t.fmt = TexFmt::DXT1;
    return true;
}

int WriteGen7TexDict(Builder& B, const std::vector<Gen8Texture>& texIn, bool embedded, int pagesBlk, int rootBlk, std::map<std::string, int>* texBlocks, bool cell) {
    std::vector<Gen8Texture> optTex;
    for (auto& t : texIn) {
        if (cell && t.fmt != TexFmt::DXT1 && t.fmt != TexFmt::DXT3 && t.fmt != TexFmt::DXT5) {
            fprintf(stderr, "WARNING: texture '%s': format not supported on PS3 (DXT1/3/5 only); skipped.\n", t.name.c_str());
            continue;
        }
        optTex.push_back(t);
    }
    if (!g_texKeepBlob.empty() && !embedded) {
        std::vector<Gen8Texture> kept; int dropped = 0; size_t dropB = 0;
        for (auto& t : optTex) {
            std::string ln = LowerName(t.name);
            if (g_texKeepBlob.find(ln) != std::string::npos) kept.push_back(t);
            else { dropped++; dropB += t.data.size(); }
        }
        if (dropped && !kept.empty()) { fprintf(stderr, "INFO: %d texture(s) not referenced by the model omitted (saving %.2f MB).\n", dropped, dropB / 1048576.0); optTex.swap(kept); }
    }
    if (optTex.empty()) return -1;
    { size_t b0 = 0, a0 = 0; int nl = 0;
      for (auto& t : optTex) { b0 += t.data.size(); std::string note; if (LimitTexSize(t, g_maxTexSize, note)) { nl++; fprintf(stderr, "INFO: texture '%s' %s (limit %d due to Xbox 360 RAM).\n", t.name.c_str(), note.c_str(), g_maxTexSize); } a0 += t.data.size(); }
      if (nl) fprintf(stderr, "INFO: %d texture(s) reduced by the size limit (saving %.2f MB).\n", nl, (b0 - a0) / 1048576.0); }
    { int np = 0;
      for (auto& t : optTex) {
          if (IsPot(t.width) && IsPot(t.height)) continue;
          std::string note;
          if (ResizeDxtPot(t, PotTarget(t.width, g_maxTexSize), PotTarget(t.height, g_maxTexSize), t.levels > 1, note, "power of 2")) { np++; fprintf(stderr, "INFO: texture '%s' %s (Xbox 360 needs power-of-2 sides).\n", t.name.c_str(), note.c_str()); }
          else fprintf(stderr, "WARNING: texture '%s' (%ux%u) is not a power of 2 and its format cannot be rescaled; it may look black on console.\n", t.name.c_str(), t.width, t.height);
      }
      if (np) fprintf(stderr, "INFO: %d NPOT texture(s) rescaled to a power of 2.\n", np); }
    { size_t before = 0, after = 0; int conv = 0;
      int nA8 = 0;
      for (auto& t : optTex) { before += t.data.size(); if (A8ToDxt(t)) nA8++; if (Dxt5OpaqueToDxt1(t)) conv++; after += t.data.size(); }
      if (nA8) fprintf(stderr, "INFO: %d A8R8G8B8 texture(s) compressed to DXT (console RAM).\n", nA8);
      if (conv) fprintf(stderr, "INFO: %d DXT5 texture(s) without transparency saved as DXT1 (memory saving: %.2f MB).\n", conv, (before - after) / 1048576.0); }
    if (g_texBudgetKB > 0) {   // budget: reduce the largest texture one at a time (removing the top mip)
        auto total = [&]() {   // REAL size on console (each mip is padded to 128 texels, see PaddedSize)
            size_t s = 0;
            for (auto& t : optTex) { const FmtInfo* fi = ByFmt(t.fmt); if (!fi) { s += t.data.size(); continue; }
                uint32_t w = t.width, h = t.height; for (uint32_t L = 0; L < t.levels; L++) { s += PaddedSize(*fi, w, h); w = std::max(1u, w / 2); h = std::max(1u, h / 2); } }
            return s; };
        int steps = 0;
        while (total() > (size_t)g_texBudgetKB * 1024) {
            Gen8Texture* big = nullptr;
            for (auto& t : optTex) if (std::max(t.width, t.height) > 32 && (!big || t.data.size() > big->data.size())) big = &t;
            if (!big) break;
            std::string note;
            if (!LimitTexSize(*big, (int)std::max(big->width, big->height) / 2, note)) break;
            steps++;
        }
        if (steps) fprintf(stderr, "INFO: texture budget %d KB: %d mip reduction(s), total now %.2f MB.\n", g_texBudgetKB, steps, total() / 1048576.0);
    }
    { int nu = 0;   // usage by name when the ytd carries it as DEFAULT (1): the 2013 engine chooses the normal swizzle (usage 22) and the mips by usage
      for (auto& t : optTex) {
          if (t.usage > 1) continue;
          std::string n = LowerName(t.name); uint32_t u = 0;
          auto has = [&](const char* x) { return n.find(x) != std::string::npos; };
          auto ends = [&](const char* x) { size_t l = strlen(x); return n.size() >= l && n.compare(n.size() - l, l, x) == 0; };
          auto hint = g_texUsageHint.find(n);
          if (hint != g_texUsageHint.end()) u = hint->second;                  // the shader slot rules (BumpSampler = normal, SpecSampler = spec)
          else if (has("normal") || has("bump") || has("nrm") || has("_nm") || ends("_n") || ends(" n")) u = 22;
          else if (has("spec") || has("_spc") || ends("_s")) u = 23;
          else if (has("_diff") || ends("_d") || has("_dif") || has("diffuse")) u = 20;
          if (u) { t.usage = u; nu++; }
      }
      if (nu) fprintf(stderr, "INFO: %d texture(s) with DEFAULT usage classified by shader slot or name (diffuse 20 / normal 22 / specular 23).\n", nu); }
    std::vector<const Gen8Texture*> tex;
    for (auto& t : optTex) tex.push_back(&t);
    std::stable_sort(tex.begin(), tex.end(), [](const Gen8Texture* a, const Gen8Texture* b) { return a->hash < b->hash; });
    const size_t n = tex.size();
    int dict = rootBlk >= 0 ? rootBlk : B.New(false, 0x20, 16);
    int hashes = B.New(false, Align(std::max<size_t>(n * 4, 4), 16), 16);
    int ptrs = B.New(false, Align(std::max<size_t>(n * 4, 4), 16), 16);
    static const uint8_t VT_DICT[4] = { 0xe0, 0x67, 0x81, 0x00 };
    static const uint8_t VT_DICT_EMB[4] = { 0x4c, 0xad, 0x81, 0x00 };
    static const uint8_t VT_TEX[4] = { 0xa4, 0x7a, 0x85, 0x00 };
    B.Raw(dict, 0, embedded ? VT_DICT_EMB : VT_DICT, 4);
    if (!embedded && pagesBlk >= 0) B.P(dict, 4, pagesBlk);
    B.U32(dict, 0x0C, 1);
    B.P(dict, 0x10, hashes); B.U16(dict, 0x14, (uint16_t)n); B.U16(dict, 0x16, (uint16_t)n);
    B.P(dict, 0x18, ptrs);   B.U16(dict, 0x1C, (uint16_t)n); B.U16(dict, 0x1E, (uint16_t)n);

    std::vector<std::pair<int, size_t>> nameRefs;
    std::vector<std::string> names;
    for (size_t i = 0; i < n; i++) {
        const Gen8Texture& t = *tex[i];
        const FmtInfo* fi = ByFmt(t.fmt);
        B.U32(hashes, i * 4, t.hash);
        std::vector<size_t> pad; size_t padTotal = 0;
        { uint32_t w = t.width, h = t.height; for (uint32_t L = 0; L < t.levels; L++) { pad.push_back(cell ? TightSize(*fi, w, h) : PaddedSize(*fi, w, h)); padTotal += pad.back(); w = std::max(1u, w / 2); h = std::max(1u, h / 2); } }
        int data = B.New(true, padTotal, 0x1000);
        if (cell) { std::vector<uint8_t> flat(t.data.begin(), t.data.end()); flat.resize(padTotal, 0); B.Raw(data, 0, flat.data(), padTotal); }
        else {
            size_t flatOff = 0, dstOff = 0; uint32_t w = t.width, h = t.height;
            std::vector<uint8_t> buf(padTotal, 0);
            for (uint32_t L = 0; L < t.levels; L++) {
                Tile(t.data.data() + flatOff, *fi, w, h, buf.data() + dstOff, pad[L]);
                flatOff += TightSize(*fi, w, h); dstOff += pad[L];
                w = std::max(1u, w / 2); h = std::max(1u, h / 2);
            }
            B.Raw(data, 0, buf.data(), buf.size());
        }
        if (cell) {
            // grcTextureGCM (0x40) + mip offsets table (contiguous DDS chain, linear DXT blocks)
            int txc = B.New(false, 0x40, 16);
            int offs = B.New(false, Align(std::max<size_t>(8, t.levels) * 4, 16), 16);
            int cdata = data;
            uint8_t gf = t.fmt == TexFmt::DXT1 ? 0x86 : t.fmt == TexFmt::DXT3 ? 0x87 : 0x88;
            static const uint8_t VT_GCM[4] = { 0xfc, 0x58, 0x8a, 0x00 };
            B.Raw(txc, 0, VT_GCM, 4);
            B.U8(txc, 8, gf); B.U8(txc, 9, t.levels); B.U8(txc, 0xA, 2); B.U8(txc, 0xB, 0);
            B.U32(txc, 0xC, t.fmt == TexFmt::DXT1 ? 0x00006924u : 0x0000AAE4u);   // RSX remap (from the real ctd files)
            B.U16(txc, 0x10, t.width); B.U16(txc, 0x12, t.height); B.U16(txc, 0x14, 1);
            B.P(txc, 0x1C, cdata);
            B.U32(txc, 0x24, 0x00018000u);
            B.P(txc, 0x28, txc, 8);
            B.U32(txc, 0x2C, 0x20000000u | (uint32_t)padTotal);   // unidentified field: in the real ones ~ size of the mip chain
            B.P(txc, 0x34, offs);
            { size_t o = 0; uint32_t w = t.width, h = t.height; for (uint32_t L = 0; L < t.levels; L++) { B.U32(offs, L * 4, (uint32_t)o); o += pad[L]; w = std::max(1u, w / 2); h = std::max(1u, h / 2); } }
            if (texBlocks) (*texBlocks)[LowerName(t.name)] = txc;
            names.push_back(t.name); nameRefs.push_back({ txc, i });
            B.P(ptrs, i * 4, txc);
            continue;
        }
        int tx = B.New(false, 0x40, 16);
        int d3 = B.New(false, 0x40, 16);
        B.Raw(tx, 0, VT_TEX, 4);
        B.U32(tx, 0x24, embedded ? 0x00010000u : 0x00018000u);   // embedded: 0x10000 (real rifle); standalone: 0x18000 (real xtd)
        if (texBlocks) (*texBlocks)[LowerName(t.name)] = tx;
        B.U32(tx, 0x2C, TexUsageDword(t, padTotal));
        B.P(tx, 0x34, d3);
        B.U16(tx, 0x38, t.width); B.U16(tx, 0x3A, t.height);
        B.U8(tx, 0x3F, t.levels);
        names.push_back(t.name); nameRefs.push_back({ tx, i });
        B.U32(d3, 0, 0x00200003u); B.U32(d3, 4, 1);
        B.U32(d3, 0x14, 0xFFFF0000u); B.U32(d3, 0x18, 0xFFFF0000u);
        B.U32(d3, 0x1C, 0x80000002u | (((Blocks(t.width, fi->block) + 31) / 32 * 32 * fi->block / 32) << 22));
        B.P(d3, 0x20, data, 0, fi->xenos);
        B.U32(d3, 0x24, (uint32_t)(t.width - 1) | ((uint32_t)(t.height - 1) << 13));
        B.U32(d3, 0x28, FetchDw3(t));
        B.U32(d3, 0x2C, (uint32_t)(t.levels - 1) << 6);
        if (t.levels > 1) B.P(d3, 0x30, data, pad[0], 0xA00);
        else B.U32(d3, 0x30, 0x200);
        B.P(ptrs, i * 4, tx);
    }
    size_t total = 0; std::vector<size_t> strOff(n);
    for (size_t i = 0; i < n; i++) { strOff[i] = total; total += names[i].size() + 1; }
    int strBlk = B.New(false, std::max<size_t>(total, 1), 1);
    for (size_t i = 0; i < n; i++) B.Raw(strBlk, strOff[i], (const uint8_t*)names[i].c_str(), names[i].size() + 1);
    for (auto& r : nameRefs) B.P(r.first, 0x20, strBlk, strOff[r.second]);
    return dict;
}


int SynthesizeMissingMaps(std::vector<Gen8Texture>& tx, std::vector<std::string>* added) {
    int n = 0;
    for (auto& kv : g_texUsageHint) {
        const std::string& name = kv.first; uint32_t role = kv.second;
        if (role < 22 || name.empty() || name.rfind("vehicle_", 0) == 0 || name.rfind("plate01", 0) == 0) continue;
        bool have = false; for (auto& t : tx) if (LowerName(t.name) == name) { have = true; break; }
        if (have) continue;
        Gen8Texture t; t.name = name; t.hash = JenkinsHash(name); t.width = t.height = 64; t.levels = 7; t.fmt = TexFmt::DXT1; t.usage = role;
        const uint16_t c565 = role == 22 ? (uint16_t)((16u << 11) | (32u << 5) | 31u) : (uint16_t)((16u << 11) | (32u << 5) | 16u);   // flat normal (128,128,255) / spec (128,128,128)
        for (int l = 0, w = 64; l < 7; l++, w = std::max(1, w / 2)) {
            size_t blocks = (size_t)std::max(1, w / 4) * std::max(1, w / 4);
            for (size_t b = 0; b < blocks; b++) { uint8_t blk[8] = { (uint8_t)(c565 & 0xFF), (uint8_t)(c565 >> 8), (uint8_t)(c565 & 0xFF), (uint8_t)(c565 >> 8), 0, 0, 0, 0 }; t.data.insert(t.data.end(), blk, blk + 8); }
        }
        tx.push_back(std::move(t)); n++;
        if (added) added->push_back(name + (role == 22 ? " (flat normal)" : " (gray spec)"));
    }
    return n;
}

bool BuildGen7TexDictFile(const std::vector<Gen8Texture>& texIn, gtac::Platform target,
                          gtac::Rsc7File& out, WriteReport& rep) {
    rep = WriteReport{};
    if (target == gtac::Platform::PC) { rep.error = "PC target is not 2013."; return false; }
    const bool cell = target == gtac::Platform::Cell;
    if (texIn.empty() || texIn.size() > 0xFFFF) { rep.error = "Dictionary empty or too large."; return false; }
    Builder B(true);
    int dict = B.New(false, 0x20, 16);
    int pages = B.New(false, 0x10, 16);
    B.pageInfoBlk = pages;
    if (WriteGen7TexDict(B, texIn, false, pages, dict, nullptr, cell) < 0) { rep.error = "No convertible texture (PS3 only supports DXT1/3/5)."; return false; }
    uint32_t fp = 0, fv = 0; std::string err;
    if (!(cell ? B.Layout(4096, fp, fv, err, 5504) : B.Layout(8192, fp, fv, err))) { rep.error = err; return false; }
    out = gtac::Rsc7File{};
    out.SourcePlatform = target;
    B.Emit(out.Physical, out.Virtual);
    out.Header.Version = 0x0D;
    out.Header.FlagsPhys = fp;
    out.Header.FlagsVirt = fv | (0xDu << 28);
    rep.physicalSize = out.Physical.size(); rep.virtualSize = out.Virtual.size();
    return true;
}

} // namespace gtac::gen8
