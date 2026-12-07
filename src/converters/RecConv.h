// RecConv.h - GTAConverter
// Vehicle Record (yvr/xvr/cvr) and Waypoint Record (ywr/xwr/cwr): Gen7 (Xbox 360, BE) <-> Gen8 (PC) conversion.
// Layouts: CodeWalker VehicleRecord.cs / WaypointRecord.cs (Gen8) and the real xvr/xwr files (Gen7).
// Verified: airending101.xvr -> yvr is IDENTICAL to the real PC airending101.yvr (same route).
#pragma once
#include <string>
#include <vector>
#include <cstdint>
#include "../Rsc7.h"

namespace gtac::gen8 {

bool ConvertRecordGen7ToGen8(const gtac::Rsc7File& f, bool vehicle, std::vector<uint8_t>& outFile, std::string& err);
bool ConvertRecordGen8ToGen7(const gtac::Rsc7File& f, bool vehicle, gtac::Rsc7File& out, std::string& err);

} // namespace gtac::gen8
