// GTAConverterGUI.cpp - simple graphical interface for GTAConverter.exe (same directory).
//   Tabs: File | Folder
//   1. Input   2. Target platform (Xbox 360 / PS3 / PC)   3. Output   + Convert button + progress console
// The GUI does not convert anything by itself: it launches GTAConverter.exe (one process per file) and shows its output live.
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <commdlg.h>
#ifndef MB_ERR_INVALID_UTF8
#define MB_ERR_INVALID_UTF8 0x8
#endif
#ifndef BIF_RETURNONLYFDIRS
#define BIF_RETURNONLYFDIRS 0x1
#endif
#include <commctrl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <string>
#include <vector>
#include <algorithm>
#include <filesystem>
#include <atomic>
#include <cwctype>
#include "../src/FormatTable.h"

namespace fs = std::filesystem;
using namespace gtac;

enum {
    ID_TAB = 100, ID_IN_EDIT, ID_IN_BTN, ID_PLAT_X360, ID_PLAT_PS3, ID_PLAT_PC, ID_OUT_EDIT, ID_OUT_BTN,
    ID_RUN, ID_CANCEL, ID_LOG, ID_PROG, ID_STATUS, ID_G1, ID_G2, ID_G3, ID_HINT_IN, ID_HINT_OUT, ID_CLEAR
};
enum { WM_LOG = WM_APP + 1, WM_STATUS, WM_PROGRESS, WM_DONE };

static HINSTANCE g_inst;
static HWND g_wnd, g_tab, g_inEdit, g_inBtn, g_r360, g_rPs3, g_rPc, g_outEdit, g_outBtn, g_run, g_cancel, g_clear, g_log, g_prog, g_status;
static HWND g_g1, g_g2, g_g3, g_hintIn, g_hintOut;
static HFONT g_font, g_mono, g_bold;
static int g_dpi = 96;
static std::atomic<bool> g_running{ false }, g_stop{ false };
static std::atomic<HANDLE> g_proc{ nullptr };
static HANDLE g_thread = nullptr;

static int S(int v) { return MulDiv(v, g_dpi, 96); }
static bool FolderMode() { return TabCtrl_GetCurSel(g_tab) == 1; }

static std::wstring GetText(HWND h) {
    int n = GetWindowTextLengthW(h); std::wstring s((size_t)n + 1, L'\0');
    GetWindowTextW(h, &s[0], n + 1); s.resize((size_t)n); return s;
}
static std::string Narrow(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0'); WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr); return s;
}
static std::wstring Widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_UTF8, s.c_str(), (int)s.size(), nullptr, 0);
    UINT cp = CP_UTF8;
    if (n <= 0) { cp = CP_OEMCP; n = MultiByteToWideChar(cp, 0, s.c_str(), (int)s.size(), nullptr, 0); }
    std::wstring w((size_t)n, L'\0'); MultiByteToWideChar(cp, cp == CP_UTF8 ? MB_ERR_INVALID_UTF8 : 0, s.c_str(), (int)s.size(), &w[0], n); return w;
}

static void PostLog(const std::wstring& s) { PostMessageW(g_wnd, WM_LOG, 0, (LPARAM)new std::wstring(s)); }
static void PostStatus(const std::wstring& s) { PostMessageW(g_wnd, WM_STATUS, 0, (LPARAM)new std::wstring(s)); }

static void AppendLog(const std::wstring& text) {
    std::wstring t; t.reserve(text.size() + 16);
    for (size_t i = 0; i < text.size(); i++) {
        if (text[i] == L'\r') continue;
        if (text[i] == L'\n') t += L"\r\n"; else t += text[i];
    }
    int len = GetWindowTextLengthW(g_log);
    if (len > 2000000) { SendMessageW(g_log, EM_SETSEL, 0, 500000); SendMessageW(g_log, EM_REPLACESEL, FALSE, (LPARAM)L""); len = GetWindowTextLengthW(g_log); }
    SendMessageW(g_log, EM_SETSEL, (WPARAM)len, (LPARAM)len);
    SendMessageW(g_log, EM_REPLACESEL, FALSE, (LPARAM)t.c_str());
    SendMessageW(g_log, EM_SCROLLCARET, 0, 0);
}

