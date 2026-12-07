// Compression.h - GTAConverter
//
// Compression backends:
//  - Zlib()      : usa miniz (vendor/miniz) -> PC y PS3 (Cell)
//  - LzxDecode()  : usa mspack/xmem_lzx (vendor/mspack) -> decompression
//                   Xbox 360 (Xenon), portable and works on x64.
//  - LzxEncode()  : NOT implemented in native x64 (see comment below).
#pragma once
#include <cstdint>
#include <vector>
#include <string>

namespace gtac {

// ---- zlib / deflate (miniz) ------------------------------------------
// Used by PC and by PS3 (Cell). miniz wrapper over an in-memory buffer.
bool ZlibCompress(const uint8_t* src, size_t srcSize, std::vector<uint8_t>& out,
    int level = 8);
bool ZlibDecompress(const uint8_t* src, size_t srcSize, uint8_t* dst, size_t dstSize);

// ---- LZX (Xbox 360 / Xenon) --------------------------------------------
// Decompression: portable implementation (Gildor/mspack, adapted for the
// XMemCompress block format used by the Xbox 360). Works without
// problems in a native x64 process: it does not depend on xcompress.dll.
bool LzxDecode(const uint8_t* src, size_t srcSize, uint8_t* dst, size_t dstSize);

// LZX compression:
//
// Microsoft never published the LZX *encoding* algorithm independently
// of XCompress: the only "official" implementation that
// produces bitstreams 100% compatible with what the Xbox 360 expects is
// XMemCompress, inside xcompress.dll — and that DLL (the one you uploaded,
// xcompress.dll / xcompress_cpp.dll / xcompress_open.dll) is a 32-bit
// PE binary (x86). A Win32 x64 process can NOT LoadLibrary() an
// x86 DLL: it is a hard Windows limitation, not a code one.
//
// Real options to be able to compress to Xenon from this x64 tool:
//   (A) Build a separate "LzxEncoderHelper.exe" in Win32 (x86), which
//       loads xcompress.dll and exposes through the command line:
//         LzxEncoderHelper.exe in.bin out.lzx
//       and have GTAConverter.exe (x64) invoke it with CreateProcess() +
//       temporary files. The project for that helper is already included
//       (see /helper_x86) along with the LzxEncoderBridge.h/.cpp bridge that calls it.
//   (B) Run the whole GTAConverter.exe as x86 (pure Win32) instead of
//       x64 when you need to produce Xenon outputs. The .sln also includes
//       the "Win32" (x86) configuration in case you prefer this route:
//       on x86 you CAN load xcompress.dll directly (see
//       LzxEncoderBridge_XCompressDirect.cpp, enabled only on Win32).
//
// That is why LzxEncode() is declared here but the real implementation
// lives in LzxEncoderBridge.* and depends on the build architecture.
bool LzxEncode(const uint8_t* src, size_t srcSize, std::vector<uint8_t>& out);

} // namespace gtac
