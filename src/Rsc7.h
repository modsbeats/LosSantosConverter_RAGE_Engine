// Rsc7.h - GTAConverter
//
// Reading/writing of the RAGE "RSC7" container used by GTA V on the 3
// platforms (PC / Xenon (Xbox 360) / Cell (PS3)).
//
// On-disk format (16-byte header + compressed payload):
//   uint32 Magic     ("RSC7" = 0x37435352, see endianness note below)
//   uint32 Version   (identifies the resource type: ydr, ytd, ybn, etc.)
//   uint32 FlagsPhys (size of the "physical"/system block, packed)
//   uint32 FlagsVirt (size of the "virtual"/graphics block, packed)
//   ... compressed payload ...
//
// IMPORTANT ENDIANNESS NOTE (verified empirically by comparing a
// real .ydr (PC) against a real .xdr (Xenon) of the SAME resource, byte by
// byte, with validated round-trip):
//   - The ENTIRE header (Magic, Version, FlagsPhys, FlagsVirt) is written
//     in the NATIVE ENDIANNESS of each platform. There is no field that is
//     "always Big Endian" in a special way:
//       PC   (LE): bytes in native little endian.
//       Xenon/Cell (BE): bytes in native big endian.
//     Proof: the Version field gives 165 in the .ydr (PC) and 164 in the .xdr
//     (Xenon) of the same resource -- only when each one is read in ITS
//     OWN native endianness. Forcing an unconditional swap on PC breaks it
//     (it gives 0xa5000000, a meaningless value).
//   - The payload (once decompressed) is also in the native endianness
//     of the platform: PC floats/ints in LE, Xenon/Cell in BE.
//
// Compression:
//   - PC   : zlib/raw deflate (see Compression.h, miniz backend)
//   - Cell : also raw zlib/deflate (PS3 uses the same zlib as PC)
//   - Xenon: LZX (Microsoft XMemCompress block format). It can only be
//            DECOMPRESSED portably in an x64 process
//            (see Compression.h, mspack/xmem_lzx backend). To COMPRESS
//            to LZX, xcompress.dll is needed (32-bit x86, not loadable
//            from an x64 .exe) -> see LzxEncoderBridge.h.

#pragma once
#include <cstdint>
#include <vector>
#include <string>
#include "Endian.h"

namespace gtac {

#pragma pack(push, 1)
struct Rsc7HeaderOnDisk {
    uint32_t Magic;
    uint32_t Version;
    uint32_t FlagsPhys;
    uint32_t FlagsVirt;
};
#pragma pack(pop)
static_assert(sizeof(Rsc7HeaderOnDisk) == 16, "Rsc7HeaderOnDisk must be 16 bytes");

constexpr uint32_t RSC7_MAGIC = 0x37435352u; // "RSC7" as a logical value (see note above)

// Header already normalized to host (values in native x64 little endian,
// regardless of the file's source platform).
struct Rsc7Header {
    uint32_t Version = 0;
    uint32_t FlagsPhys = 0;
    uint32_t FlagsVirt = 0;

    // IMPORTANT: the page bases are NOT the same on the 3
    // platforms. Verified empirically (and confirmed against
    // cdr2ydr-master/main.cpp, which uses exactly these values for
    // PS3: `PgGetSize(physFlag, 4096)` / `PgGetSize(virtFlag, 5504)`):
    //   PC / Xenon : physical base = 8192 (0x2000), virtual base = 8192
    //                (0x2000) -- validated byte by byte against real
    //                files (w_ar_carbinerifle.xdr, des_vaultdoor...ydr).
    //   Cell (PS3) : physical base = 4096 (0x1000), virtual base = 5504
    //                (a value that is NOT a power of 2) -- validated against
    //                prop_test_bed.cdr: it reproduces EXACTLY the real
    //                decompressed size (31616 bytes), confirmed with
    //                stream.avail_out==0 in miniz (see Compression.cpp).
    //   Using 0x2000/0x2000 for PS3 (as was done before this fix)
    //   overestimates the size and produces a buffer with garbage at the end
    //   without zlib reporting an error -- that is why the strict check of
    //   avail_out==0 in ZlibDecompress is essential.
    uint32_t PhysicalSize(Platform plat) const {
        return PgGetSize(FlagsPhys, plat == Platform::Cell ? 4096u : 8192u);
    }
    uint32_t VirtualSize(Platform plat) const {
        return PgGetSize(FlagsVirt, plat == Platform::Cell ? 5504u : 8192u);
    }

