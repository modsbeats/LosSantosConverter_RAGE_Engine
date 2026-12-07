// Compression.cpp - GTAConverter
#include "Compression.h"

#define MINIZ_NO_ARCHIVE_APIS
#include "../vendor/miniz/miniz.h"

#ifdef GTAC_HAVE_LZX_ENCODER_BRIDGE
#include "LzxEncoderBridge.h"
#endif

// mspack/xmem_lzx.h needs <windows.h>, "byte" and the
// mspack headers (mspack/mspack.h, mspack/lzx.h -> resolved via the include path
// "vendor/mspack" added by the .vcxproj). We isolate it here so as not to
// pollute the rest of the project.
#include <windows.h>
typedef unsigned char byte;
#include "../vendor/mspack/xmem_lzx.h"

namespace gtac {

// ---------------------------------------------------------------------
// zlib / RAW deflate (no zlib header, negative windowBits), which is
// the exact format RAGE uses inside the RSC7 container (confirmed
// in cdr2ydr::InflateBuffer -> inflateInit2(&stream, -15)).
// ---------------------------------------------------------------------

bool ZlibDecompress(const uint8_t* src, size_t srcSize, uint8_t* dst, size_t dstSize) {
    mz_stream stream = {};
    stream.next_in = (const unsigned char*)src;
    stream.avail_in = (unsigned int)srcSize;
    stream.next_out = (unsigned char*)dst;
    stream.avail_out = (unsigned int)dstSize;

    if (mz_inflateInit2(&stream, -15) != MZ_OK)
        return false;

    int err = mz_inflate(&stream, MZ_FINISH);
    mz_inflateEnd(&stream);

    // We require TWO things, not just one:
    //   1) MZ_STREAM_END -- the deflate stream ended validly.
    //   2) stream.avail_out == 0 -- the buffer was filled COMPLETELY.
    // The combination of only (1) is INSUFFICIENT and produces false
    // positives: if the given buffer is larger than necessary,
    // mz_inflate still returns MZ_STREAM_END as soon as the stream ends
    // "naturally", leaving the rest of the buffer with garbage/uninitialized
    // data -- without (2) this goes unnoticed. Confirmed in
    // practice: for a real PS3 file (prop_test_bed.cdr), a buffer
    // of 49152 bytes (size that PgGetSize gave with an incorrect base)
    // returned MZ_STREAM_END with avail_out=17536 UNCONSUMED -- that is,
    // the real content was only 31616 bytes, and without this second check
    // the "success" was false.
    return err == MZ_STREAM_END && stream.avail_out == 0;
}

bool ZlibCompress(const uint8_t* src, size_t srcSize, std::vector<uint8_t>& out, int level) {
    mz_stream stream = {};
    stream.next_in = (const unsigned char*)src;
    stream.avail_in = (unsigned int)srcSize;

    if (mz_deflateInit2(&stream, level, MZ_DEFLATED, -15, 9, MZ_DEFAULT_STRATEGY) != MZ_OK)
        return false;

    out.resize(mz_deflateBound(&stream, (mz_ulong)srcSize));
    stream.next_out = out.data();
    stream.avail_out = (unsigned int)out.size();

    int err = mz_deflate(&stream, MZ_FINISH);
    size_t written = out.size() - stream.avail_out;
    mz_deflateEnd(&stream);

    if (err != MZ_STREAM_END)
        return false;

    out.resize(written);
    return true;
}

// ---------------------------------------------------------------------
// LZX decode (Xbox 360). Direct wrapper over appDecompressLZX from
// xmem_lzx.h, which already implements the XMemCompress block format
// (0xFF headers + compressed/uncompressed size, or short
// 2-byte header) exactly like the ReadBlockSize() function of the Pascal
// code of GTA-V-Console-Texture-Editor, but in C++ portable to x64.
// ---------------------------------------------------------------------

bool LzxDecode(const uint8_t* src, size_t srcSize, uint8_t* dst, size_t dstSize) {
    // NOTE: xmem_lzx.h (as it came in zilb_and_lzx.zip) calls
    // lzxd_init with window_bits=17. Verified and CORRECTED by direct
    // testing: the GTA V Xbox 360 RSC7s use an LZX window of
    // 2^16 = 64 KB (window_bits=16), not 17. Confirmed byte by byte against
    // the reference .full dumps you uploaded
    // (w_ar_carbinerifle.xdr.full and v_apart_midspaz.xbn.full) -> both
    // decompress IDENTICAL to the original dump with window_bits=16.
    return appDecompressLZX((byte*)src, (int)srcSize, dst, (int)dstSize, 16);
}

// The real LZX encoding (Xenon-compatible) depends on xcompress.dll
// (x86). In an x64 build it is not available in-process; see LzxEncoderBridge.*
// The default version here returns false so that the caller clearly
// reports the reason instead of failing silently.
#if !defined(GTAC_HAVE_LZX_ENCODER_BRIDGE)
bool LzxEncode(const uint8_t*, size_t, std::vector<uint8_t>&) {
    return false;
}
#else
bool LzxEncode(const uint8_t* src, size_t srcSize, std::vector<uint8_t>& out) {
    return LzxEncode_ViaHelperProcess(src, srcSize, out);
}
#endif

} // namespace gtac
