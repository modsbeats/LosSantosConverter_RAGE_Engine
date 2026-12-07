// Rsc7.cpp - GTAConverter
#include "Rsc7.h"
#include "converters/Gen8Resource.h"
#include "Compression.h"
#include <fstream>
#include <cstring>

namespace gtac {

uint32_t Rsc7Header::PgBuildSizeFlag(uint32_t sizeBytes, uint32_t baseSize) {
    // Rebuilds a RAGE "packed flag" that reproduces EXACTLY
    // sizeBytes when passed through PgGetSize (verified by round-trip below).
    // It is only needed in conversions that change the block size
    // (for example when rebuilding a full format). In a "pure" platform
    // conversion (same content, only endianness swap) it is not
    // necessary to call it: the original flag read from the
    // source file is reused, because the size in bytes does not change.
    if (sizeBytes == 0) return 0;

    for (uint32_t shift = 0; shift < 16; shift++) {
        uint32_t newBase = baseSize << shift;
        if (newBase == 0) break;

        // Try the 16 combinations of "half blocks" (bits 24-27).
        for (uint32_t halfMask = 0; halfMask < 16; halfMask++) {
            uint32_t halfSum = 0;
            for (uint32_t i = 0; i < 4; i++)
                if (halfMask & (1u << i)) halfSum += newBase >> (1 + i);

            if (sizeBytes < halfSum) continue;
            uint32_t rem = sizeBytes - halfSum;
            if (rem % newBase != 0) continue;

            uint32_t blocks = rem / newBase;
            const uint32_t maxBlocks = 0x7F + (0x3Fu << 1) + (0xFu << 2) + (0x3u << 3) + (0x1u << 4);
            if (blocks > maxBlocks) continue;

            // Greedy decomposition from highest weight (16) to lowest (1).
            uint32_t b16 = (blocks >= 16) ? 1u : 0u;              blocks -= b16 * 16;
            uint32_t b8  = blocks / 8; if (b8 > 3) b8 = 3;        blocks -= b8 * 8;
            uint32_t b4  = blocks / 4; if (b4 > 15) b4 = 15;      blocks -= b4 * 4;
            uint32_t b2  = blocks / 2; if (b2 > 63) b2 = 63;      blocks -= b2 * 2;
            uint32_t b1  = blocks;      if (b1 > 127) continue;

            uint32_t testFlag = shift
                | (b1 << 17)
                | (b2 << 11)
                | (b4 << 7)
                | (b8 << 5)
                | (b16 << 4)
                | (halfMask << 24);

            if (Rsc7Header::PgGetSize(testFlag, baseSize) == sizeBytes)
                return testFlag;
        }
    }

    // It should not get here for reasonable sizes; conservative fallback
    // (approximates with shift 0, no half blocks). The REAL stored size
    // is still Physical.size()/Virtual.size(); this only affects the
    // "declared" value in the header, which some third-party loaders
    // use as a memory reservation hint.
    uint32_t blocks = (sizeBytes + baseSize - 1) / baseSize;
    if (blocks > 0x7F) blocks = 0x7F;
    return (blocks << 17);
}

bool VerifyRsc7Magic(const uint8_t* data, size_t size, Platform expectedPlatform) {
    if (size < 16) return false;
    uint32_t raw;
    memcpy(&raw, data, 4);
    uint32_t asNative = IsBigEndian(expectedPlatform) ? Swap32(raw) : raw;
    return asNative == RSC7_MAGIC;
}

// Identifies, for the error message, whether a file that is NOT RSC7 is
// instead a PSO ("Portable Structured Object") container -- the
// format RAGE uses for METADATA (ymt/ytyp/ymap/ymf and equivalents
// on console), completely different from RSC7: no compression, no
// pgPtr addressing, with its own "PSIN" magic (0x5053494e) at the
// start. Confirmed against real files (_manifest.xmf, zonebind.xmt,
// im_facewrinkles.cmt, all with these exact 4 bytes).
bool LooksLikePso(const uint8_t* data, size_t size) {
    if (size < 4) return false;
    return data[0] == 'P' && data[1] == 'S' && data[2] == 'I' && data[3] == 'N';
}

bool LoadRsc7(const std::string& path, Platform sourcePlatform, Rsc7File& out, std::string& err) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) { err = "Could not open " + path; return false; }
    size_t size = (size_t)f.tellg();
    f.seekg(0);
    std::vector<uint8_t> raw(size);
    f.read((char*)raw.data(), size);
    if (size < 16) { err = "File too small to be RSC7"; return false; }

    if (!VerifyRsc7Magic(raw.data(), raw.size(), sourcePlatform)) {
        if (LooksLikePso(raw.data(), raw.size())) {
            err = "This file is NOT an RSC7 container -- it is a PSO container "
                  "(magic \"PSIN\"), the format RAGE uses for METADATA "
                  "(ymt/ytyp/ymap/ymf and equivalents). PSO uses neither compression nor "
                  "the pgPtr addressing of RSC7 -- it is a completely "
                  "different structure and this tool does not support it yet (see README, "
                  "PSO metadata section).";
        } else {
            err = "RSC7 magic not found. This file does not seem to be a valid "
                  "RSC7 resource for the expected platform (check that the extension "
                  "is the correct one, or it may be another type of container not "
                  "supported by this tool).";
        }
        return false;
    }
    Platform plat = sourcePlatform;
    out.SourcePlatform = plat;
    bool bigEndian = IsBigEndian(plat);

    // Version/FlagsPhys/FlagsVirt: they go in the platform's NATIVE ENDIANNESS
    // (just like the magic) -- NOT in fixed Big Endian. Verified empirically:
    // comparing a real .ydr (PC) against a real .xdr (Xenon) of the SAME
    // resource type, the Version field gives 165 (PC) and 164 (Xenon) only if
    // each one is interpreted in the native endianness of ITS own platform;
    // forcing an unconditional swap on PC turns it into 0xa5000000, an
    // absurd value. (A previous version of this file incorrectly assumed
    // that these 3 fields were always in Big Endian because of how cdr2ydr uses
    // its Endian<T> template -- but cdr2ydr only processes .cdr files
    // (Cell/PS3, which are already Big Endian), so that usage was not a special
    // rule of the fields, but simply "the whole file is BE".)
    uint32_t rawVersion, rawFlagsPhys, rawFlagsVirt;
    memcpy(&rawVersion, raw.data() + 4, 4);
    memcpy(&rawFlagsPhys, raw.data() + 8, 4);
    memcpy(&rawFlagsVirt, raw.data() + 12, 4);

    out.Header.Version   = bigEndian ? Swap32(rawVersion)   : rawVersion;
    out.Header.FlagsPhys = bigEndian ? Swap32(rawFlagsPhys) : rawFlagsPhys;
    out.Header.FlagsVirt = bigEndian ? Swap32(rawFlagsVirt) : rawFlagsVirt;

    uint32_t physSize = out.Header.PhysicalSize(plat);
    uint32_t virtSize = out.Header.VirtualSize(plat);

    const uint8_t* payload = raw.data() + 16;
    size_t payloadSize = raw.size() - 16;

    std::vector<uint8_t> decompressed;
    decompressed.resize((size_t)physSize + virtSize);

    if (plat == Platform::PC || plat == Platform::Cell) {
        if (!decompressed.empty()) {
            if (!ZlibDecompress(payload, payloadSize, decompressed.data(), decompressed.size())) {
                // Retry as a Gen8 container (base pages 0x200).
                uint32_t gp = gtac::gen8::GetResourceSizeFromFlags(out.Header.FlagsPhys);
                uint32_t gv = gtac::gen8::GetResourceSizeFromFlags(out.Header.FlagsVirt);
                std::vector<uint8_t> d2((size_t)gp + gv);
                if (plat == Platform::PC && !d2.empty() &&
                    ZlibDecompress(payload, payloadSize, d2.data(), d2.size())) {
                    out.Physical.assign(d2.begin(), d2.begin() + gp);
                    out.Virtual.assign(d2.begin() + gp, d2.end());
                    return true;
                }
                err = "zlib decompression of the payload failed";
                return false;
            }
        }
    } else { // Xenon
        if (!decompressed.empty()) {
            if (!LzxDecode(payload, payloadSize, decompressed.data(), decompressed.size())) {
                err = "LZX decompression of the payload failed (Xenon)";
                return false;
            }
        }
    }

    out.Physical.assign(decompressed.begin(), decompressed.begin() + physSize);
    out.Virtual.assign(decompressed.begin() + physSize, decompressed.end());
    return true;
}