static const wchar_t* TargetArg() {
    if (SendMessageW(g_rPs3, BM_GETCHECK, 0, 0) == BST_CHECKED) return L"cell";
    if (SendMessageW(g_rPc, BM_GETCHECK, 0, 0) == BST_CHECKED) return L"pc";
    return L"xenon";
}
static Platform TargetPlatform() {
    std::wstring t = TargetArg(); return t == L"cell" ? Platform::Cell : t == L"pc" ? Platform::PC : Platform::Xenon;
}
static const wchar_t* TargetName(Platform p) { return p == Platform::Cell ? L"PS3" : p == Platform::PC ? L"PC" : L"Xbox 360"; }

// ---- running GTAConverter.exe with output capture ---------------------------------------------------
static std::wstring ExeDir() {
    wchar_t b[MAX_PATH * 2]; GetModuleFileNameW(nullptr, b, (DWORD)std::size(b)); return fs::path(b).parent_path().wstring();
}
static std::wstring CliPath() { return (fs::path(ExeDir()) / L"GTAConverter.exe").wstring(); }

// returns the exit code (-1 if it could not be launched / cancelled)
static int RunCli(const std::wstring& in, const wchar_t* target, const std::wstring& out) {
    std::wstring cli = CliPath();
    std::wstring cmd = L"\"" + cli + L"\" \"" + in + L"\" " + target;
    if (!out.empty()) cmd += L" \"" + out + L"\"";
    SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) { PostLog(L"ERROR: could not create the pipe.\n"); return -1; }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{}; si.cb = sizeof(si); si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    si.hStdOutput = wr; si.hStdError = wr; si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> buf(cmd.begin(), cmd.end()); buf.push_back(0);
    BOOL ok = CreateProcessW(cli.c_str(), buf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, ExeDir().c_str(), &si, &pi);
    CloseHandle(wr);
    if (!ok) { CloseHandle(rd); PostLog(L"ERROR: could not run " + cli + L"\n(it must be in the same folder as this interface)\n"); return -1; }
    g_proc = pi.hProcess;
    std::string pending; char chunk[4096]; DWORD n;
    while (ReadFile(rd, chunk, sizeof(chunk), &n, nullptr) && n) {
        pending.append(chunk, n);
        size_t cut = pending.find_last_of('\n');          // send only complete lines (avoids cutting UTF-8)
        if (cut != std::string::npos) { PostLog(Widen(pending.substr(0, cut + 1))); pending.erase(0, cut + 1); }
    }
    if (!pending.empty()) PostLog(Widen(pending) + L"\n");
    CloseHandle(rd);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD rc = 1; GetExitCodeProcess(pi.hProcess, &rc);
    g_proc = nullptr; CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    return g_stop ? -1 : (int)rc;
}

struct Job { bool folder; std::wstring in, out; const wchar_t* target; Platform tp; };

