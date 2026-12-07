// ClothConv.h - GTAConverter
// Cloth Dictionary (yld/xld/cld): Gen7 (Xbox 360, 2013) <-> Gen8 (PC). The Gen7 controller also stores a bone matrix (48 bytes)
// per bone, which Gen8 does not have: on the way back the identity is written.
#pragma once
#include <string>
#include <vector>
#include "../Rsc7.h"
#include "Gen8Resource.h"
#include "Gen8Reader.h"
#include "Gen7Writer.h"

namespace gtac::gen8 {

// Converts an xld (already read) to the bytes of a Gen8 yld (complete RSC7). Returns false and fills err on failure.
bool ConvertClothGen7ToGen8(const gtac::Rsc7File& f, std::vector<uint8_t>& outFile, std::vector<std::string>& warnings, std::string& err);

// Gen8 (PC yld) -> Gen7 (Xbox 360 xld). The Gen7 bone matrices (one 3x4 per bone) are written as identity (in real xld files they are).
bool ConvertClothGen8ToGen7(const gtac::Rsc7File& f, gtac::Rsc7File& out, std::vector<std::string>& warnings, std::string& err);

} // namespace gtac::gen8
