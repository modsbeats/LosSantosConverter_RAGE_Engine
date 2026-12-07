// NavConv.h - GTAConverter. Nav Mesh (ynv <-> xnv/cnv).
#pragma once
#include "../Rsc7.h"
#include <string>
#include <vector>
namespace gtac::gen8 {
bool ConvertNavGen7ToGen8(const gtac::Rsc7File& f, std::vector<uint8_t>& outFile, std::vector<std::string>& warnings, std::string& err);
bool ConvertNavGen8ToGen7(const gtac::Rsc7File& f, bool ps3, gtac::Rsc7File& out, std::vector<std::string>& warnings, std::string& err);
}
