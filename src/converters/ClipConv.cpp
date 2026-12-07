// ClipConv.cpp - GTAConverter
//
// Layouts (Gen7 = Xbox 360 big endian, 32-bit pointers / Gen8 = PC little endian, 64 bits).
// "raw" = bytes copied as-is (flags), "sw" = numeric value with byte-swap.
//
// ClipDictionary (root)   Gen7 0x20                         Gen8 0x40
//   vft raw +0 / pgBase +4 / animMap +0xC / flagA raw +0x10 / clips +0x14 / cap,n u16 +0x18 / flagB raw +0x1C
//   Gen8: vft +0, 1 +4, pgBase +8, animMap +0x18, flagA +0x20, clips +0x28, cap,n +0x30, flagB +0x34
// AnimationMap            Gen7 0x20 / Gen8 0x30
//   Gen7: vft +0, array +0xC, cap,n +0x10, flagA raw +0x14, flagB raw +0x18
//   Gen8: vft +0, 1 +4, array +0x18, cap,n +0x20, flagA +0x24, flagB +0x28
// Map entry (animation/clip)   Gen7 0x10: hash, ptr, next, 0   Gen8 0x20: hash, 0, ptr +8, next +0x10
// Animation               Gen7 0x40 / Gen8 0x60
//   Gen7: vft, 0, u16 u10 +8, frames +0xC, limit +0xE, duration +0x10, unk1C +0x14, maxSeq +0x24, usage +0x28,
//         seqs ptr +0x2C (n,cap u16 +0x30), bones ptr +0x34 (n,cap u16 +0x38)
//   Gen8: vft, 1, u16 u10 +0x10, frames +0x14, limit +0x16, duration +0x18, unk1C +0x1C, maxSeq +0x38, usage +0x3C,
//         seqs +0x40 (n,cap +0x48), bones +0x50 (n,cap +0x58)
// Sequence (0x20 header identical in both, swapped fields) + data (see ConvertSeqData).
// ClipBase/ClipAnimation  Gen7 0x40 / Gen8 0x70
//   Gen7: vft, 0, type u32 +8, name +0xC, len,cap u16 +0x10, root(0x50000000) +0x14, tags +0x1C, props +0x20,
//         1 +0x24, anim +0x28, start +0x2C, end +0x30, rate +0x34
//   Gen8: vft, 1, type u32 +0x10, name +0x18, len,cap +0x20, root +0x28, 1 +0x30, tags +0x38, props +0x40,
//         1 +0x48, anim +0x50, start +0x58, end +0x5C, rate +0x60
// ClipTagList: Gen7 0x10 (ptr, n1/n2 u16, hasBlockTag raw +8)   Gen8 0x20 (ptr, n1/n2 +8, hasBlockTag raw +0x10)
// ClipPropertyMap: Gen7 0x10 (array, cap,n u16, flag raw +8)     Gen8 0x10 (array, cap,n +8, flag raw +0xC)
// ClipProperty: Gen7 0x20 (vft, 0, 0, nameHash +0xC, attrs +0x10, n,cap +0x14, unkHash +0x1C)
//               Gen8 0x40 (vft, 1, ..., nameHash +0x18, attrs +0x20, n,cap +0x28, unkHash +0x38)
// ClipTag = ClipProperty + start, end, ptr to the ClipTagList: Gen7 +0x20/+0x24/+0x28 (0x30), Gen8 +0x40/+0x44/+0x48 (0x50)
// Attribute: Gen7 0x20 (vft, type u32 +4, 0, nameHash +0xC, value +0x10)  Gen8 0x30 (vft, 1, type +8, nameHash +0x18, value +0x20)
#include "ClipConv.h"
#include "../Endian.h"
#include <algorithm>
#include <cstring>
#include <map>
#include <stdexcept>

