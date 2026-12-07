// SMap.cpp - GTAConverter. Ver SMap.h.
#include "SMap.h"
#include "../Endian.h"
#include <cstring>
#include <cstdio>
#include <algorithm>

namespace gtac::gen8::sm {

static size_t Al16(size_t v) { return (v + 15) & ~(size_t)15; }

const uint8_t* Conv::At(uint64_t ptr, size_t need) const {
    if (!ptr) return nullptr;
    if ((ptr >> 28) != 5) throw std::runtime_error("SMap: pointer outside the system block (0x" + std::to_string(ptr) + ")");
    uint64_t off = ptr & 0x0FFFFFFFull;
    if (off + need > src.size()) throw std::runtime_error("SMap: pointer out of range (offset " + std::to_string(off) + ", " + std::to_string(need) + " bytes)");
    return src.data() + off;
}

uint64_t Conv::RdPtr(const uint8_t* p) const {
    if (toG8) { uint32_t v; memcpy(&v, p, 4); return Swap32(v); }
    uint64_t v; memcpy(&v, p, 8);
    if (v >> 32) {   // garbage in a pointer field (uninitialized padding): treated as null
        if (badPtrs++ < 3) { char b[160]; snprintf(b, sizeof b, "SMap: Gen8 pointer field with garbage 0x%llx -> null (%s +0x%x)", (unsigned long long)v, ctxName, ctxOff); warnings.push_back(b); }
        return 0;
    }
    return v;
}

uint64_t Conv::Num(const uint8_t* s, int bytes) const {
    uint64_t v = 0;
    if (toG8) for (int i = 0; i < bytes; i++) v = (v << 8) | s[i];          // BE
    else for (int i = bytes - 1; i >= 0; i--) v = (v << 8) | s[i];          // LE
    return v;
}

static void PutNum(bool dstBE, uint8_t* d, uint64_t v, int bytes) {
    for (int i = 0; i < bytes; i++) {
        uint8_t b = (uint8_t)(v >> (8 * i));
        if (dstBE) d[bytes - 1 - i] = b; else d[i] = b;
    }
}

int Conv::Str(uint64_t sptr) {
    if (!sptr) return -1;
    auto it = strMemo.find(sptr); if (it != strMemo.end()) return it->second;
    const uint8_t* p = At(sptr, 1);
    size_t mx = src.size() - (size_t)(p - src.data()), l = 0;
    while (l < mx && p[l]) l++;
    int h = dst.Alloc(Al16(l + 1), 16);
    dst.Write(h, 0, p, l);
    strMemo[sptr] = h;
    return h;
}

int Conv::ScalarArray(const uint8_t* a, size_t count, size_t alloc, int esz, int ew) {
    size_t bytes = count * (size_t)esz;
    int h = dst.Alloc(Al16(std::max(bytes, alloc * (size_t)esz) ? std::max(bytes, alloc * (size_t)esz) : 1), 16);
    std::vector<uint8_t> t(bytes, 0); if (a && bytes) memcpy(t.data(), a, bytes);
    if (ew > 1) for (size_t i = 0; i + ew <= bytes; i += ew) for (int k = 0; k < ew / 2; k++) std::swap(t[i + k], t[i + ew - 1 - k]);
    dst.Write(h, 0, t.data(), bytes);
    return h;
}

int Conv::StructArray(int def, uint64_t sptr, size_t count) {
    const Def& d = reg.defs[def];
    size_t ss = toG8 ? d.size7 : d.size8, ds = toG8 ? d.size8 : d.size7;
    const uint8_t* a = At(sptr, count * ss);
    int h = dst.Alloc(Al16(count * ds ? count * ds : 1), 16);
    std::vector<uint8_t> buf(count * ds, 0);
    std::vector<Fix> fixes;
    for (size_t i = 0; i < count; i++) Fill(d, a + i * ss, buf.data() + i * ds, i * ds, fixes);
    dst.Write(h, 0, buf.data(), buf.size());
    for (auto& f : fixes) dst.Ptr(h, f.off, f.target, f.toff);
    return h;
}

size_t Conv::CountOf(const Def& d, int cf, const uint8_t* s) const {
    const Fld& c = d.f[(size_t)cf];
    int so = toG8 ? c.o7 : c.o8;
    int w = c.k == '4' ? 4 : (c.k == '2' || c.k == 'W') ? 2 : 1;
    return (size_t)Num(s + so, w);
}

int Conv::PtrArray(int def, uint64_t sptr, size_t count) {
    const uint8_t* a = At(sptr, count * SrcPtr());
    size_t dp = toG8 ? 8 : 4;
    int h = dst.Alloc(Al16(count * dp ? count * dp : 1), 16);
    for (size_t i = 0; i < count; i++) {
        int t = def >= 0 ? Struct(def, RdPtr(a + i * SrcPtr())) : Str(RdPtr(a + i * SrcPtr()));
        if (t >= 0) dst.Ptr(h, i * dp, t);
    }
    return h;
}

size_t Conv::SrcSpan(const Fld& f) const {
    size_t p = SrcPtr();
    switch (f.k) {
        case 'V': case 'U': return p;
        case '4': case 'F': return 4 * (size_t)f.n;
        case '2': case 'W': return 2 * (size_t)f.n;
        case '1': case 'R': return (size_t)f.n;
        case 'B': return toG8 ? 4 : 1;
        case '8': return 8;
        case 'z': case 'P': case 'S': case 'H': case 'A': case 'Q': return p;
        case 'L': case 'M': return p + 4;
    }
    return 0;
}

void Conv::Fill(const Def& d, const uint8_t* s, uint8_t* buf, size_t base, std::vector<Fix>& fixes) {
    {
        size_t ssz = toG8 ? d.size7 : d.size8;
        std::vector<char> cov(ssz, 0);
        for (const Fld& f : d.f) {
            int so = toG8 ? f.o7 : f.o8; if (so < 0) continue;
            size_t sp = SrcSpan(f);
            for (size_t i = 0; i < sp && (size_t)so + i < ssz; i++) cov[(size_t)so + i] = 1;
        }
        auto& u = uncovered[d.name];
        for (size_t i = 0; i < ssz; i++) if (!cov[i] && s[i]) { int o4 = (int)(i & ~(size_t)3); if (std::find(u.begin(), u.end(), o4) == u.end()) u.push_back(o4); }
    }
    const bool dstBE = !toG8;
    const auto& tm = toG8 ? d.tmpl8 : d.tmpl7;
    const size_t dsz = toG8 ? d.size8 : d.size7;
    if (tm.size() == dsz) memcpy(buf, tm.data(), dsz);
    for (size_t fi = 0; fi < d.f.size(); fi++) {
        const Fld& f = d.f[fi];
        int so = toG8 ? f.o7 : f.o8, dof = toG8 ? f.o8 : f.o7;
        if (dof < 0) continue;
        if (f.k == 'U') {
            if (toG8) { PutNum(false, buf + dof, f.v8, 4); PutNum(false, buf + dof + 4, 1, 4); }
            else memcpy(buf + dof, f.v7, 4);
            continue;
        }
        if (f.k == 'V') {
            if (toG8) { PutNum(false, buf + dof, d.v8, 4); PutNum(false, buf + dof + 4, 1, 4); }
            else memcpy(buf + dof, d.v7, 4);
            continue;
        }
        if (so < 0) continue;
        const uint8_t* sp = s + so;
        ctxName = d.name.c_str(); ctxOff = so;
        switch (f.k) {
            case '4': case '2': case 'W': {
                int w = f.k == '4' ? 4 : 2;
                for (int i = 0; i < f.n; i++) PutNum(dstBE, buf + dof + i * w, Num(sp + i * w, w), w);
                break;
            }
            case 'F': {   // floats: NaNs (padding 0x7FC00001 / 0x7F800001) are replaced by f.v8
                for (int i = 0; i < f.n; i++) {
                    uint32_t u = (uint32_t)Num(sp + i * 4, 4); float fl; memcpy(&fl, &u, 4);
                    if (fl != fl) u = f.v8;
                    PutNum(dstBE, buf + dof + i * 4, u, 4);
                }
                break;
            }
            case '1': case 'R': memcpy(buf + dof, sp, (size_t)f.n); break;
            case 'B': {   // float Gen7 (BE) <-> byte Gen8 (e.g. ShadowBlur of the lights)
                if (toG8) { uint32_t u = (uint32_t)Num(sp, 4); float fl; memcpy(&fl, &u, 4); int v = (fl != fl) ? 0 : (int)(fl + 0.5f); buf[dof] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }
                else { float fl = (float)sp[0]; uint32_t u; memcpy(&u, &fl, 4); PutNum(true, buf + dof, u, 4); }
                break;
            }
            case '8': PutNum(dstBE, buf + dof, Num(sp, 8), 8); break;
            case 'z': PutNum(dstBE, buf + dof, Num(sp, (int)SrcPtr()), toG8 ? 8 : 4); break;
            case 'P': {
                int t = Struct(f.def, RdPtr(sp));
                if (t >= 0) fixes.push_back({ base + (size_t)dof, t });
                break;
            }
            case 'S': {
                int t = Str(RdPtr(sp));
                if (t >= 0) fixes.push_back({ base + (size_t)dof, t });
                break;
            }
            case 'H': {
                int t = hooks.at((size_t)f.hook)(*this, RdPtr(sp), s);
                if (t >= 0) fixes.push_back({ base + (size_t)dof, t });
                break;
            }
            case 'L': case 'M': {
                uint64_t ptr = RdPtr(sp);
                size_t cs = toG8 ? 4 : 8;                       // offset of the count in the source
                size_t dc = toG8 ? 8 : 4;                       // in the target
                uint16_t cnt = (uint16_t)Num(sp + cs, 2), cap = (uint16_t)Num(sp + cs + 2, 2);
                PutNum(dstBE, buf + dof + dc, cnt, 2); PutNum(dstBE, buf + dof + dc + 2, cap, 2);
                if (ptr && cnt) {
                    int t;
                    if (f.k == 'M') t = PtrArray(f.def, ptr, cnt);
                    else if (f.def >= 0) t = StructArray(f.def, ptr, cnt);
                    else t = ScalarArray(At(ptr, (size_t)cnt * f.esz), cnt, cnt, f.esz, f.ew);
                    fixes.push_back({ base + (size_t)dof, t });
                } else if (ptr && cap && f.k == 'L' && f.def < 0) {   // reserved capacity without elements
                    fixes.push_back({ base + (size_t)dof, ScalarArray(nullptr, 0, cap, f.esz, f.ew) });
                }
                break;
            }
            case 'Q': {
                size_t cnt = CountOf(d, f.cf, s);
                uint64_t ptr = RdPtr(sp);
                if (ptr && cnt) fixes.push_back({ base + (size_t)dof, PtrArray(f.def, ptr, cnt) });
                break;
            }
            case 'A': {
                size_t cnt = CountOf(d, f.cf, s);
                uint64_t ptr = RdPtr(sp);
                if (ptr && cnt) {
                    int t;
                    if (f.def >= 0) t = StructArray(f.def, ptr, cnt);
                    else t = ScalarArray(At(ptr, cnt * (size_t)f.esz), cnt, cnt, f.esz, f.ew);
                    fixes.push_back({ base + (size_t)dof, t });
                }
                break;
            }
            default: throw std::runtime_error(std::string("SMap: unknown field type '") + f.k + "' in " + d.name);
        }
    }
}

void Conv::StructInto(int def, uint64_t sptr, int handle) {
    const Def& d = reg.defs[def];
    const uint8_t* s = At(sptr, toG8 ? d.size7 : d.size8);
    std::vector<uint8_t> buf(toG8 ? d.size8 : d.size7, 0);
    std::vector<Fix> fixes;
    memo[{ def, sptr }] = handle;
    Fill(d, s, buf.data(), 0, fixes);
    dst.Write(handle, 0, buf.data(), buf.size());
    for (auto& f : fixes) dst.Ptr(handle, f.off, f.target, f.toff);
}

void Conv::StructOverlay(int def, uint64_t sptr, int handle, size_t from, size_t to) {
    const Def& d = reg.defs[def];
    const uint8_t* s = At(sptr, toG8 ? d.size7 : d.size8);
    std::vector<uint8_t> buf(toG8 ? d.size8 : d.size7, 0);
    std::vector<Fix> fixes;
    Fill(d, s, buf.data(), 0, fixes);
    if (to > buf.size()) to = buf.size();
    dst.Write(handle, from, buf.data() + from, to - from);
    for (auto& f : fixes) if (f.off >= from && f.off < to) dst.Ptr(handle, f.off, f.target, f.toff);
}

int Conv::Struct(int def, uint64_t sptr) {
    if (!sptr) return -1;
    auto it = memo.find({ def, sptr }); if (it != memo.end()) return it->second;
    const Def& d = reg.defs[def];
    if (d.hook >= 0) { int r = hooks.at((size_t)d.hook)(*this, sptr, nullptr); memo[{ def, sptr }] = r; return r; }
    int h = dst.Alloc(toG8 ? d.size8 : d.size7, 16);
    StructInto(def, sptr, h);
    return h;
}

} // namespace gtac::gen8::sm