static DWORD WINAPI Worker(LPVOID p) {
    Job* job = (Job*)p; int ok = 0, fail = 0, skip = 0; std::error_code ec;
    if (!job->folder) {
        std::wstring ext = fs::path(job->in).extension().wstring(); if (!ext.empty()) ext = ext.substr(1);
        std::string e = Narrow(ext); std::string logical; PlatformFromExtension(e, &logical);
        if (logical.empty()) { PostLog(L"ERROR: extension ." + ext + L" not supported.\n"); fail++; }
        else {
            std::wstring out = job->out;
            if (!out.empty() && (fs::is_directory(out, ec) || out.back() == L'\\' || out.back() == L'/')) {
                fs::create_directories(out, ec);
                out = (fs::path(out) / (fs::path(job->in).stem().wstring() + L"." + Widen(TranslateExtension(e, job->tp)))).wstring();
            } else if (!out.empty()) fs::create_directories(fs::path(out).parent_path(), ec);
            PostStatus(L"Converting " + fs::path(job->in).filename().wstring() + L" ...");
            PostLog(L">>> " + fs::path(job->in).filename().wstring() + L" -> " + TargetName(job->tp) + L"\n");
            int rc = RunCli(job->in, job->target, out);
            if (rc == 0) { ok++; PostLog(L"=== OK\n"); } else { fail++; PostLog(g_stop ? L"=== CANCELLED\n" : L"=== ERROR (code " + std::to_wstring(rc) + L")\n"); }
        }
    } else {
        fs::path in(job->in), out = job->out.empty() ? in / (L"converted_" + std::wstring(job->target)) : fs::path(job->out);
        fs::create_directories(out, ec);
        struct Item { fs::path p; std::wstring ext; };
        std::vector<Item> items; std::wstring outStr = fs::weakly_canonical(out, ec).wstring();
        for (auto& e : fs::recursive_directory_iterator(in, ec)) {
            if (!e.is_regular_file(ec)) continue;
            fs::path p = e.path();
            if (!outStr.empty() && fs::weakly_canonical(p, ec).wstring().find(outStr) == 0) continue;   // do not reconvert the output folder
            std::wstring ext = p.extension().wstring(); if (!ext.empty()) ext = ext.substr(1);
            std::string logical; Platform sp = PlatformFromExtension(Narrow(ext), &logical);
            if (logical.empty()) continue;
            if (sp == job->tp) { PostLog(L"[skipped, already " + std::wstring(TargetName(job->tp)) + L"] " + p.filename().wstring() + L"\n"); skip++; continue; }
            items.push_back({ p, ext });
        }
        std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.p < b.p; });
        PostLog(L"Files to convert: " + std::to_wstring(items.size()) + L"\n\n");
        PostMessageW(g_wnd, WM_PROGRESS, 0, (LPARAM)items.size());
        for (size_t i = 0; i < items.size() && !g_stop; i++) {
            auto& it = items[i];
            fs::path rel = fs::relative(it.p.parent_path(), in, ec), od = out / rel; fs::create_directories(od, ec);
            fs::path o = od / (it.p.stem().wstring() + L"." + Widen(TranslateExtension(Narrow(it.ext), job->tp)));
            PostStatus(L"[" + std::to_wstring(i + 1) + L"/" + std::to_wstring(items.size()) + L"] " + it.p.filename().wstring());
            PostLog(L"[" + std::to_wstring(i + 1) + L"/" + std::to_wstring(items.size()) + L"] " + it.p.filename().wstring() + L" -> " + o.filename().wstring() + L"\n");
            int rc = RunCli(it.p.wstring(), job->target, o.wstring());
            if (rc == 0 && fs::exists(o, ec)) { ok++; PostLog(L"=== OK\n\n"); } else { fail++; PostLog(g_stop ? L"=== CANCELLED\n\n" : L"=== ERROR (code " + std::to_wstring(rc) + L")\n\n"); }
            PostMessageW(g_wnd, WM_PROGRESS, 1, (LPARAM)(i + 1));
        }
        PostLog(L"Output: " + out.wstring() + L"\n");
    }
    std::wstring sum = L"Finished: " + std::to_wstring(ok) + L" converted, " + std::to_wstring(fail) + L" with errors, " + std::to_wstring(skip) + L" skipped.";
    PostLog(L"\n" + sum + L"\n");
    PostMessageW(g_wnd, WM_DONE, (WPARAM)(fail ? 1 : 0), (LPARAM)new std::wstring(sum));
    delete job; return 0;
}

