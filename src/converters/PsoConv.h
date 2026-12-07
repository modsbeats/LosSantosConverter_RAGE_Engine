// PsoConv.h - GTAConverter. PSO metadata ("PSIN"): ymt/ymf (PC) <-> xmt/xmf (Xbox 360) / cmt/cmf (PS3).
// PSO is ALWAYS big endian (also on PC); the only thing that changes between platforms is the in-memory layout:
// 4- vs 8-byte pointers (arrays 8 vs 16 bytes, first field after the vft). It is re-laid out guided by the schema (PSCH).
#pragma once
#include <cstdint>
#include <string>
#include <vector>
namespace gtac::gen8 {
bool LooksLikePsoBytes(const std::vector<uint8_t>& b);
// srcG8 / dstG8: the source/target layout is Gen8 (PC) or Gen7 (consoles).
bool ConvertPso(const std::vector<uint8_t>& in, bool srcG8, bool dstG8, std::vector<uint8_t>& out,
                std::vector<std::string>& warnings, std::string& err);
}