namespace gtac::gen8 {

namespace {

// ---- VFTs --------------------------------------------------------------------------------
// Gen8 (values from the real ycd p_cargo_chute_s.ycd and from the CodeWalker/Clip.cs examples).
constexpr uint32_t V8_DICT = 0x40570818u, V8_ANIMMAP = 0x405a5c08u, V8_ANIM = 0x405a58f0u, V8_CLIP = 0x405a4088u,
                   V8_PROP = 0x406110f8u, V8_TAG = 0x40611128u;
uint32_t AttrVft8(uint32_t type) {
    switch (type) {
        case 1: return 0x40615078u; case 2: return 0x406150e8u; case 3: return 0x40615158u; case 4: return 0x406151c8u;
        case 6: return 0x40615218u; case 8: return 0x40615318u; case 12: return 0x40615498u;
    }
    return 0x406150e8u;
}
// Gen7 (raw bytes of the real xcd maude_mcs_1-5.xcd).
const uint8_t V7_DICT[4]   = { 0x14, 0x56, 0x81, 0x00 };
const uint8_t V7_ANIMMAP[4]= { 0xa4, 0x52, 0x84, 0x00 };
const uint8_t V7_ANIM[4]   = { 0xf0, 0x4f, 0x84, 0x00 };
const uint8_t V7_CLIP[4]   = { 0x1c, 0x3e, 0x84, 0x00 };
const uint8_t V7_PROP[4]   = { 0xac, 0x6f, 0x8a, 0x00 };
const uint8_t V7_TAG[4]    = { 0xe0, 0xa3, 0x8a, 0x00 };
const uint8_t* AttrVft7(uint32_t type) {
    static const uint8_t a1[4] = { 0x00, 0x00, 0x00, 0x00 };   // Float: no real example (left null; the engine sets the vftable on load)
    static const uint8_t a2[4] = { 0xa8, 0xa4, 0x8a, 0x00 }, a4[4] = { 0x38, 0xa5, 0x8a, 0x00 },
                         a6[4] = { 0x60, 0xa5, 0x8a, 0x00 }, a8[4] = { 0x00, 0xa6, 0x8a, 0x00 };
    switch (type) { case 2: return a2; case 4: return a4; case 6: return a6; case 8: return a8; }
    return a1;
}

constexpr size_t NPOS = (size_t)-1;

// ---- Sequence data ----------------------------------------------------------------------------
// The operation is its own inverse: u32 swap in [0, cl), u16 swap in [cl, refs), refs = (u8,u8,u16,u16).
bool ConvertSeqData(std::vector<uint8_t>& d, const ClSeq& h, std::string& err) {
    size_t cl = (size_t)h.frameOffset + (size_t)h.frameLength * h.numFrames;
    if (h.rmOffset < 0x20 || h.rmOffset - 0x20 > d.size()) { err = "Sequence: invalid RootMotionRefsOffset."; return false; }
    size_t refs = h.rmOffset - 0x20;
    int nrefs = (h.rmCounts >> 4) + (h.rmCounts & 15);
    if (cl > refs || (cl & 3) || refs + (size_t)nrefs * 6 != d.size()) { err = "Sequence: unexpected data structure."; return false; }
    for (size_t i = 0; i + 4 <= cl; i += 4) std::swap(d[i], d[i + 3]), std::swap(d[i + 1], d[i + 2]);
    for (size_t i = cl; i + 2 <= refs; i += 2) std::swap(d[i], d[i + 1]);
    for (int r = 0; r < nrefs; r++) {
        size_t o = refs + (size_t)r * 6;
        std::swap(d[o + 2], d[o + 3]); std::swap(d[o + 4], d[o + 5]);
    }
    return true;
}

// ---- Generic reading ----------------------------------------------------------------------------
struct Rd {
    const std::vector<uint8_t>& s; bool be, p64;
    size_t PtrSize() const { return p64 ? 8 : 4; }
    const uint8_t* At(uint64_t ptr, size_t need) const {
        if (!ptr) return nullptr;
        if ((ptr >> 28) != 5) return nullptr;
        uint64_t off = ptr & 0x0FFFFFFFull;
        if (off + need > s.size()) return nullptr;
        return s.data() + off;
    }
    uint16_t U16(const uint8_t* p, size_t o) const { uint16_t v; memcpy(&v, p + o, 2); return be ? Swap16(v) : v; }
    uint32_t U32(const uint8_t* p, size_t o) const { uint32_t v; memcpy(&v, p + o, 4); return be ? Swap32(v) : v; }
    float F32(const uint8_t* p, size_t o) const { uint32_t u = U32(p, o); float f; memcpy(&f, &u, 4); return f; }
    uint64_t Ptr(const uint8_t* p, size_t o) const {
        if (p64) { uint64_t v; memcpy(&v, p + o, 8); return v; }
        return U32(p, o);
    }
};

// Offsets per structure and platform.
struct Off {
    // Animation
    size_t a_u10, a_frames, a_dur, a_unk1C, a_max, a_use, a_seq, a_seqN, a_bone, a_boneN, a_size;
    // clip
    size_t c_type, c_name, c_len, c_tags, c_props, c_anim, c_start, c_size;
    // tag list
    size_t tl_n, tl_hb, tl_size;
    // prop map
    size_t pm_cap, pm_flag;
    // property
    size_t p_hash, p_attrs, p_n, p_unk, p_size;
    size_t t_start;   // ClipTag
    // attribute
    size_t at_type, at_hash, at_val;
    // map entry
    size_t me_ptr, me_next;
    // map header
    size_t m_arr, m_cap;
};
const Off O7 = { 8, 0xC, 0x10, 0x14, 0x24, 0x28, 0x2C, 0x30, 0x34, 0x38, 0x40,
                 8, 0xC, 0x10, 0x1C, 0x20, 0x28, 0x2C, 0x40,
                 4, 8, 0x10,
                 4, 8,
                 0xC, 0x10, 0x14, 0x1C, 0x20,
                 0x20,
                 4, 0xC, 0x10,
                 4, 8,
                 0xC, 0x10 };
const Off O8 = { 0x10, 0x14, 0x18, 0x1C, 0x38, 0x3C, 0x40, 0x48, 0x50, 0x58, 0x60,
                 0x10, 0x18, 0x20, 0x38, 0x40, 0x50, 0x58, 0x70,
                 8, 0x10, 0x20,
                 8, 0xC,
                 0x18, 0x20, 0x28, 0x38, 0x40,
                 0x40,
                 8, 0x18, 0x20,
                 8, 0x10,
                 0x18, 0x20 };

bool ReadProp(const Rd& r, const Off& o, uint64_t ptr, bool tag, ClProp& out, ReadReport& rep);

bool ReadAttrs(const Rd& r, const Off& o, const uint8_t* p, ClProp& out, ReadReport& rep) {
    uint16_t n = r.U16(p, o.p_n), cap = r.U16(p, o.p_n + 2);
    out.attrCap = cap;
    if (!n) return true;
    const uint8_t* arr = r.At(r.Ptr(p, o.p_attrs), (size_t)n * r.PtrSize());
    if (!arr) { rep.warnings.push_back("Property attributes out of range; skipped."); return true; }
    for (uint16_t i = 0; i < n; i++) {
        uint64_t ap = r.Ptr(arr, (size_t)i * r.PtrSize());
        const uint8_t* a = r.At(ap, o.at_val + 16);
        if (!a) { rep.warnings.push_back("Attribute out of range; skipped."); continue; }
        ClAttr at;
        at.type = r.U32(a, o.at_type);
        at.nameHash = r.U32(a, o.at_hash);
        if (at.type == 4) {
            at.strLen = r.U16(a, o.at_val + (r.p64 ? 8 : 4)); at.strCap = r.U16(a, o.at_val + (r.p64 ? 10 : 6));
            const uint8_t* sp = r.At(r.Ptr(a, o.at_val), 1);
            if (sp) { size_t mx = r.s.size() - (size_t)(sp - r.s.data()); size_t l = 0; while (l < mx && sp[l]) l++; at.str.assign((const char*)sp, l); }
        } else {
            for (int k = 0; k < 4; k++) at.v[k] = r.U32(a, o.at_val + 4 * k);
            if (at.type != 1 && at.type != 2 && at.type != 3 && at.type != 6 && at.type != 8 && at.type != 12)
                rep.warnings.push_back("Attribute of unknown type " + std::to_string(at.type) + "; the raw value is copied.");
        }
        out.attrs.push_back(std::move(at));
    }
    return true;
}

bool ReadProp(const Rd& r, const Off& o, uint64_t ptr, bool tag, ClProp& out, ReadReport& rep) {
    const uint8_t* p = r.At(ptr, tag ? o.t_start + 12 : o.p_size);
    if (!p) { rep.warnings.push_back("Property out of range; skipped."); return false; }
    out.nameHash = r.U32(p, o.p_hash); out.unkHash = r.U32(p, o.p_unk);
    out.isTag = tag;
    if (tag) { out.start = r.F32(p, o.t_start); out.end = r.F32(p, o.t_start + 4); }
    return ReadAttrs(r, o, p, out, rep);
}

bool ReadTagList(const Rd& r, const Off& o, uint64_t ptr, ClTagList& out, ReadReport& rep) {
    const uint8_t* p = r.At(ptr, o.tl_size);
    if (!p) return false;
    uint16_t n1 = r.U16(p, o.tl_n); out.count2 = r.U16(p, o.tl_n + 2);
    memcpy(out.hasBlockTag, p + o.tl_hb, 4);
    if (!n1) return true;
    const uint8_t* arr = r.At(r.Ptr(p, 0), (size_t)n1 * r.PtrSize());
    if (!arr) { rep.warnings.push_back("Tag list out of range; skipped."); return true; }
    for (uint16_t i = 0; i < n1; i++) {
        ClProp t;
        if (ReadProp(r, o, r.Ptr(arr, (size_t)i * r.PtrSize()), true, t, rep)) out.tags.push_back(std::move(t));
    }
    return true;
}

bool ReadPropMap(const Rd& r, const Off& o, uint64_t ptr, ClPropMap& out, ReadReport& rep) {
    const uint8_t* p = r.At(ptr, 0x10);
    if (!p) return false;
    out.cap = r.U16(p, o.pm_cap);
    memcpy(out.flag, p + o.pm_flag, 4);
    out.buckets.assign(out.cap, {});
    const uint8_t* arr = out.cap ? r.At(r.Ptr(p, 0), (size_t)out.cap * r.PtrSize()) : nullptr;
    if (out.cap && !arr) { rep.warnings.push_back("Property map out of range; skipped."); out.cap = 0; out.buckets.clear(); return true; }
    for (uint16_t b = 0; b < out.cap; b++) {
        uint64_t e = r.Ptr(arr, (size_t)b * r.PtrSize());
        for (int guard = 0; e && guard < 4096; guard++) {
            const uint8_t* ep = r.At(e, o.me_next + r.PtrSize());
            if (!ep) { rep.warnings.push_back("Property map entry out of range; skipped."); break; }
            ClPropEntry pe; pe.hash = r.U32(ep, 0);
            if (ReadProp(r, o, r.Ptr(ep, o.me_ptr), false, pe.prop, rep)) out.buckets[b].push_back(std::move(pe));
            e = r.Ptr(ep, o.me_next);
        }
    }
    return true;
}

// Hash -> object map (animations or clips): returns buckets with (hash, ptr).
struct RawRef { uint32_t hash; uint64_t ptr; };
bool ReadMap(const Rd& r, const Off& o, const uint8_t* hdr, uint16_t cap, std::vector<std::vector<RawRef>>& out, ReadReport& rep, const char* what) {
    out.assign(cap, {});
    const uint8_t* arr = cap ? r.At(r.Ptr(hdr, o.m_arr), (size_t)cap * r.PtrSize()) : nullptr;
    if (cap && !arr) { rep.error = std::string("Map of ") + what + " out of range."; return false; }
    for (uint16_t b = 0; b < cap; b++) {
        uint64_t e = r.Ptr(arr, (size_t)b * r.PtrSize());
        for (int guard = 0; e && guard < 4096; guard++) {
            const uint8_t* ep = r.At(e, o.me_next + r.PtrSize());
            if (!ep) { rep.warnings.push_back(std::string("Map entry of ") + what + " out of range; skipped."); break; }
            out[b].push_back({ r.U32(ep, 0), r.Ptr(ep, o.me_ptr) });
            e = r.Ptr(ep, o.me_next);
        }
    }
    return true;
}

bool ReadAnim(const Rd& r, const Off& o, uint64_t ptr, ClAnim& a, ReadReport& rep) {
    const uint8_t* p = r.At(ptr, o.a_size);
    if (!p) { rep.warnings.push_back("Animation out of range; skipped."); return false; }
    a.u10 = r.U16(p, o.a_u10);
    a.frames = r.U16(p, o.a_frames); a.limit = r.U16(p, o.a_frames + 2);
    a.duration = r.F32(p, o.a_dur); a.unk1C = r.U32(p, o.a_unk1C);
    a.maxSeq = r.U32(p, o.a_max); a.usage = r.U32(p, o.a_use);
    uint16_t sn = r.U16(p, o.a_seqN); a.seqCap = r.U16(p, o.a_seqN + 2);
    uint16_t bn = r.U16(p, o.a_boneN); a.boneCap = r.U16(p, o.a_boneN + 2);
    const uint8_t* sa = sn ? r.At(r.Ptr(p, o.a_seq), (size_t)sn * r.PtrSize()) : nullptr;
    if (sn && !sa) { rep.warnings.push_back("Sequence list out of range."); return true; }
    for (uint16_t i = 0; i < sn; i++) {
        const uint8_t* sq = r.At(r.Ptr(sa, (size_t)i * r.PtrSize()), 0x20);
        if (!sq) { rep.warnings.push_back("Sequence out of range; skipped."); continue; }
        ClSeq s;
        s.unk00 = r.U32(sq, 0); uint32_t dl = r.U32(sq, 4);
        s.frameOffset = r.U32(sq, 0xC); s.rmOffset = r.U32(sq, 0x10);
        s.numFrames = r.U16(sq, 0x16); s.frameLength = r.U16(sq, 0x18); s.iqInts = r.U16(sq, 0x1A);
        s.qBits = r.U16(sq, 0x1C); s.chunk = sq[0x1E]; s.rmCounts = sq[0x1F];
        const uint8_t* dp = r.At(r.Ptr(sa, (size_t)i * r.PtrSize()) + 0x20, dl);
        if (!dp) { rep.warnings.push_back("Sequence data out of range; skipped."); continue; }
        s.data.assign(dp, dp + dl);
        if (r.be) {
            std::string err;
            if (!ConvertSeqData(s.data, s, err)) { rep.error = err; return false; }
        }
        a.seqs.push_back(std::move(s));
    }
    const uint8_t* ba = bn ? r.At(r.Ptr(p, o.a_bone), (size_t)bn * 4) : nullptr;
    if (bn && !ba) rep.warnings.push_back("Bone list out of range.");
    else for (uint16_t i = 0; i < bn; i++) { ClBone b; b.id = r.U16(ba, i * 4); b.unk0 = ba[i * 4 + 2]; b.track = ba[i * 4 + 3]; a.bones.push_back(b); }
    return true;
}

bool ReadClips(const Rd& r, ClipDict& d, ReadReport& rep) {
    const Off& o = r.p64 ? O8 : O7;
    const size_t rootSize = r.p64 ? 0x40 : 0x20;
    const uint8_t* root = r.At(0x50000000u, rootSize);
    if (!root) { rep.error = "System block too small."; return false; }
    size_t ofA = r.p64 ? 0x18 : 0xC, ofFA = r.p64 ? 0x20 : 0x10, ofC = r.p64 ? 0x28 : 0x14, ofN = r.p64 ? 0x30 : 0x18, ofFB = r.p64 ? 0x34 : 0x1C;
    memcpy(d.rootFlagA, root + ofFA, 4); memcpy(d.rootFlagB, root + ofFB, 4);
    d.clipCap = r.U16(root, ofN);
    const uint8_t* am = r.At(r.Ptr(root, ofA), r.p64 ? 0x30 : 0x20);
    if (!am) { rep.error = "There is no AnimationMap: it does not look like a Clip Dictionary."; return false; }
    size_t amN = r.p64 ? 0x20 : 0x10, amFA = r.p64 ? 0x24 : 0x14, amFB = r.p64 ? 0x28 : 0x18;
    d.animCap = r.U16(am, amN);
    memcpy(d.amFlagA, am + amFA, 4); memcpy(d.amFlagB, am + amFB, 4);
    std::vector<std::vector<RawRef>> amap, cmap;
    Off om = o;
    if (!ReadMap(r, om, am, d.animCap, amap, rep, "animations")) return false;
    // the clip map uses the root pointer
    {
        // synthetic header: only the pointer to the array is needed
        std::vector<uint8_t> tmp(0x40, 0);
        uint64_t cp = r.Ptr(root, ofC);
        if (r.p64) memcpy(tmp.data() + o.m_arr, &cp, 8); else { uint32_t c = Swap32((uint32_t)cp); memcpy(tmp.data() + o.m_arr, &c, 4); }
        if (!ReadMap(r, om, tmp.data(), d.clipCap, cmap, rep, "clips")) return false;
    }
    // unique animations by pointer
    std::map<uint64_t, int> animIdx;
    d.animBuckets.assign(d.animCap, {});
    for (uint16_t b = 0; b < d.animCap; b++) for (auto& e : amap[b]) {
        auto it = animIdx.find(e.ptr);
        int idx;
        if (it == animIdx.end()) {
            ClAnim a;
            if (!ReadAnim(r, o, e.ptr, a, rep)) { if (!rep.error.empty()) return false; continue; }
            idx = (int)d.anims.size(); d.anims.push_back(std::move(a)); animIdx[e.ptr] = idx;
        } else idx = it->second;
        d.animBuckets[b].push_back({ e.hash, idx });
    }
    d.clipBuckets.assign(d.clipCap, {});
    for (uint16_t b = 0; b < d.clipCap; b++) for (auto& e : cmap[b]) {
        const uint8_t* cp = r.At(e.ptr, o.c_size);
        if (!cp) { rep.warnings.push_back("Clip out of range; skipped."); continue; }
        ClClip c;
        c.type = r.U32(cp, o.c_type);
        if (c.type != 1 && c.type != 2) {
            rep.warnings.push_back("Clip #" + std::to_string(e.hash) + " of unknown type " + std::to_string(c.type) + "; skipped.");
            continue;
        }
        c.nameLen = r.U16(cp, o.c_len); c.nameCap = r.U16(cp, o.c_len + 2);
        const uint8_t* np = r.At(r.Ptr(cp, o.c_name), 1);
        if (np) { size_t mx = r.s.size() - (size_t)(np - r.s.data()); size_t l = 0; while (l < mx && np[l]) l++; c.name.assign((const char*)np, l); }
        c.unk30 = r.U32(cp, r.p64 ? 0x30 : 0x18);
        auto animOf = [&](uint64_t ap) -> int {
            auto it = animIdx.find(ap);
            if (it != animIdx.end()) return it->second;
            if (!ap) return -1;
            ClAnim a;
            if (ReadAnim(r, o, ap, a, rep)) { int ix = (int)d.anims.size(); animIdx[ap] = ix; d.anims.push_back(std::move(a)); return ix; }
            return -1;
        };
        if (c.type == 1) {
            c.start = r.F32(cp, o.c_start); c.end = r.F32(cp, o.c_start + 4); c.rate = r.F32(cp, o.c_start + 8);
            c.anim = animOf(r.Ptr(cp, o.c_anim));
            if (!rep.error.empty()) return false;
        } else {
            // ClipAnimationList: Gen7 ptr +0x28, n1,n2 u16 +0x2C, duration +0x30, raw +0x34 / Gen8 ptr +0x50, n +0x58, duration +0x60, raw +0x64
            const size_t lp = r.p64 ? 0x50 : 0x28, ln = r.p64 ? 0x58 : 0x2C, ld = r.p64 ? 0x60 : 0x30, lr = r.p64 ? 0x64 : 0x34;
            const size_t esz = r.p64 ? 0x18 : 0x10, eptr = r.p64 ? 0x10 : 0xC;
            uint16_t n1 = r.U16(cp, ln); c.listCount2 = r.U16(cp, ln + 2);
            c.duration = r.F32(cp, ld); memcpy(c.listRaw, cp + lr, 4);
            if (n1) {
                const uint8_t* ea = r.At(r.Ptr(cp, lp), (size_t)n1 * esz);
                if (!ea) rep.warnings.push_back("Clip #" + std::to_string(e.hash) + ": animation list out of range; empty.");
                else for (uint16_t i = 0; i < n1; i++) {
                    const uint8_t* en = ea + (size_t)i * esz;
                    ClClip::ListEntry le;
                    le.start = r.F32(en, 0); le.end = r.F32(en, 4); le.rate = r.F32(en, 8); le.unk0C = r.U32(en, 0xC);
                    le.anim = animOf(r.Ptr(en, eptr));
                    if (!rep.error.empty()) return false;
                    c.list.push_back(le);
                }
            }
        }
        uint64_t tp = r.Ptr(cp, o.c_tags);
        if (tp && ReadTagList(r, o, tp, c.tags, rep)) c.hasTags = true;
        uint64_t pp = r.Ptr(cp, o.c_props);
        if (pp && ReadPropMap(r, o, pp, c.props, rep)) c.hasProps = true;
        int idx = (int)d.clips.size(); d.clips.push_back(std::move(c));
        d.clipBuckets[b].push_back({ e.hash, idx });
    }
    if (d.clips.empty()) { rep.error = "No convertible clip."; return false; }
    return true;
}

// ---- Gen8 writing -------------------------------------------------------------------------------
struct W8 {
    Gen8Writer& w;
    size_t PtrTo(size_t off) { return off; }
    static uint64_t P(size_t off) { return Gen8Writer::SYS_TAG | (uint64_t)off; }   // allows offset 0 (root)
    size_t Str(const std::string& s) {
        size_t o = w.Alloc(Gen8Writer::Align(s.size() + 1, 16), 16);
        w.Write(o, (const uint8_t*)s.data(), s.size());
        return o;
    }
};

size_t WriteProp8(W8& W, const ClProp& p, size_t tagListOff) {
    Gen8Writer& w = W.w;
    size_t o = w.Alloc(p.isTag ? 0x50 : 0x40, 16);
    w.PackU32(o, p.isTag ? V8_TAG : V8_PROP); w.PackU32(o + 4, 1);
    w.PackU32(o + 0x18, p.nameHash); w.PackU32(o + 0x38, p.unkHash);
    uint16_t n = (uint16_t)p.attrs.size();
    if (n) {
        size_t arr = w.Alloc(Gen8Writer::Align((size_t)n * 8, 16), 16);
        for (uint16_t i = 0; i < n; i++) {
            const ClAttr& a = p.attrs[i];
            size_t ao = w.Alloc(0x30, 16);
            w.PackU32(ao, AttrVft8(a.type)); w.PackU32(ao + 4, 1); w.PackU32(ao + 8, a.type);
            w.PackU32(ao + 0x18, a.nameHash);
            if (a.type == 4) {
                size_t so = W.Str(a.str);
                w.PackU64(ao + 0x20, W8::P(so));
                w.PackU16(ao + 0x28, a.strLen); w.PackU16(ao + 0x2A, a.strCap);
            } else for (int k = 0; k < 4; k++) w.PackU32(ao + 0x20 + 4 * k, a.v[k]);
            w.PackU64(arr + (size_t)i * 8, W8::P(ao));
        }
        w.PackU64(o + 0x20, W8::P(arr));
        w.PackU16(o + 0x28, n); w.PackU16(o + 0x2A, p.attrCap ? p.attrCap : n);
    }
    if (p.isTag) {
        w.PackF32(o + 0x40, p.start); w.PackF32(o + 0x44, p.end);
        w.PackU64(o + 0x48, W8::P(tagListOff));
    }
    return o;
}

size_t WriteTagList8(W8& W, const ClTagList& t) {
    Gen8Writer& w = W.w;
    size_t o = w.Alloc(0x20, 16);
    uint16_t n = (uint16_t)t.tags.size();
    if (n) {
        size_t arr = w.Alloc(Gen8Writer::Align((size_t)n * 8, 16), 16);
        for (uint16_t i = 0; i < n; i++) w.PackU64(arr + (size_t)i * 8, W8::P(WriteProp8(W, t.tags[i], o)));
        w.PackU64(o, W8::P(arr));
    }
    w.PackU16(o + 8, n); w.PackU16(o + 0xA, t.count2 ? t.count2 : n);
    w.Write(o + 0x10, t.hasBlockTag, 4);
    return o;
}

size_t WritePropMap8(W8& W, const ClPropMap& m) {
    Gen8Writer& w = W.w;
    size_t o = w.Alloc(0x10, 16);
    size_t arr = m.cap ? w.Alloc(Gen8Writer::Align((size_t)m.cap * 8, 16), 16) : 0;
    uint16_t cnt = 0;
    for (uint16_t b = 0; b < m.cap; b++) {
        size_t prev = NPOS;
        for (auto& e : m.buckets[b]) {
            size_t eo = w.Alloc(0x20, 16);
            w.PackU32(eo, e.hash);
            w.PackU64(eo + 8, W8::P(WriteProp8(W, e.prop, 0)));
            if (prev == NPOS) w.PackU64(arr + (size_t)b * 8, W8::P(eo)); else w.PackU64(prev + 0x10, W8::P(eo));
            prev = eo; cnt++;
        }
    }
    if (m.cap) w.PackU64(o, W8::P(arr));
    w.PackU16(o + 8, m.cap); w.PackU16(o + 0xA, cnt);
    w.Write(o + 0xC, m.flag, 4);
    return o;
}

size_t WriteAnim8(W8& W, const ClAnim& a) {
    Gen8Writer& w = W.w;
    size_t o = w.Alloc(0x60, 16);
    w.PackU32(o, V8_ANIM); w.PackU32(o + 4, 1);
    w.PackU16(o + 0x10, a.u10); w.PackU16(o + 0x14, a.frames); w.PackU16(o + 0x16, a.limit);
    w.PackF32(o + 0x18, a.duration); w.PackU32(o + 0x1C, a.unk1C);
    w.PackU32(o + 0x38, a.maxSeq); w.PackU32(o + 0x3C, a.usage);
    uint16_t sn = (uint16_t)a.seqs.size();
    if (sn) {
        size_t arr = w.Alloc(Gen8Writer::Align((size_t)sn * 8, 16), 16);
        for (uint16_t i = 0; i < sn; i++) {
            const ClSeq& s = a.seqs[i];
            size_t so = w.Alloc(0x20 + s.data.size(), 16);
            w.PackU32(so, s.unk00); w.PackU32(so + 4, (uint32_t)s.data.size());
            w.PackU32(so + 0xC, s.frameOffset); w.PackU32(so + 0x10, s.rmOffset);
            w.PackU16(so + 0x16, s.numFrames); w.PackU16(so + 0x18, s.frameLength); w.PackU16(so + 0x1A, s.iqInts);
            w.PackU16(so + 0x1C, s.qBits); w.PackU8(so + 0x1E, s.chunk); w.PackU8(so + 0x1F, s.rmCounts);
            if (!s.data.empty()) w.Write(so + 0x20, s.data.data(), s.data.size());
            w.PackU64(arr + (size_t)i * 8, W8::P(so));
        }
        w.PackU64(o + 0x40, W8::P(arr));
        w.PackU16(o + 0x48, sn); w.PackU16(o + 0x4A, a.seqCap ? a.seqCap : sn);
    }
    uint16_t bn = (uint16_t)a.bones.size();
    if (bn) {
        size_t arr = w.Alloc(Gen8Writer::Align((size_t)bn * 4, 16), 16);
        for (uint16_t i = 0; i < bn; i++) { w.PackU16(arr + i * 4, a.bones[i].id); w.PackU8(arr + i * 4 + 2, a.bones[i].unk0); w.PackU8(arr + i * 4 + 3, a.bones[i].track); }
        w.PackU64(o + 0x50, W8::P(arr));
        w.PackU16(o + 0x58, bn); w.PackU16(o + 0x5A, a.boneCap ? a.boneCap : bn);
    }
    return o;
}

// ---- Gen7 writing -------------------------------------------------------------------------------
int WriteProp7(Builder& B, const ClProp& p, int tagList) {
    int o = B.New(false, p.isTag ? 0x30 : 0x20, 16);
    B.Raw(o, 0, p.isTag ? V7_TAG : V7_PROP, 4);
    B.U32(o, 0 + 0xC, p.nameHash); B.U32(o, 0x1C, p.unkHash);
    uint16_t n = (uint16_t)p.attrs.size();
    if (n) {
        int arr = B.New(false, Align((size_t)n * 4, 16), 16);
        for (uint16_t i = 0; i < n; i++) {
            const ClAttr& a = p.attrs[i];
            int ao = B.New(false, 0x20, 16);
            B.Raw(ao, 0, AttrVft7(a.type), 4); B.U32(ao, 4, a.type); B.U32(ao, 0xC, a.nameHash);
            if (a.type == 4) {
                int so = B.New(false, Align(a.str.size() + 1, 16), 16);
                B.Raw(so, 0, (const uint8_t*)a.str.data(), a.str.size());
                B.P(ao, 0x10, so);
                B.U16(ao, 0x14, a.strLen); B.U16(ao, 0x16, a.strCap);
            } else for (int k = 0; k < 4; k++) B.U32(ao, 0x10 + 4 * k, a.v[k]);
            B.P(arr, (size_t)i * 4, ao);
        }
        B.P(o, 0x10, arr);
        B.U16(o, 0x14, n); B.U16(o, 0x16, p.attrCap ? p.attrCap : n);
    }
    if (p.isTag) {
        B.F32(o, 0x20, p.start); B.F32(o, 0x24, p.end);
        B.P(o, 0x28, tagList);
    }
    return o;
}
int WriteTagList7(Builder& B, const ClTagList& t) {
    int o = B.New(false, 0x10, 16);
    uint16_t n = (uint16_t)t.tags.size();
    if (n) {
        int arr = B.New(false, Align((size_t)n * 4, 16), 16);
        for (uint16_t i = 0; i < n; i++) B.P(arr, (size_t)i * 4, WriteProp7(B, t.tags[i], o));
        B.P(o, 0, arr);
    }
    B.U16(o, 4, n); B.U16(o, 6, t.count2 ? t.count2 : n);
    B.Raw(o, 8, t.hasBlockTag, 4);
    return o;
}
int WritePropMap7(Builder& B, const ClPropMap& m) {
    int o = B.New(false, 0x10, 16);
    int arr = m.cap ? B.New(false, Align((size_t)m.cap * 4, 16), 16) : -1;
    uint16_t cnt = 0;
    for (uint16_t b = 0; b < m.cap; b++) {
        int prev = -1;
        for (auto& e : m.buckets[b]) {
            int eo = B.New(false, 0x10, 16);
            B.U32(eo, 0, e.hash);
            B.P(eo, 4, WriteProp7(B, e.prop, -1));
            if (prev < 0) B.P(arr, (size_t)b * 4, eo); else B.P(prev, 8, eo);
            prev = eo; cnt++;
        }
    }
    if (m.cap) B.P(o, 0, arr);
    B.U16(o, 4, m.cap); B.U16(o, 6, cnt);
    B.Raw(o, 8, m.flag, 4);
    return o;
}
int WriteAnim7(Builder& B, const ClAnim& a, std::string& err) {
    int o = B.New(false, 0x40, 16);
    B.Raw(o, 0, V7_ANIM, 4);
    B.U16(o, 8, a.u10); B.U16(o, 0xC, a.frames); B.U16(o, 0xE, a.limit);
    B.F32(o, 0x10, a.duration); B.U32(o, 0x14, a.unk1C);
    B.U32(o, 0x24, a.maxSeq); B.U32(o, 0x28, a.usage);
    uint16_t sn = (uint16_t)a.seqs.size();
    if (sn) {
        int arr = B.New(false, Align((size_t)sn * 4, 16), 16);
        for (uint16_t i = 0; i < sn; i++) {
            const ClSeq& s = a.seqs[i];
            int so = B.New(false, 0x20 + s.data.size(), 16);
            B.U32(so, 0, s.unk00); B.U32(so, 4, (uint32_t)s.data.size());
            B.U32(so, 0xC, s.frameOffset); B.U32(so, 0x10, s.rmOffset);
            B.U16(so, 0x16, s.numFrames); B.U16(so, 0x18, s.frameLength); B.U16(so, 0x1A, s.iqInts);
            B.U16(so, 0x1C, s.qBits); B.U8(so, 0x1E, s.chunk); B.U8(so, 0x1F, s.rmCounts);
            std::vector<uint8_t> d = s.data;
            if (!ConvertSeqData(d, s, err)) return -1;
            if (!d.empty()) B.Raw(so, 0x20, d.data(), d.size());
            B.P(arr, (size_t)i * 4, so);
        }
        B.P(o, 0x2C, arr);
        B.U16(o, 0x30, sn); B.U16(o, 0x32, a.seqCap ? a.seqCap : sn);
    }
    uint16_t bn = (uint16_t)a.bones.size();
    if (bn) {
        int arr = B.New(false, Align((size_t)bn * 4, 16), 16);
        for (uint16_t i = 0; i < bn; i++) { B.U16(arr, i * 4, a.bones[i].id); B.U8(arr, i * 4 + 2, a.bones[i].unk0); B.U8(arr, i * 4 + 3, a.bones[i].track); }
        B.P(o, 0x34, arr);
        B.U16(o, 0x38, bn); B.U16(o, 0x3A, a.boneCap ? a.boneCap : bn);
    }
    return o;
}

} // namespace

// ============================================================================================
bool ReadGen7Clips(const Rsc7File& f, ClipDict& out, ReadReport& rep) {
    rep = ReadReport{}; out = ClipDict{};
    if (f.SourcePlatform == Platform::PC) { rep.error = "2013 little-endian (PC) Clip Dictionary not supported."; return false; }
    Rd r{ f.Physical, true, false };
    return ReadClips(r, out, rep);
}
bool ReadGen8Clips(const std::vector<uint8_t>& sys, ClipDict& out, ReadReport& rep) {
    rep = ReadReport{}; out = ClipDict{};
    Rd r{ sys, false, true };
    return ReadClips(r, out, rep);
}

std::vector<uint8_t> BuildGen8ClipsFile(const ClipDict& d, WriteReport& rep) {
    (void)rep;
    Gen8Writer w(0x40);
    W8 W{ w };
    size_t pagesOff = w.Alloc(0x10, 16);
    size_t am = w.Alloc(0x30, 16);
    // animations
    std::vector<size_t> animOff(d.anims.size());
    for (size_t i = 0; i < d.anims.size(); i++) animOff[i] = WriteAnim8(W, d.anims[i]);
    auto writeMap = [&](const std::vector<std::vector<ClMapRef>>& buckets, uint16_t cap, auto&& target) -> size_t {
        size_t arr = w.Alloc(Gen8Writer::Align((size_t)cap * 8, 16), 16);
        for (uint16_t b = 0; b < cap; b++) {
            size_t prev = NPOS;
            for (auto& e : buckets[b]) {
                size_t eo = w.Alloc(0x20, 16);
                w.PackU32(eo, e.hash); w.PackU64(eo + 8, W8::P(target(e)));
                if (prev == NPOS) w.PackU64(arr + (size_t)b * 8, W8::P(eo)); else w.PackU64(prev + 0x10, W8::P(eo));
                prev = eo;
            }
        }
        return arr;
    };
    uint16_t animN = 0, clipN = 0;
    for (auto& b : d.animBuckets) animN += (uint16_t)b.size();
    for (auto& b : d.clipBuckets) clipN += (uint16_t)b.size();
    size_t animArr = writeMap(d.animBuckets, d.animCap, [&](const ClMapRef& e) { return animOff[e.idx]; });
    // clips
    std::vector<size_t> clipOff(d.clips.size());
    for (size_t i = 0; i < d.clips.size(); i++) {
        const ClClip& c = d.clips[i];
        size_t o = w.Alloc(0x70, 16); clipOff[i] = o;
        w.PackU32(o, V8_CLIP); w.PackU32(o + 4, 1); w.PackU32(o + 0x10, c.type);
        w.PackU64(o + 0x18, W8::P(W.Str(c.name)));
        w.PackU16(o + 0x20, c.nameLen ? c.nameLen : (uint16_t)c.name.size()); w.PackU16(o + 0x22, c.nameCap ? c.nameCap : (uint16_t)(c.name.size() + 1));
        w.PackU64(o + 0x28, W8::P(0));
        w.PackU32(o + 0x30, c.unk30); w.PackU32(o + 0x48, 1);
        if (c.hasTags) w.PackU64(o + 0x38, W8::P(WriteTagList8(W, c.tags)));
        if (c.hasProps) w.PackU64(o + 0x40, W8::P(WritePropMap8(W, c.props)));
        if (c.type == 2) {
            uint16_t n = (uint16_t)c.list.size();
            if (n) {
                size_t arr = w.Alloc(Gen8Writer::Align((size_t)n * 0x18, 16), 16);
                for (uint16_t k = 0; k < n; k++) {
                    const auto& e = c.list[k]; size_t eo = arr + (size_t)k * 0x18;
                    w.PackF32(eo, e.start); w.PackF32(eo + 4, e.end); w.PackF32(eo + 8, e.rate); w.PackU32(eo + 0xC, e.unk0C);
                    if (e.anim >= 0) w.PackU64(eo + 0x10, W8::P(animOff[e.anim]));
                }
                w.PackU64(o + 0x50, W8::P(arr));
            }
            w.PackU16(o + 0x58, n); w.PackU16(o + 0x5A, n);
            w.PackF32(o + 0x60, c.duration); w.Write(o + 0x64, c.listRaw, 4);
            continue;
        }
        if (c.anim >= 0) w.PackU64(o + 0x50, W8::P(animOff[c.anim]));
        w.PackF32(o + 0x58, c.start); w.PackF32(o + 0x5C, c.end); w.PackF32(o + 0x60, c.rate);
    }
    size_t clipArr = writeMap(d.clipBuckets, d.clipCap, [&](const ClMapRef& e) { return clipOff[e.idx]; });
    // AnimationMap
    w.PackU32(am, V8_ANIMMAP); w.PackU32(am + 4, 1);
    w.PackU64(am + 0x18, W8::P(animArr)); w.PackU16(am + 0x20, d.animCap); w.PackU16(am + 0x22, animN);
    w.Write(am + 0x24, d.amFlagA, 4); w.Write(am + 0x28, d.amFlagB, 4);
    // root
    w.PackU32(0, V8_DICT); w.PackU32(4, 1);
    w.PackU64(8, W8::P(pagesOff));
    w.PackU64(0x18, W8::P(am));
    w.Write(0x20, d.rootFlagA, 4);
    w.PackU64(0x28, W8::P(clipArr)); w.PackU16(0x30, d.clipCap); w.PackU16(0x32, clipN);
    w.Write(0x34, d.rootFlagB, 4);
    Gen8Writer::Paged pg; std::string err;
    if (!w.Finalize(pg, pagesOff, err)) throw std::runtime_error("Gen8: " + err);
    return BuildRsc7Gen8Paged(pg, 0x2E);
}

bool BuildGen7ClipsFile(const ClipDict& d, gtac::Platform target, gtac::Rsc7File& out, WriteReport& rep) {
    rep = WriteReport{};
    if (target == gtac::Platform::PC) { rep.error = "PC target is not 2013."; return false; }
    Builder B(true);
    int root = B.New(false, 0x20, 16);
    int pages = B.New(false, 0x10, 16);
    B.pageInfoBlk = pages;
    int am = B.New(false, 0x20, 16);
    std::vector<int> animBlk(d.anims.size());
    for (size_t i = 0; i < d.anims.size(); i++) { animBlk[i] = WriteAnim7(B, d.anims[i], rep.error); if (animBlk[i] < 0) return false; }
    auto writeMap = [&](const std::vector<std::vector<ClMapRef>>& buckets, uint16_t cap, auto&& target2) -> int {
        int arr = B.New(false, Align((size_t)cap * 4, 16), 16);
        for (uint16_t b = 0; b < cap; b++) {
            int prev = -1;
            for (auto& e : buckets[b]) {
                int eo = B.New(false, 0x10, 16);
                B.U32(eo, 0, e.hash); B.P(eo, 4, target2(e));
                if (prev < 0) B.P(arr, (size_t)b * 4, eo); else B.P(prev, 8, eo);
                prev = eo;
            }
        }
        return arr;
    };
    uint16_t animN = 0, clipN = 0;
    for (auto& b : d.animBuckets) animN += (uint16_t)b.size();
    for (auto& b : d.clipBuckets) clipN += (uint16_t)b.size();
    int animArr = writeMap(d.animBuckets, d.animCap, [&](const ClMapRef& e) { return animBlk[e.idx]; });
    std::vector<int> clipBlk(d.clips.size());
    for (size_t i = 0; i < d.clips.size(); i++) {
        const ClClip& c = d.clips[i];
        int o = B.New(false, 0x40, 16); clipBlk[i] = o;
        B.Raw(o, 0, V7_CLIP, 4); B.U32(o, 8, c.type);
        int so = B.New(false, Align(c.name.size() + 1, 16), 16);
        B.Raw(so, 0, (const uint8_t*)c.name.data(), c.name.size());
        B.P(o, 0xC, so);
        B.U16(o, 0x10, c.nameLen ? c.nameLen : (uint16_t)c.name.size()); B.U16(o, 0x12, c.nameCap ? c.nameCap : (uint16_t)(c.name.size() + 1));
        B.P(o, 0x14, root);
        B.U32(o, 0x18, c.unk30); B.U32(o, 0x24, 1);
        if (c.hasTags) B.P(o, 0x1C, WriteTagList7(B, c.tags));
        if (c.hasProps) B.P(o, 0x20, WritePropMap7(B, c.props));
        if (c.type == 2) {
            uint16_t n = (uint16_t)c.list.size();
            if (n) {
                int arr = B.New(false, Align((size_t)n * 0x10, 16), 16);
                for (uint16_t k = 0; k < n; k++) {
                    const auto& e = c.list[k]; size_t eo = (size_t)k * 0x10;
                    B.F32(arr, eo, e.start); B.F32(arr, eo + 4, e.end); B.F32(arr, eo + 8, e.rate);
                    if (e.anim >= 0) B.P(arr, eo + 0xC, animBlk[e.anim]);
                }
                B.P(o, 0x28, arr);
            }
            B.U16(o, 0x2C, n); B.U16(o, 0x2E, n);
            B.F32(o, 0x30, c.duration); B.Raw(o, 0x34, c.listRaw, 4);
            continue;
        }
        if (c.anim >= 0) B.P(o, 0x28, animBlk[c.anim]);
        B.F32(o, 0x2C, c.start); B.F32(o, 0x30, c.end); B.F32(o, 0x34, c.rate);
    }
    int clipArr = writeMap(d.clipBuckets, d.clipCap, [&](const ClMapRef& e) { return clipBlk[e.idx]; });
    B.Raw(am, 0, V7_ANIMMAP, 4);
    B.P(am, 0xC, animArr); B.U16(am, 0x10, d.animCap); B.U16(am, 0x12, animN);
    B.Raw(am, 0x14, d.amFlagA, 4); B.Raw(am, 0x18, d.amFlagB, 4);
    B.Raw(root, 0, V7_DICT, 4);
    B.P(root, 4, pages);
    B.P(root, 0xC, am);
    B.Raw(root, 0x10, d.rootFlagA, 4);
    B.P(root, 0x14, clipArr); B.U16(root, 0x18, d.clipCap); B.U16(root, 0x1A, clipN);
    B.Raw(root, 0x1C, d.rootFlagB, 4);
    uint32_t fp = 0, fv = 0; std::string err;
    if (!B.Layout(8192, fp, fv, err)) { rep.error = err; return false; }
    out = gtac::Rsc7File{};
    out.SourcePlatform = target;
    B.Emit(out.Physical, out.Virtual);
    out.Header.Version = 0x2D;
    out.Header.FlagsPhys = fp | (0x2u << 28);
    out.Header.FlagsVirt = fv | (0xDu << 28);
    rep.physicalSize = out.Physical.size(); rep.virtualSize = out.Virtual.size();
    return true;
}

} // namespace gtac::gen8
