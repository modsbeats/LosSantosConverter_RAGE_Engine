// MetaConv.h - GTAConverter
// Converter of Meta RSC resources (ymap/ytyp/ymt with structure tables: Xbox 360 xmap/xtyp/xmt and
// PS3 <-> Gen8 PC). It is generic: it reads the structure tables (MetaStructureInfo / EnumInfo / DataBlocks) of the
// source file, computes the target layout and converts each data block element by element.
#pragma once
#include "../Rsc7.h"
#include <string>
#include <vector>

namespace gtac::gen8 {

// true if the system block looks like a Meta RSC (magic 0x50524430 at +0x10).
bool LooksLikeMetaRsc(const std::vector<uint8_t>& sys);

// Xbox 360 / PS3 (Gen7, BE) -> PC (Gen8, LE).
bool ConvertMetaGen7ToGen8(const gtac::Rsc7File& f, std::vector<uint8_t>& outFile,
                           std::vector<std::string>& warnings, std::string& err);
// PC (Gen8) -> Xbox 360 (ps3=false) o PS3 (ps3=true).
bool ConvertMetaGen8ToGen7(const gtac::Rsc7File& f, bool ps3, gtac::Rsc7File& out,
                           std::vector<std::string>& warnings, std::string& err);

// Xbox 360 <-> PS3 (same endianness, different table layouts in some structures).
bool ConvertMetaGen7ToGen7(const gtac::Rsc7File& f, bool ps3, gtac::Rsc7File& out,
                           std::vector<std::string>& warnings, std::string& err);

} // namespace gtac::gen8