    // RAGE "size packing" formula (identical in cdr2ydr
    // (PgGetSize) and in the Pascal code of GTA-V-Console-Texture-Editor
    // (GetValueRSC7)). base=0x2000 (8192) for GTA V.
    static uint32_t PgGetSize(uint32_t flag, uint32_t baseSize) {
        uint32_t newBase = baseSize << (flag & 0xF);
        uint32_t size = 0;
        size += (flag >> 17) & 0x7F;
        size += ((flag >> 11) & 0x3F) << 1;
        size += ((flag >> 7) & 0xF) << 2;
        size += ((flag >> 5) & 0x3) << 3;
        size += ((flag >> 4) & 0x1) << 4;
        size *= newBase;
        for (uint32_t i = 0; i < 4; i++) {
            if (((flag >> (24 + i)) & 1) == 1)
                size += newBase >> (1 + i);
        }
        return size;
    }

    // Builds the packed flag from a size in bytes.
    // (greedy approximation: same "powers" scheme that RAGE uses;
    // enough to repack the same content as-is, since in
    // a platform conversion the physical/virtual size normally
    // does not change, only the endianness of the payload).
    static uint32_t PgBuildSizeFlag(uint32_t sizeBytes, uint32_t baseSize = 0x2000);
};

// Result of "opening" an RSC7 from any platform: normalized header
// + the two decompressed memory blocks (physical/system and
// virtual/graphics), in the NATIVE endianness of the source platform
// (that is, not converted yet).
struct Rsc7File {
    Platform SourcePlatform = Platform::PC;
    Rsc7Header Header;
    std::vector<uint8_t> Physical; // "system" memory block
    std::vector<uint8_t> Virtual;  // "graphics" memory block
};

// Verifies that the RSC7 magic matches the expected endianness of
// "expectedPlatform" (PC=LE, Xenon/Cell=BE). Returns false if the file
// does not have a recognizable RSC7 header or it does not match.
//
// NOTE: the magic alone does NOT allow telling Xenon from Cell (both
// are Big Endian, the same byte pattern on disk). That is why the source
// platform is decided by the file EXTENSION (see FormatTable.h,
// columns x.../c...), not just by the content — just like
// cdr2ydr and GTA-V-Console-Texture-Editor do (they open the .cdr/.xdr already
// knowing, from the name, which tool/compression algorithm to use).
bool VerifyRsc7Magic(const uint8_t* data, size_t size, Platform expectedPlatform);

// Detects whether a file that is not RSC7 is instead a PSO container
// (metadata: ymt/ytyp/ymap/ymf) -- see the implementation for details.
bool LooksLikePso(const uint8_t* data, size_t size);

// Full load: uses "sourcePlatform" (obtained from the file
// extension, see FormatTable::PlatformFromExtension) to know whether it must
// decompress with zlib (PC/Cell) or LZX (Xenon), splits the header and
// decompresses physical+virtual into contiguous buffers (just like
// cdr2ydr does: gPhysicalPtr / gVirtualPtr = gPhysicalPtr + physSize).
// The content is normalized at the CONTAINER level, WITHOUT touching the
// endianness of the internal fields (that is done by each specific
// format converter, because it requires knowing the structs).
bool LoadRsc7(const std::string& path, Platform sourcePlatform, Rsc7File& out, std::string& err);

// Saves a compressed Rsc7File for the indicated platform.
//   - PC / Cell -> zlib
//   - Xenon     -> LZX (requires LzxEncoderBridge, see that header)
bool SaveRsc7(const std::string& path, const Rsc7File& file, Platform targetPlatform,
    std::string& err);

} // namespace gtac
