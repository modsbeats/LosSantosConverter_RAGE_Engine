// Dictionary.cpp - GTAConverter
#include "Dictionary.h"
#include "../PgBase.h"
#include <algorithm>

namespace gtac {

static uint32_t R32(const uint8_t* p, bool be) {
    return be ? ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3]
              : ((uint32_t)p[3]<<24)|((uint32_t)p[2]<<16)|((uint32_t)p[1]<<8)|p[0];
}
static uint16_t R16(const uint8_t* p, bool be) {
    return be ? (uint16_t)((p[0]<<8)|p[1]) : (uint16_t)((p[1]<<8)|p[0]);
}
static void Sw32(uint8_t* p) { std::swap(p[0], p[3]); std::swap(p[1], p[2]); }
static void Sw16(uint8_t* p) { std::swap(p[0], p[1]); }

static uint8_t* SysPtr(std::vector<uint8_t>& phys, uint32_t ptr, size_t len) {
    if ((ptr & 0xF0000000u) != PG_SYSTEM_BASE) return nullptr;
    uint64_t off = ptr & 0x0FFFFFFFu;
    if (off + len > phys.size()) return nullptr;
    return phys.data() + off;
}

DictionaryInfo ConvertDictionaryHeaderInPlace(std::vector<uint8_t>& physical,
    bool sourceBE, bool targetBE) {
    DictionaryInfo d;
    if (physical.size() < 0x20) return d;
    uint8_t* h = physical.data();

    d.hashesPtr     = R32(h + 0x10, sourceBE);
    d.hashCount     = R16(h + 0x14, sourceBE);
    d.drawablesPtr  = R32(h + 0x18, sourceBE);
    d.drawableCount = R16(h + 0x1C, sourceBE);

    uint8_t* hashes = d.hashCount ? SysPtr(physical, d.hashesPtr, (size_t)d.hashCount * 4) : nullptr;
    uint8_t* draws  = d.drawableCount ? SysPtr(physical, d.drawablesPtr, (size_t)d.drawableCount * 4) : nullptr;
    if (d.hashCount > 4096 || d.drawableCount > 4096) return d;
    if (d.drawableCount && !draws) return d;

    for (uint16_t i = 0; i < d.drawableCount; i++)
        d.drawablePtrs.push_back(R32(draws + i * 4, sourceBE));

    if (sourceBE == targetBE) { d.ok = true; return d; }

    // Header: VT (+0) raw; +4 PagesInfoPtr; +8, +0xC u32; +0x10 ptr;
    // +0x14 2xu16; +0x18 ptr; +0x1C 2xu16.
    for (int o : {0x04, 0x08, 0x0C, 0x10, 0x18}) Sw32(h + o);
    for (int o : {0x14, 0x16, 0x1C, 0x1E}) Sw16(h + o);
    for (uint16_t i = 0; hashes && i < d.hashCount; i++) Sw32(hashes + i * 4);
    for (uint16_t i = 0; draws && i < d.drawableCount; i++) Sw32(draws + i * 4);
    d.ok = true;
    return d;
}

} // namespace gtac
