// FragConv.h - GTAConverter
// Fragment Type (yft/xft/cft): Gen7 (2013, Xbox 360, BE, 32-bit pointers) -> Gen8 (PC).
// Flat structures: SMap table engine (Gen7 offsets deduced from real xft files: a_c_coyote, carbonizzare;
// Gen8 offsets from fivefury/CodeWalker). Drawables, bounds and textures reuse their converters.
#pragma once
#include <string>
#include <vector>
#include <cstdint>
#include "../Rsc7.h"

namespace gtac::gen8 {

bool ConvertFragGen7ToGen8(const gtac::Rsc7File& f, std::vector<uint8_t>& outFile, std::vector<std::string>& warnings, std::string& err);

// Fragment Type Gen8 (yft PC) -> Gen7 (xft Xbox 360). `out` is left ready for SaveRsc7 (target Xenon).
bool ConvertFragGen8ToGen7(const gtac::Rsc7File& f, gtac::Rsc7File& out, std::vector<std::string>& warnings, std::string& err, gtac::Platform target = gtac::Platform::Xenon);

} // namespace gtac::gen8
