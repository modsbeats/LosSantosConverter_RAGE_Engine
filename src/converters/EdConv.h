// EdConv.h - GTAConverter. Expression Dictionary (yed <-> xed/ced).
#pragma once
#include "../Rsc7.h"
#include <string>
#include <vector>
namespace gtac::gen8 {
bool ConvertExprGen7ToGen8(const gtac::Rsc7File& f, std::vector<uint8_t>& outFile, std::string& err);
bool ConvertExprGen8ToGen7(const gtac::Rsc7File& f, bool ps3, gtac::Rsc7File& out, std::string& err);
}
