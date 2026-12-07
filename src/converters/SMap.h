// SMap.h - GTAConverter
// Generic conversion engine for RAGE Gen7 structures (2013, Xbox 360 BE, 32-bit pointers)
// <-> Gen8 (PC, LE, 64-bit pointers) based on field TABLES with explicit offsets for each
// platform (the layouts are NOT derivable by natural alignment: Gen8 has extra/moved fields).
// Used for Cloth Dictionary (yld/xld), particles (ypt/xpt) and fragments (yft/xft).
//
// Field types (Fld::k):
//   'V' vptr: Gen7 4 raw bytes (Def::v7) <-> Gen8 u32 (Def::v8) + 1
//   '4' u32/float (swap)   '2' u16 (swap)   '1' bytes (copy, n bytes)   'R' raw bytes (copy, n bytes)
//   '8' u64 (swap) on both platforms      'z' integer of the size of a pointer (Gen7 4 bytes, Gen8 8 bytes)
//   'P' pointer to a structure (def) ; 'S' pointer to a C string ; 'H' pointer managed by a hook
//   'L' list (ptr, u16 n, u16 cap) of scalar elements (esz bytes, swap of ew bytes) or structures (def>=0)
//   'M' list of pointers to structures (def)
//   'Q' array of pointers to structures (def; def=-1 -> C strings) with count in the field `cf`
//   'A' pointer to an array whose count is the numeric field `cf` (same element types as 'L')
//   'U' embedded vptr with its own values (Fld::v7/v8)
//   'F' floats (n) with NaN replaced by Fld::v8 (bit pattern)
//   'B' Gen7 float <-> Gen8 byte (rounding)
//   'W' u16 pair: same as '2' (alias)
// Offsets: o7/o8 = -1 -> the field does not exist on that platform.
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>
#include <stdexcept>

namespace gtac::gen8::sm {

struct Fld {
    char k = 0;
    int o7 = -1, o8 = -1;
    int n = 1;            // bytes ('1','R') o repeticiones ('4','2')
    int def = -1;         // 'P','M','L','A' with structures
    int esz = 4, ew = 4;  // scalar elements: size and swap width
    int cf = -1;          // 'A': index of the field with the count
    int hook = -1;        // 'H'
    uint8_t v7[4] = {};   // 'U': embedded vptr (Gen7 bytes / Gen8 value)
    uint32_t v8 = 0;
};

struct Def {
    std::string name;
    int size7 = 0, size8 = 0;
    uint8_t v7[4] = {};
    uint32_t v8 = 0;
    std::vector<Fld> f;
    std::vector<uint8_t> tmpl8, tmpl7;   // default values for fields without a counterpart
    int hook = -1;        // if >= 0, Struct() delegates the conversion of this 'structure' to the hook
};

class Dst {
public:
    virtual ~Dst() {}
    virtual int Alloc(size_t size, size_t align) = 0;                 // returns a handle
    virtual void Write(int h, size_t off, const void* p, size_t n) = 0;
    virtual void Ptr(int h, size_t off, int target, size_t toff = 0) = 0;   // writes pointer to (target block + toff)
};

struct Registry {
    std::vector<Def> defs;
    int Add(Def d) { defs.push_back(std::move(d)); return (int)defs.size() - 1; }
};

class Conv {
public:
    using Hook = std::function<int(Conv&, uint64_t, const uint8_t*)>;   // (conv, source pointer, bytes of the parent structure)
    Conv(const Registry& r, bool toG8, const std::vector<uint8_t>& srcSys, Dst& dst)
        : reg(r), toG8(toG8), src(srcSys), dst(dst) {}
    int AddHook(Hook h) { hooks.push_back(std::move(h)); return (int)hooks.size() - 1; }

    // Converts a structure (memoized by source pointer). Returns the target handle or -1 if the pointer is null.
    int Struct(int def, uint64_t sptr);
    // Converts a structure into an already reserved block (the root).
    void StructInto(int def, uint64_t sptr, int handle);
    // Converts and writes ONLY the range [from,to) of the target block (fields and pointers inside the range).
    void StructOverlay(int def, uint64_t sptr, int handle, size_t from, size_t to);
    int CallHook(int hook, uint64_t sptr, const uint8_t* parent) { return hooks.at((size_t)hook)(*this, sptr, parent); }
    int Str(uint64_t sptr);

    const uint8_t* At(uint64_t ptr, size_t need) const;
    bool SrcBE() const { return toG8; }
    size_t SrcPtr() const { return toG8 ? 4 : 8; }
    uint64_t RdPtr(const uint8_t* p) const;
    Dst& D() { return dst; }
    const std::vector<uint8_t>& Src() const { return src; }
    mutable std::vector<std::string> warnings; mutable int badPtrs = 0; mutable const char* ctxName = ""; mutable int ctxOff = 0;
    std::map<std::string, std::vector<int>> uncovered;   // def -> source offsets with non-zero bytes without a field

private:
    struct Fix { size_t off; int target; size_t toff = 0; };
    size_t CountOf(const Def& d, int cf, const uint8_t* s) const;
    void Fill(const Def& d, const uint8_t* s, uint8_t* buf, size_t base, std::vector<Fix>& fixes);
    int ScalarArray(const uint8_t* arrSrc, size_t count, size_t alloc, int esz, int ew);
    size_t SrcSpan(const Fld& f) const;
    int StructArray(int def, uint64_t sptr, size_t count);
    int PtrArray(int def, uint64_t sptr, size_t count);   // def=-1: strings
    uint64_t Num(const uint8_t* s, int bytes) const;

    const Registry& reg; bool toG8; const std::vector<uint8_t>& src; Dst& dst;
    std::vector<Hook> hooks;
    std::map<std::pair<int, uint64_t>, int> memo;
    std::map<uint64_t, int> strMemo;
};

} // namespace gtac::gen8::sm
