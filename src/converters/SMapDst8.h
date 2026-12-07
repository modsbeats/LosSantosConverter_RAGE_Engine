// SMapDst8.h - Gen8 target (Gen8Writer) for the SMap engine.
#pragma once
#include "SMap.h"
#include "Gen8Resource.h"

namespace gtac::gen8 {
using sm::Dst;

class Dst8 : public Dst {
public:
    explicit Dst8(Gen8Writer& w) : w(w) {}
    int Add(size_t off) { offs.push_back(off); return (int)offs.size() - 1; }
    int Alloc(size_t size, size_t align) override { return Add(w.Alloc(size, align)); }
    void Write(int h, size_t off, const void* p, size_t n) override { if (n) w.Write(offs[(size_t)h] + off, (const uint8_t*)p, n); }
    void Ptr(int h, size_t off, int target, size_t toff) override { w.PackU64(offs[(size_t)h] + off, Gen8Writer::SYS_TAG | (uint64_t)(offs[(size_t)target] + toff)); }
    Gen8Writer& w; std::vector<size_t> offs;
};

} // namespace gtac::gen8
