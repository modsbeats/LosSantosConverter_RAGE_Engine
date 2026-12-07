// SMapDst7.h - Gen7 target (Builder, Xbox 360 big endian) for the SMap engine.
#pragma once
#include "SMap.h"
#include "Gen7Builder.h"

namespace gtac::gen8 {

class Dst7 : public sm::Dst {
public:
    explicit Dst7(Builder& b) : B(b) {}
    int Alloc(size_t size, size_t align) override { return B.New(false, size ? size : 1, align); }
    void Write(int h, size_t off, const void* p, size_t n) override { if (n) B.Raw(h, off, (const uint8_t*)p, n); }
    void Ptr(int h, size_t off, int target, size_t toff) override { B.P(h, off, target, toff); }
    Builder& B;
};

} // namespace gtac::gen8
