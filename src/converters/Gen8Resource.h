// Gen8Resource.h - GTAConverter
//
// Writer of RSC7 resources for the MODERN format (Gen8: PS4/XboxOne/
// current PC -- the one used by Sollumz/szio via pymateria). Ported from
// `fivefury/resource.py` (a real, open-source Python package,
// tested against genuine files). It is NOT the same format as the
// rest of this project (Bound/Drawable/etc in src/converters/, which is
// the ORIGINAL 2013 format of Xbox 360/PS3/launch PC).
//
// Key container difference confirmed against real source AND against
// a genuine Gen8 file (szio/tests/data/gta5/gen8/test_drawable.ydr):
//   - Page base: 0x200 (512 bytes), NOT 0x2000/4096/5504 like 2013.
//   - It is ADAPTIVE: if the block count does not fit in the available
//     bits, the block size is DOUBLED and it is retried.
//   - The high nibble of the flags (bits 28-31) encodes half of the
//     file's Version -- SAME scheme as 2013.
//   - VALIDATED: for the real Gen8 file (Version=0xa5, physSize=8192),
//     this formula reproduces EXACTLY the real flag of the file
//     (0xa0020000), confirmed byte by byte.
#pragma once
#include <cstdint>
#include <vector>
#include <stdexcept>
#include <cstring>
#include <string>

namespace gtac::gen8 {

constexpr uint32_t RSC7_MAGIC = 0x37435352u;
constexpr uint32_t PG_SYSTEM_BASE_G8   = 0x50000000u; // "system" = physical
constexpr uint32_t PG_GRAPHICS_BASE_G8 = 0x60000000u; // "graphics" = virtual

uint32_t GetResourceSizeFromFlags(uint32_t flags);
uint32_t GetResourceFlagsFromSizeAdaptive(uint32_t size, uint32_t versionNibble);

class Gen8Writer {
public:
    // Pointers are written TAGGED (0x5A5A5A5A<<32 | logical offset for
    // "system", 0x6A6A6A6A<<32 for "graphics"). Finalize() distributes the blocks
    // into RSC7 pages (no structure crosses the page boundary, as in the
    // real files) and converts each tagged pointer into the real pointer.
    static constexpr uint64_t SYS_TAG = 0x5A5A5A5A00000000ull;
    static constexpr uint64_t GFX_TAG = 0x6A6A6A6A00000000ull;

    explicit Gen8Writer(size_t initialSize = 0x80) : data(initialSize, 0) {
        cursor = Align(initialSize, 16);
        if (initialSize) blks.push_back({0, initialSize, 16});
    }

    size_t Alloc(size_t size, size_t alignment = 16) {
        size_t offset = Align(cursor, alignment);
        size_t end = offset + size;
        if (end > data.size()) data.resize(end, 0);
        cursor = end;
        blks.push_back({offset, size, alignment});
        return offset;
    }

    // Block of the "graphics" space (textures). Returns the logical offset.
    size_t AllocGfx(size_t size, size_t alignment = 16) {
        size_t offset = Align(gcursor, alignment);
        size_t end = offset + size;
        if (end > gdata.size()) gdata.resize(end, 0);
        gcursor = end;
        gblks.push_back({offset, size, alignment});
        return offset;
    }
    void WriteGfx(size_t offset, const uint8_t* bytes, size_t len) {
        if (offset + len > gdata.size()) gdata.resize(offset + len, 0);
        memcpy(gdata.data() + offset, bytes, len);
    }

    void PackU32(size_t offset, uint32_t v) { EnsureAndWrite(offset, &v, 4); }
    void PackU64(size_t offset, uint64_t v) { EnsureAndWrite(offset, &v, 8); }
    void PackU16(size_t offset, uint16_t v) { EnsureAndWrite(offset, &v, 2); }
    void PackU8 (size_t offset, uint8_t  v) { EnsureAndWrite(offset, &v, 1); }
    void PackF32(size_t offset, float    v) { EnsureAndWrite(offset, &v, 4); }
    void Write(size_t offset, const uint8_t* bytes, size_t len) { EnsureAndWrite(offset, bytes, len); }

    static uint64_t SystemPtr(size_t offset) {
        if (offset == 0) return 0;
        return SYS_TAG | (uint64_t)offset;
    }
    static uint64_t GraphicsPtr(size_t offset) {
        return GFX_TAG | (uint64_t)offset;   // in graphics offset 0 is valid
    }

    const std::vector<uint8_t>& Data() const { return data; }
    size_t Size() const { return cursor; }

    static size_t Align(size_t v, size_t a) { return (v + a - 1) / a * a; }

    struct Paged {
        std::vector<uint8_t> sys, gfx;
        uint32_t flagsSys = 0, flagsGfx = 0;    // without version nibble
        size_t sysPages = 0, gfxPages = 0;
    };
    // `pagesBlockOff`: logical offset of the pgBase block (0x10 bytes) or (size_t)-1.
    // +8 = physical pages, +9 = virtual pages are written into it (like the real ones).
    bool Finalize(Paged& out, size_t pagesBlockOff, std::string& err) const;

private:
    struct Blk { size_t off, size, align; };

    void EnsureAndWrite(size_t offset, const void* src, size_t len) {
        if (offset + len > data.size()) data.resize(offset + len, 0);
        memcpy(data.data() + offset, src, len);
    }

    std::vector<uint8_t> data, gdata;
    std::vector<Blk> blks, gblks;
    size_t cursor = 0, gcursor = 0;
};

std::vector<uint8_t> BuildRsc7Gen8(const std::vector<uint8_t>& systemData,
    const std::vector<uint8_t>& graphicsData, uint32_t version);

// Variant with already distributed pages (see Gen8Writer::Finalize): the flags
// come computed by the planner and the data already has its exact size.
std::vector<uint8_t> BuildRsc7Gen8Paged(const Gen8Writer::Paged& p, uint32_t version);

} // namespace gtac::gen8