// ---- dialogos -----------------------------------------------------------------------------------------------
static bool PickFolder(HWND owner, const wchar_t* title, std::wstring& out) {
    BROWSEINFOW bi{}; bi.hwndOwner = owner; bi.lpszTitle = title; bi.ulFlags = BIF_RETURNONLYFDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi); if (!pidl) return false;
    wchar_t path[MAX_PATH]; bool ok = SHGetPathFromIDListW(pidl, path) != 0; CoTaskMemFree(pidl); if (ok) out = path; return ok;
}
static std::wstring BuildFilter() {
    // "All supported" + each known extension
    std::wstring all;
    for (auto& r : kFormatTable) for (const char* e : { r.pc, r.xenon, r.cell }) { all += L"*." + Widen(e) + L";"; }
    if (!all.empty()) all.pop_back();
    std::wstring f = L"RAGE resources (" + all + L")"; f.push_back(L'\0'); f += all; f.push_back(L'\0');
    f += L"All files (*.*)"; f.push_back(L'\0'); f += L"*.*"; f.push_back(L'\0'); return f;
}
static bool PickFile(HWND owner, bool save, std::wstring& out, const std::wstring& initial) {
    wchar_t path[MAX_PATH * 2] = {}; if (!initial.empty() && !fs::is_directory(initial)) wcsncpy(path, initial.c_str(), MAX_PATH * 2 - 1);
    OPENFILENAMEW o{}; o.lStructSize = sizeof(o); o.hwndOwner = owner; o.lpstrFile = path; o.nMaxFile = MAX_PATH * 2;
    std::wstring flt = BuildFilter(); o.lpstrFilter = flt.c_str(); o.nFilterIndex = save ? 2 : 1;
    o.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (!(save ? GetSaveFileNameW(&o) : GetOpenFileNameW(&o))) return false;
    out = path; return true;
}

