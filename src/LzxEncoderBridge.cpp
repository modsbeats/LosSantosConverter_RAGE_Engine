// LzxEncoderBridge.cpp - GTAConverter
// Only compiled if you define GTAC_HAVE_LZX_ENCODER_BRIDGE (see Compression.h).
#include "LzxEncoderBridge.h"
#include <windows.h>
#include <fstream>
#include <filesystem>

namespace gtac {

bool LzxEncode_ViaHelperProcess(const uint8_t* src, size_t srcSize, std::vector<uint8_t>& out) {
    namespace fs = std::filesystem;
    wchar_t tmpDir[MAX_PATH];
    GetTempPathW(MAX_PATH, tmpDir);
    fs::path inPath  = fs::path(tmpDir) / L"gtac_lzx_in.tmp";
    fs::path outPath = fs::path(tmpDir) / L"gtac_lzx_out.tmp";

    {
        std::ofstream in(inPath, std::ios::binary);
        if (!in) return false;
        in.write((const char*)src, (std::streamsize)srcSize);
    }

    // The helper must live next to the main .exe.
    wchar_t exeDir[MAX_PATH];
    GetModuleFileNameW(nullptr, exeDir, MAX_PATH);
    fs::path helperPath = fs::path(exeDir).parent_path() / L"LzxEncoderHelper.exe";
    if (!fs::exists(helperPath)) return false;

    std::wstring cmd = L"\"" + helperPath.wstring() + L"\" \"" + inPath.wstring() +
        L"\" \"" + outPath.wstring() + L"\"";

    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(0);

    if (!CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, FALSE,
        0, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    if (exitCode != 0 || !fs::exists(outPath)) return false;

    std::ifstream outFile(outPath, std::ios::binary | std::ios::ate);
    if (!outFile) return false;
    size_t size = (size_t)outFile.tellg();
    outFile.seekg(0);
    out.resize(size);
    outFile.read((char*)out.data(), size);
    return true;
}

} // namespace gtac
