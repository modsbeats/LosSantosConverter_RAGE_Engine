// LzxEncoderBridge.h - GTAConverter
//
// Optional bridge to be able to compress to LZX (required when writing an
// RSC7 for Xenon/Xbox 360) from the main x64 .exe, delegating the
// real work to a 32-bit helper that can load xcompress.dll.
//
// How to enable it:
//   1) Build the "LzxEncoderHelper" project (folder /helper_x86, Win32/x86)
//      -> produces LzxEncoderHelper.exe next to GTAConverter.exe
//   2) Define GTAC_HAVE_LZX_ENCODER_BRIDGE=1 in GTAConverter (x64) and
//      add LzxEncoderBridge.cpp to the project.
//   3) LzxEncode() (Compression.h) will automatically use this bridge.
//
// Simpler alternative: build the whole GTAConverter in the
// "Win32" (x86) configuration -> there xcompress.dll CAN be loaded in the same
// process, and you can use LzxEncoderBridge_XCompressDirect.cpp instead
// (enabled automatically by _WIN32 without _WIN64 in the .vcxproj).
#pragma once
#include <cstdint>
#include <vector>

namespace gtac {

// Invokes LzxEncoderHelper.exe with temporary files:
//   LzxEncoderHelper.exe <in.tmp> <out.tmp>
// and returns the result read from <out.tmp>.
bool LzxEncode_ViaHelperProcess(const uint8_t* src, size_t srcSize, std::vector<uint8_t>& out);

} // namespace gtac
