// Endian.h - GTAConverter
// Byte-swap utilities. The PC (Windows x64) is Little Endian.
// The Xbox 360 (Xenon, PowerPC) and the PS3 (Cell PPU, PowerPC) are Big Endian.
#pragma once
#include <cstdint>
#include <cstring>

namespace gtac {

inline uint16_t Swap16(uint16_t v) {
    return (uint16_t)((v >> 8) | (v << 8));
}

inline uint32_t Swap32(uint32_t v) {
    return  ((v & 0x000000FFu) << 24) |
            ((v & 0x0000FF00u) << 8)  |
            ((v & 0x00FF0000u) >> 8)  |
            ((v & 0xFF000000u) >> 24);
}

inline uint64_t Swap64(uint64_t v) {
    return  ((v & 0x00000000000000FFull) << 56) |
            ((v & 0x000000000000FF00ull) << 40) |
            ((v & 0x0000000000FF0000ull) << 24) |
            ((v & 0x00000000FF000000ull) << 8)  |
            ((v & 0x000000FF00000000ull) >> 8)  |
            ((v & 0x0000FF0000000000ull) >> 24) |
            ((v & 0x00FF000000000000ull) >> 40) |
            ((v & 0xFF00000000000000ull) >> 56);
}

inline float SwapFloat(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    u = Swap32(u);
    memcpy(&f, &u, 4);
    return f;
}

// Supported platforms
enum class Platform {
    PC,     // Windows x64 - Little Endian
    Xenon,  // Xbox 360 - Big Endian (LZX)
    Cell    // PS3 - Big Endian (zlib)
};

inline bool IsBigEndian(Platform p) {
    return p == Platform::Xenon || p == Platform::Cell;
}

// "Endian<T>" in the style of cdr2ydr/CodeWalker: represents a value that is ALWAYS
// stored in memory as Big Endian, and Get()/Set() convert it
// automatically when reading/writing from a Little Endian host (PC).
// This is what is used inside the console RSC7 payloads (Xenon/Cell).
template<typename T>
struct EndianBE {
    T raw;

    T Get() const {
        T out = raw;
        uint8_t* p = (uint8_t*)&out;
        for (size_t i = 0; i < sizeof(T) / 2; i++)
            std::swap(p[i], p[sizeof(T) - 1 - i]);
        return out;
    }
    void Set(T v) {
        uint8_t* p = (uint8_t*)&v;
        for (size_t i = 0; i < sizeof(T) / 2; i++)
            std::swap(p[i], p[sizeof(T) - 1 - i]);
        raw = v;
    }
    operator T() const { return Get(); }
    EndianBE& operator=(T v) { Set(v); return *this; }
};

} // namespace gtac
