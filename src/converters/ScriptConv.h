// ScriptConv.h - GTAConverter
// Compiled scripts (ysc / xsc / csc): PC (Gen8, LE, 8-byte pointers) <-> console (Gen7, BE) conversion.
// Format according to GTA-V-Script-Decompiler (ScriptHeaders.cs / ScriptFile.cs / Instruction.cs).
// Natives are translated by NAME (console natives.dat <-> PC x64natives.dat); if any does not exist on the
// other side the conversion is rejected (the script could not run).
#pragma once
#include <string>
#include <vector>
#include <cstdint>
#include "../Rsc7.h"

namespace gtac::gen8 {
bool ConvertScriptGen7ToGen8(const gtac::Rsc7File& f, std::vector<uint8_t>& outFile, std::vector<std::string>& warns, std::string& err);
bool ConvertScriptGen8ToGen7(const gtac::Rsc7File& f, gtac::Rsc7File& out, std::vector<std::string>& warns, std::string& err);
}
