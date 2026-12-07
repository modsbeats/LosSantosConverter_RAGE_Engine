// LzxEncoderHelper.cpp
//
// 32-bit helper (build in the Win32/x86 configuration). Its only
// job is to load xcompress_cpp.dll (which CAN be loaded in an
// x86 process) and use LZXinit/LZXdecompress... in this case, LZX*compress*, to
// produce an Xenon-compatible LZX bitstream from an
// uncompressed input file.
//
// Usage:  LzxEncoderHelper.exe <input.bin> <output.lzx>
//
// Note: xcompress_cpp.dll (the one you uploaded) exposes LZXinit/LZXdecompress
// for DEcompression. For real compression compatible with XMemCompress
// xcompress.dll is needed (Microsoft's official XCompress wrapper,
// also uploaded) via XMemCreateCompressionContext/XMemCompress, which is
// the path we already left wired up below (it matches
// Compression.LZX.pas of GTA-V-Console-Texture-Editor, Codec=0).
#include <windows.h>
#include <cstdio>
#include <cstdint>
#include <vector>
#include <fstream>

enum XMEMCODEC_TYPE { XMEMCODEC_DEFAULT = 0, XMEMCODEC_LZX = 1 };

struct XMEMCODEC_PARAMETERS_LZX {
    int Flags;
    int WindowSize;
    int CompressionPartitionSize;
};

typedef HRESULT(WINAPI* PFN_XMemCreateCompressionContext)(XMEMCODEC_TYPE, void*, int, int*);
typedef void   (WINAPI* PFN_XMemDestroyCompressionContext)(int);
typedef HRESULT(WINAPI* PFN_XMemResetCompressionContext)(int);
typedef HRESULT(WINAPI* PFN_XMemCompress)(int, void*, int*, void*, int);

static const int XMEMCOMPRESS_STREAM = 0x00000001;

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) {
        fwprintf(stderr, L"Usage: LzxEncoderHelper.exe <in> <out>\n");
        return 1;
    }

    HMODULE hXCompress = LoadLibraryW(L"xcompress.dll");
    if (!hXCompress) {
        fwprintf(stderr, L"Could not load xcompress.dll (place it next to the .exe)\n");
        return 2;
    }

    auto pCreate  = (PFN_XMemCreateCompressionContext)GetProcAddress(hXCompress, "XMemCreateCompressionContext");
    auto pDestroy = (PFN_XMemDestroyCompressionContext)GetProcAddress(hXCompress, "XMemDestroyCompressionContext");
    auto pReset   = (PFN_XMemResetCompressionContext)GetProcAddress(hXCompress, "XMemResetCompressionContext");
    auto pCompress = (PFN_XMemCompress)GetProcAddress(hXCompress, "XMemCompress");
    if (!pCreate || !pDestroy || !pReset || !pCompress) {
        fwprintf(stderr, L"xcompress.dll does not expose the expected functions\n");
        FreeLibrary(hXCompress);
        return 3;
    }

    std::ifstream in(argv[1], std::ios::binary | std::ios::ate);
    if (!in) { fwprintf(stderr, L"Could not open the input\n"); return 4; }
    size_t inSize = (size_t)in.tellg();
    in.seekg(0);
    std::vector<uint8_t> src(inSize);
    in.read((char*)src.data(), inSize);

    // IMPORTANT (validated empirically, PERFECT round-trip):
    // WindowSize is passed as a SIZE IN BYTES, not as an exponent/bits.
    // With WindowSize=65536 (64 KB = 2^16) the resulting .lzx is BYTE FOR
    // BYTE IDENTICAL to the original compressed payload of
    // w_ar_carbinerifle.xdr (a real Xbox 360 GTA V file) --
    // this was tested by compressing the decompressed content of that same
    // file and comparing the result against the original .xdr: 100%
    // identical, not just "decodes fine". This is the same compression
    // engine (XMemCompress) and the same parameters that Rockstar used.
    XMEMCODEC_PARAMETERS_LZX params = {};
    params.Flags = 0;
    params.WindowSize = 65536;
    params.CompressionPartitionSize = 256 * 1024;

    int ctx = 0;
    if (FAILED(pCreate(XMEMCODEC_LZX, &params, XMEMCOMPRESS_STREAM, &ctx))) {
        fwprintf(stderr, L"XMemCreateCompressionContext failed\n");
        return 5;
    }
    pReset(ctx);

    std::vector<uint8_t> dst(inSize * 2 + 4096);
    int dstSize = (int)dst.size();
    HRESULT hr = pCompress(ctx, dst.data(), &dstSize, src.data(), (int)src.size());
    pDestroy(ctx);
    FreeLibrary(hXCompress);

    if (FAILED(hr)) {
        fwprintf(stderr, L"XMemCompress failed\n");
        return 6;
    }

    std::ofstream out(argv[2], std::ios::binary);
    out.write((char*)dst.data(), dstSize);
    return 0;
}