// ---- interface ----------------------------------------------------------------------------------------------
static void UpdateTexts() {
    bool f = FolderMode();
    SetWindowTextW(g_g1, f ? L"1. Input folder (all resources are converted, subfolders included)" : L"1. Input file");
    SetWindowTextW(g_g3, f ? L"3. Output folder" : L"3. Output file or folder");
    SetWindowTextW(g_hintIn, f ? L"Choose the folder with the .ydr .yft .ytd .xdr .cft ... to convert." : L"Choose the file to convert (.ydr .yft .ytd .ydd .ybn .xdr .cft ...). You can also drag it onto this window.");
    SetWindowTextW(g_hintOut, f ? L"Empty = \"converted_<platform>\" is created inside the input folder." : L"Empty = next to the original. If you specify a folder, the name and extension are set automatically.");
}
static void Layout() {
    RECT rc; GetClientRect(g_wnd, &rc); int W = rc.right, H = rc.bottom, m = S(12);
    int y = m, w = W - 2 * m;
    MoveWindow(g_tab, m, y, w, S(30), TRUE); y += S(38);
    int gh = S(86), ebh = S(24), bw = S(104);
    // 1 input
    MoveWindow(g_g1, m, y, w, gh, TRUE);
    MoveWindow(g_inEdit, m + S(10), y + S(22), w - bw - S(30), ebh, TRUE); MoveWindow(g_inBtn, W - m - bw - S(10), y + S(21), bw, ebh + S(2), TRUE);
    MoveWindow(g_hintIn, m + S(10), y + S(54), w - S(20), S(26), TRUE); y += gh + S(8);
    // 2 platform
    int ph = S(58); MoveWindow(g_g2, m, y, w, ph, TRUE);
    int rw = (w - S(20)) / 3; MoveWindow(g_r360, m + S(10), y + S(24), rw, S(24), TRUE); MoveWindow(g_rPs3, m + S(10) + rw, y + S(24), rw, S(24), TRUE); MoveWindow(g_rPc, m + S(10) + 2 * rw, y + S(24), rw, S(24), TRUE);
    y += ph + S(8);
    // 3 output
    MoveWindow(g_g3, m, y, w, gh, TRUE);
    MoveWindow(g_outEdit, m + S(10), y + S(22), w - bw - S(30), ebh, TRUE); MoveWindow(g_outBtn, W - m - bw - S(10), y + S(21), bw, ebh + S(2), TRUE);
    MoveWindow(g_hintOut, m + S(10), y + S(54), w - S(20), S(26), TRUE); y += gh + S(10);
    // botones
    int bh = S(36);
    MoveWindow(g_run, m, y, S(170), bh, TRUE); MoveWindow(g_cancel, m + S(178), y, S(110), bh, TRUE); MoveWindow(g_clear, m + S(296), y, S(110), bh, TRUE);
    MoveWindow(g_prog, m + S(420), y + S(6), W - 2 * m - S(420), S(24), TRUE); y += bh + S(6);
    MoveWindow(g_status, m, y, w, S(20), TRUE); y += S(24);
    MoveWindow(g_log, m, y, w, std::max(S(80), H - y - m), TRUE);
}
static HWND Mk(const wchar_t* cls, const wchar_t* txt, DWORD style, int id, DWORD ex = 0) {
    HWND h = CreateWindowExW(ex, cls, txt, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, g_wnd, (HMENU)(INT_PTR)id, g_inst, nullptr);
    SendMessageW(h, WM_SETFONT, (WPARAM)g_font, TRUE); return h;
}
static void SetRunning(bool r) {
    g_running = r; EnableWindow(g_run, !r); EnableWindow(g_cancel, r);
    for (HWND h : { g_tab, g_inEdit, g_inBtn, g_r360, g_rPs3, g_rPc, g_outEdit, g_outBtn }) EnableWindow(h, !r);
}
static void StartConvert() {
    if (g_running) return;
    std::wstring in = GetText(g_inEdit), out = GetText(g_outEdit);
    while (!in.empty() && (in.front() == L'"' || in.front() == L' ')) in.erase(in.begin());
    while (!in.empty() && (in.back() == L'"' || in.back() == L' ')) in.pop_back();
    if (in.size() > 3 && (in.back() == L'\\' || in.back() == L'/')) in.pop_back();
    while (!out.empty() && (out.front() == L'"' || out.front() == L' ')) out.erase(out.begin());
    while (!out.empty() && (out.back() == L'"' || out.back() == L' ') ) out.pop_back();
    bool folder = FolderMode(); std::error_code ec;
    if (in.empty()) { MessageBoxW(g_wnd, folder ? L"Choose the input folder." : L"Choose the input file.", L"GTAConverter", MB_ICONINFORMATION); return; }
    if (folder ? !fs::is_directory(in, ec) : !fs::is_regular_file(in, ec)) { MessageBoxW(g_wnd, folder ? L"The input folder does not exist." : L"The input file does not exist.", L"GTAConverter", MB_ICONWARNING); return; }
    if (!fs::exists(CliPath(), ec)) { MessageBoxW(g_wnd, (L"GTAConverter.exe was not found next to this interface:\n" + CliPath()).c_str(), L"GTAConverter", MB_ICONERROR); return; }
    if (!folder) {
        std::wstring ex = fs::path(in).extension().wstring(); if (!ex.empty()) ex = ex.substr(1);
        std::string logical; Platform sp = PlatformFromExtension(Narrow(ex), &logical);
        if (logical.empty()) { MessageBoxW(g_wnd, L"Extension not supported.", L"GTAConverter", MB_ICONWARNING); return; }
        if (sp == TargetPlatform()) { MessageBoxW(g_wnd, (L"The file is already for " + std::wstring(TargetName(sp)) + L". Choose another target platform.").c_str(), L"GTAConverter", MB_ICONINFORMATION); return; }
    }
    SetRunning(true); g_stop = false;
    PostMessageW(g_prog, PBM_SETRANGE32, 0, 1); SendMessageW(g_prog, PBM_SETPOS, 0, 0);
    if (!folder) { SetWindowLongW(g_prog, GWL_STYLE, GetWindowLongW(g_prog, GWL_STYLE) | PBS_MARQUEE); SendMessageW(g_prog, PBM_SETMARQUEE, TRUE, 30); }
    else { SetWindowLongW(g_prog, GWL_STYLE, GetWindowLongW(g_prog, GWL_STYLE) & ~PBS_MARQUEE); }
    SetWindowTextW(g_log, L""); SetWindowTextW(g_status, L"Preparing ...");
    Job* j = new Job{ folder, in, out, TargetArg(), TargetPlatform() };
    g_thread = CreateThread(nullptr, 0, Worker, j, 0, nullptr);
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_CREATE: {
        g_wnd = h;
        g_font = CreateFontW(-MulDiv(9, g_dpi, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        g_bold = CreateFontW(-MulDiv(10, g_dpi, 72), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        g_mono = CreateFontW(-MulDiv(9, g_dpi, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
        g_tab = Mk(WC_TABCONTROLW, L"", WS_TABSTOP, ID_TAB);
        TCITEMW ti{}; ti.mask = TCIF_TEXT; ti.pszText = (LPWSTR)L"  File  "; TabCtrl_InsertItem(g_tab, 0, &ti); ti.pszText = (LPWSTR)L"  Folder  "; TabCtrl_InsertItem(g_tab, 1, &ti);
        g_g1 = Mk(L"BUTTON", L"", BS_GROUPBOX, ID_G1);
        g_inEdit = Mk(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, ID_IN_EDIT, WS_EX_CLIENTEDGE);
        g_inBtn = Mk(L"BUTTON", L"Browse...", WS_TABSTOP | BS_PUSHBUTTON, ID_IN_BTN);
        g_hintIn = Mk(L"STATIC", L"", SS_LEFT, ID_HINT_IN);
        g_g2 = Mk(L"BUTTON", L"2. Target platform (convert to)", BS_GROUPBOX, ID_G2);
        g_r360 = Mk(L"BUTTON", L"Xbox 360", WS_GROUP | WS_TABSTOP | BS_AUTORADIOBUTTON, ID_PLAT_X360);
        g_rPs3 = Mk(L"BUTTON", L"PS3", BS_AUTORADIOBUTTON, ID_PLAT_PS3);
        g_rPc = Mk(L"BUTTON", L"PC", BS_AUTORADIOBUTTON, ID_PLAT_PC);
        SendMessageW(g_rPc, BM_SETCHECK, BST_CHECKED, 0);
        g_g3 = Mk(L"BUTTON", L"", BS_GROUPBOX, ID_G3);
        g_outEdit = Mk(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, ID_OUT_EDIT, WS_EX_CLIENTEDGE);
        g_outBtn = Mk(L"BUTTON", L"Browse...", WS_TABSTOP | BS_PUSHBUTTON, ID_OUT_BTN);
        g_hintOut = Mk(L"STATIC", L"", SS_LEFT, ID_HINT_OUT);
        g_run = Mk(L"BUTTON", L"Convert", WS_TABSTOP | BS_DEFPUSHBUTTON, ID_RUN); SendMessageW(g_run, WM_SETFONT, (WPARAM)g_bold, TRUE);
        g_cancel = Mk(L"BUTTON", L"Cancel", WS_TABSTOP | BS_PUSHBUTTON, ID_CANCEL); EnableWindow(g_cancel, FALSE);
        g_clear = Mk(L"BUTTON", L"Clear console", WS_TABSTOP | BS_PUSHBUTTON, ID_CLEAR);
        g_prog = Mk(PROGRESS_CLASSW, L"", 0, ID_PROG);
        g_status = Mk(L"STATIC", L"Ready.", SS_LEFT | SS_ENDELLIPSIS, ID_STATUS);
        g_log = Mk(L"EDIT", L"", WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, ID_LOG, WS_EX_CLIENTEDGE);
        SendMessageW(g_log, WM_SETFONT, (WPARAM)g_mono, TRUE); SendMessageW(g_log, EM_SETLIMITTEXT, 0x7FFFFFFE, 0);
        SendMessageW(g_inEdit, EM_SETCUEBANNER, TRUE, (LPARAM)L"Input path"); SendMessageW(g_outEdit, EM_SETCUEBANNER, TRUE, (LPARAM)L"Optional");
        UpdateTexts(); Layout(); DragAcceptFiles(h, TRUE);
        AppendLog(L"GTAConverter - PC (Gen8) <-> Xbox 360 <-> PS3\r\n1) Choose input  2) Choose target platform  3) Choose output  ->  Convert\r\n");
        return 0; }
    case WM_SIZE: if (g_tab) Layout(); return 0;
    case WM_GETMINMAXINFO: { auto* mi = (MINMAXINFO*)lp; mi->ptMinTrackSize.x = S(560); mi->ptMinTrackSize.y = S(560); return 0; }
    case WM_CTLCOLORSTATIC: if ((HWND)lp == g_log) { SetBkColor((HDC)wp, GetSysColor(COLOR_WINDOW)); return (LRESULT)GetSysColorBrush(COLOR_WINDOW); } break;
    case WM_NOTIFY: if (((NMHDR*)lp)->idFrom == ID_TAB && ((NMHDR*)lp)->code == TCN_SELCHANGE) { SetWindowTextW(g_inEdit, L""); SetWindowTextW(g_outEdit, L""); UpdateTexts(); } return 0;
    case WM_DROPFILES: {
        if (g_running) { DragFinish((HDROP)wp); return 0; }
        wchar_t p[MAX_PATH * 2]; if (DragQueryFileW((HDROP)wp, 0, p, MAX_PATH * 2)) {
            bool isDir = fs::is_directory(p); TabCtrl_SetCurSel(g_tab, isDir ? 1 : 0); UpdateTexts(); SetWindowTextW(g_inEdit, p); SetWindowTextW(g_outEdit, L""); }
        DragFinish((HDROP)wp); return 0; }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_IN_BTN: { std::wstring p; if (FolderMode() ? PickFolder(h, L"Input folder", p) : PickFile(h, false, p, L"")) SetWindowTextW(g_inEdit, p.c_str()); break; }
        case ID_OUT_BTN: {
            std::wstring p;
            if (FolderMode()) { if (PickFolder(h, L"Output folder", p)) SetWindowTextW(g_outEdit, p.c_str()); }
            else {   // file: suggest the name with the target extension
                std::wstring in = GetText(g_inEdit), init;
                if (!in.empty()) { std::wstring e = fs::path(in).extension().wstring(); if (!e.empty()) e = e.substr(1);
                    init = fs::path(in).stem().wstring() + L"." + Widen(TranslateExtension(Narrow(e), TargetPlatform())); }
                if (PickFile(h, true, p, init)) SetWindowTextW(g_outEdit, p.c_str()); }
            break; }
        case ID_RUN: StartConvert(); break;
        case ID_CANCEL: if (g_running) { g_stop = true; if (HANDLE hp = g_proc.load()) TerminateProcess(hp, 1); SetWindowTextW(g_status, L"Cancelling ..."); } break;
        case ID_CLEAR: SetWindowTextW(g_log, L""); break;
        }
        return 0;
    case WM_LOG: { auto* s = (std::wstring*)lp; AppendLog(*s); delete s; return 0; }
    case WM_STATUS: { auto* s = (std::wstring*)lp; SetWindowTextW(g_status, s->c_str()); delete s; return 0; }
    case WM_PROGRESS:
        if (wp == 0) { SendMessageW(g_prog, PBM_SETRANGE32, 0, (int)std::max<LPARAM>(1, lp)); SendMessageW(g_prog, PBM_SETPOS, 0, 0); }
        else SendMessageW(g_prog, PBM_SETPOS, (WPARAM)lp, 0);
        return 0;
    case WM_DONE: {
        auto* s = (std::wstring*)lp; SetWindowTextW(g_status, s->c_str()); delete s;
        SendMessageW(g_prog, PBM_SETMARQUEE, FALSE, 0); SetWindowLongW(g_prog, GWL_STYLE, GetWindowLongW(g_prog, GWL_STYLE) & ~PBS_MARQUEE);
        int hi = 1; SendMessageW(g_prog, PBM_SETRANGE32, 0, hi); SendMessageW(g_prog, PBM_SETPOS, wp ? 0 : hi, 0);
        if (g_thread) { WaitForSingleObject(g_thread, 2000); CloseHandle(g_thread); g_thread = nullptr; }
        SetRunning(false); MessageBeep(wp ? MB_ICONEXCLAMATION : MB_OK); return 0; }
    case WM_CLOSE:
        if (g_running && MessageBoxW(h, L"A conversion is in progress. Cancel and exit?", L"GTAConverter", MB_YESNO | MB_ICONQUESTION) != IDYES) return 0;
        g_stop = true; if (HANDLE hp = g_proc.load()) TerminateProcess(hp, 1);
        DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    g_inst = inst; CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX ic{ sizeof(ic), ICC_TAB_CLASSES | ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES }; InitCommonControlsEx(&ic);
    HDC dc = GetDC(nullptr); g_dpi = GetDeviceCaps(dc, LOGPIXELSX); ReleaseDC(nullptr, dc); if (g_dpi < 96) g_dpi = 96;
    WNDCLASSEXW wc{ sizeof(wc) }; wc.lpfnWndProc = WndProc; wc.hInstance = inst; wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1); wc.lpszClassName = L"GTAConverterGUI"; wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    RegisterClassExW(&wc);
    HWND w = CreateWindowExW(0, wc.lpszClassName, L"GTAConverter - Xbox 360 / PS3 / PC", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, S(760), S(760), nullptr, nullptr, inst, nullptr);
    {   // Optional arguments: <input> [--platform xbox|ps3|pc] [--out <path>] [--run]   (also when dragging a file onto the .exe)
        int ac = 0; LPWSTR* av = CommandLineToArgvW(GetCommandLineW(), &ac); bool run = false;
        for (int i = 1; av && i < ac; i++) {
            std::wstring a = av[i];
            if (a == L"--run") run = true;
            else if (a == L"--platform" && i + 1 < ac) { std::wstring p = av[++i]; for (auto& c : p) c = (wchar_t)towlower(c);
                bool ps3 = p == L"ps3" || p == L"cell", pc = p == L"pc";
                SendMessageW(g_r360, BM_SETCHECK, (!ps3 && !pc) ? BST_CHECKED : BST_UNCHECKED, 0); SendMessageW(g_rPs3, BM_SETCHECK, ps3 ? BST_CHECKED : BST_UNCHECKED, 0); SendMessageW(g_rPc, BM_SETCHECK, pc ? BST_CHECKED : BST_UNCHECKED, 0); }
            else if (a == L"--out" && i + 1 < ac) SetWindowTextW(g_outEdit, av[++i]);
            else if (a.rfind(L"--", 0) != 0) { std::error_code ec; TabCtrl_SetCurSel(g_tab, fs::is_directory(a, ec) ? 1 : 0); UpdateTexts(); SetWindowTextW(g_inEdit, a.c_str()); }
        }
        if (av) LocalFree(av);
        if (run) PostMessageW(w, WM_COMMAND, MAKEWPARAM(ID_RUN, BN_CLICKED), 0);
    }
    ShowWindow(w, show); UpdateWindow(w);
    MSG msg; while (GetMessageW(&msg, nullptr, 0, 0) > 0) { if (!IsDialogMessageW(w, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); } }
    return (int)msg.wParam;
}