bool SaveRsc7(const std::string& path, const Rsc7File& file, Platform targetPlatform,
    std::string& err) {

    std::vector<uint8_t> merged;
    merged.reserve(file.Physical.size() + file.Virtual.size());
    merged.insert(merged.end(), file.Physical.begin(), file.Physical.end());
    merged.insert(merged.end(), file.Virtual.begin(), file.Virtual.end());

    std::vector<uint8_t> compressed;
    if (targetPlatform == Platform::PC || targetPlatform == Platform::Cell) {
        if (!merged.empty() && !ZlibCompress(merged.data(), merged.size(), compressed)) {
            err = "zlib compression failed";
            return false;
        }
    } else { // Xenon
        if (!merged.empty() && !LzxEncode(merged.data(), merged.size(), compressed)) {
            err = "Could not generate LZX in-process (x64 build). "
                  "Build and use LzxEncoderHelper.exe (x86) via LzxEncoderBridge, "
                  "or build GTAConverter in the Win32 (x86) configuration. "
                  "See comments in Compression.h.";
            return false;
        }
    }

    // The packed flags encode the size using the PAGE base
    // of the SOURCE platform (see Rsc7Header::PhysicalSize/VirtualSize).
    // If source and target use the SAME base (PC<->Xenon: both 8192/8192)
    // and the size did not change, we can reuse the numeric flag as-is.
    // If the target is Cell (different bases: 4096 physical / 5504 virtual,
    // not a power of 2) or if the size changed, the flag MUST be rebuilt
    // with PgBuildSizeFlag using the TARGET base -- reusing the source
    // flag as-is would be numerically the same value but would
    // decode to a DIFFERENT size under Cell's bases.
    bool sameBaseScheme = (file.SourcePlatform == Platform::Cell) == (targetPlatform == Platform::Cell);
    uint32_t physBase = (targetPlatform == Platform::Cell) ? 4096u : 8192u;
    uint32_t virtBase = (targetPlatform == Platform::Cell) ? 5504u : 8192u;

    uint32_t flagsPhys, flagsVirt;
    if (sameBaseScheme && file.Header.PhysicalSize(file.SourcePlatform) == file.Physical.size())
        flagsPhys = file.Header.FlagsPhys;
    else
        flagsPhys = (Rsc7Header::PgBuildSizeFlag((uint32_t)file.Physical.size(), physBase) & 0x0FFFFFFFu) | (((file.Header.Version >> 4) & 0xFu) << 28);

    if (sameBaseScheme && file.Header.VirtualSize(file.SourcePlatform) == file.Virtual.size())
        flagsVirt = file.Header.FlagsVirt;
    else
        flagsVirt = (Rsc7Header::PgBuildSizeFlag((uint32_t)file.Virtual.size(), virtBase) & 0x0FFFFFFFu) | ((file.Header.Version & 0xFu) << 28);

    Rsc7HeaderOnDisk hdr;
    bool bigEndian = IsBigEndian(targetPlatform);
    // Symmetric with reading: version/flags go in the NATIVE endianness of the
    // target platform, just like the magic (see extensive note in LoadRsc7).
    hdr.Magic     = bigEndian ? Swap32(RSC7_MAGIC)        : RSC7_MAGIC;
    hdr.Version   = bigEndian ? Swap32(file.Header.Version) : file.Header.Version;
    hdr.FlagsPhys = bigEndian ? Swap32(flagsPhys)         : flagsPhys;
    hdr.FlagsVirt = bigEndian ? Swap32(flagsVirt)         : flagsVirt;

    std::ofstream f(path, std::ios::binary);
    if (!f) { err = "Could not create " + path; return false; }
    f.write((char*)&hdr, sizeof(hdr));
    f.write((char*)compressed.data(), compressed.size());
    return true;
}

} // namespace gtac
