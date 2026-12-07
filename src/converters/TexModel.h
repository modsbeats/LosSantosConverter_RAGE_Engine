// TexModel.h - GTAConverter: neutral texture model (shared by drawables, fragments,
// particles and texture dictionaries).
#pragma once
#include <string>
#include <vector>
#include <cstdint>

namespace gtac::gen8 {

enum class TexFmt { Unknown, DXT1, DXT3, DXT5, ATI1, ATI2, A8R8G8B8, L8 };

struct Gen8Texture {
    std::string name;
    uint32_t hash = 0;
    uint16_t width = 0, height = 0;
    uint8_t levels = 1;
    TexFmt fmt = TexFmt::DXT1;
    uint32_t usage = 0;              // TextureUsage (low 5 bits)
    std::vector<uint8_t> data;       // flat mip chain, DDS order
};

} // namespace gtac::gen8
