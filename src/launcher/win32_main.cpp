// BISR.exe - the Windows launcher.
//
// Lets the player pick their own ROM, identifies it, builds the native game from it locally
// (recomp/setup_game.py with the bundled Python, dsd, Ninja, GCC and SDL3) and starts it.
// All decisions live in bisr/launcher/core.h; this file is only the window and the processes.
//
// Nothing here uploads, copies into the program folder or modifies the ROM.

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <urlmon.h>   // BISR 0.2.6: URLDownloadToFileW (compiler download)

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "bisr/launcher/core.h"
#include "bisr/rom/profiles.h"

namespace fs = std::filesystem;
using namespace bisr;
using namespace bisr::launcher;

namespace {

// ---------------------------------------------------------------- helpers

std::wstring widen(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string narrow(std::wstring_view w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::string stamp() {
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_s(&tm, &t);
    char b[32];
    std::strftime(b, sizeof b, "%Y%m%d-%H%M%S", &tm);
    return b;
}

std::string size_text(std::uint64_t n) {
    char b[64];
    std::snprintf(b, sizeof b, "%llu bytes (%.1f MiB)", static_cast<unsigned long long>(n),
                  static_cast<double>(n) / 1048576.0);
    return b;
}

std::string read_text(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

void write_text(const fs::path& p, const std::string& s) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream(p, std::ios::binary) << s;
}

std::wstring command_line(const fs::path& exe, const std::vector<std::string>& args) {
    std::string cmd = quote_windows_arg(path_utf8(exe));
    for (const auto& a : args) cmd += " " + quote_windows_arg(a);
    return widen(cmd);
}

// ---------------------------------------------------------------- state

enum : UINT {
    WM_APP_ROM = WM_APP + 1,     // lParam: RomReport*
    WM_APP_LINE,                 // lParam: std::string*
    WM_APP_BUILD_DONE,           // wParam: exit code
    WM_APP_GAME_DONE,            // wParam: exit code
    WM_APP_HASH_PROGRESS,        // wParam: percent
    WM_APP_DEVKIT_DONE,          // lParam: std::string* (empty = ok, else the error)  BISR 0.2.6
    WM_APP_STATUS,               // lParam: std::string*  BISR 0.2.6
};

enum : int {
    ID_SELECT = 100, ID_BUILD, ID_PLAY, ID_CANCEL,
    ID_SETTINGS, ID_CONTROLS, ID_COMPAT, ID_SAVES, ID_LOG, ID_ABOUT,
    ID_SETTINGS_OK = 300, ID_SETTINGS_CANCEL, ID_SETTINGS_PAGE = 350, ID_SETTINGS_COMBO = 400,
    ID_LOG_FOLDER = 500,
};

struct App {
    HINSTANCE inst{};
    HWND wnd{}, title{}, subtitle{}, select{}, build{}, play{}, cancel{};
    HWND rom_box{}, rom_info{}, build_box{}, status{}, progress{};
    std::vector<HWND> stage_lines;
    std::vector<HWND> bottom;
    HWND log_wnd{}, log_edit{};
    HFONT font{}, font_bold{}, font_title{}, font_sub{}, font_mono{};
    int dpi = 96;

    Paths paths;
    Settings settings;
    fs::path rom_path;
    std::unique_ptr<rom::RomReport> rom;
    BuildCheck build_state;
    fs::path work;

    bool hashing = false, building = false, game_running = false;
    bool downloading = false;   // BISR 0.2.6: compiler download running
    bool game_running_since_reset = false;   // append to game.log after a soft reset
    bool bios_requested = false;   // BISR: setup_game.py asked for an ARM7 BIOS (exit 4)
    HANDLE job{};
    std::ofstream build_log;
    int current_stage = -1;
    std::vector<int> stage_state;   // 0 waiting, 1 running, 2 done, 3 failed
    std::string last_error;
    std::atomic<bool> cancel_hash{false};
};

App g;

int px(int v) { return MulDiv(v, g.dpi, 96); }

HFONT make_font(int pt, int weight, const wchar_t* face = L"Segoe UI") {
    return CreateFontW(-MulDiv(pt, g.dpi, 72), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
}

HWND make(const wchar_t* cls, const wchar_t* text, DWORD style, int id, HWND parent = nullptr, DWORD ex = 0) {
    HWND h = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, parent ? parent : g.wnd,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g.inst, nullptr);
    SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(g.font), TRUE);
    return h;
}

void set_text(HWND h, const std::string& s) { SetWindowTextW(h, widen(s).c_str()); }

// ---------------------------------------------------------------- log

void log_line(const std::string& line) {
    if (g.build_log.is_open()) g.build_log << line << "\n";
    if (!g.log_edit) return;
    std::wstring w = widen(line) + L"\r\n";
    const int len = GetWindowTextLengthW(g.log_edit);
    if (len > 2'000'000) {   // keep the box responsive; the file has everything
        SendMessageW(g.log_edit, EM_SETSEL, 0, 1'000'000);
        SendMessageW(g.log_edit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(L""));
    }
    SendMessageW(g.log_edit, EM_SETSEL, static_cast<WPARAM>(-1), -1);
    SendMessageW(g.log_edit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(w.c_str()));
}

LRESULT CALLBACK log_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_SIZE: {
        RECT r;
        GetClientRect(h, &r);
        MoveWindow(g.log_edit, 0, 0, r.right, r.bottom - px(40), TRUE);
        MoveWindow(GetDlgItem(h, ID_LOG_FOLDER), px(8), r.bottom - px(34), px(180), px(28), TRUE);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == ID_LOG_FOLDER) {
            std::error_code ec;
            fs::create_directories(g.paths.logs(), ec);
            ShellExecuteW(h, L"open", g.paths.logs().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        return 0;
    case WM_CLOSE:
        ShowWindow(h, SW_HIDE);
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

void create_log_window() {
    WNDCLASSW wc{};
    wc.lpfnWndProc = log_proc;
    wc.hInstance = g.inst;
    wc.lpszClassName = L"BISRLog";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.hIcon = LoadIconW(g.inst, L"APPICON");
    RegisterClassW(&wc);
    g.log_wnd = CreateWindowExW(0, L"BISRLog", L"BISR - Log", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                px(900), px(560), g.wnd, nullptr, g.inst, nullptr);
    g.log_edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                 WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY |
                                     ES_AUTOVSCROLL | ES_AUTOHSCROLL,
                                 0, 0, 10, 10, g.log_wnd, nullptr, g.inst, nullptr);
    SendMessageW(g.log_edit, WM_SETFONT, reinterpret_cast<WPARAM>(g.font_mono), TRUE);
    SendMessageW(g.log_edit, EM_SETLIMITTEXT, 0, 0);
    HWND b = CreateWindowExW(0, L"BUTTON", L"Open logs folder", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10,
                             g.log_wnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_LOG_FOLDER)), g.inst, nullptr);
    SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(g.font), TRUE);
    RECT r;
    GetClientRect(g.log_wnd, &r);
    SendMessageW(g.log_wnd, WM_SIZE, 0, MAKELPARAM(r.right, r.bottom));
}

// ---------------------------------------------------------------- display

// BISR: the reference dump, or an alternate dump of the same release whose code modules
// setup_game.py compares with the supported version during the build.
bool rom_buildable() {
    return g.rom && g.rom->id.profile &&
           (g.rom->id.status == rom::RomStatus::Supported || g.rom->id.status == rom::RomStatus::AlternateDump);
}

void refresh_build_state(bool verify_hash) {
    g.build_state = {};
    g.work.clear();
    if (rom_buildable()) {
        g.work = g.paths.work_for(g.rom->id.profile->id, g.rom->sha1);
        g.build_state = check_build(g.work, g.rom->sha1, verify_hash);
    }
}

void update_buttons() {
    const bool supported = rom_buildable();
    const bool playable =
        g.build_state.status == BuildStatus::Ready || g.build_state.status == BuildStatus::Outdated;
    EnableWindow(g.select, !g.building && !g.hashing && !g.downloading);
    EnableWindow(g.build, supported && !g.building && !g.hashing && !g.game_running && !g.downloading);
    EnableWindow(g.play, supported && playable && !g.building && !g.hashing && !g.game_running && !g.downloading);
    ShowWindow(g.cancel, g.building ? SW_SHOW : SW_HIDE);
    ShowWindow(g.build, g.building ? SW_HIDE : SW_SHOW);
    set_text(g.build, playable ? "REBUILD GAME" : "BUILD GAME");
}

void show_stages() {
    const auto& st = build_stages();
    for (std::size_t i = 0; i < st.size(); ++i) {
        static const char* marks[] = {"\xE2\x97\x8B  ", "\xE2\x96\xB6  ", "\xE2\x9C\x93  ", "\xE2\x9C\x97  "};
        set_text(g.stage_lines[i], std::string(marks[g.stage_state[i]]) + std::string(st[i].label));
    }
}

void show_rom() {
    std::string s;
    if (g.hashing) {
        s = "Reading " + path_utf8(g.rom_path.filename()) + " ...";
    } else if (!g.rom) {
        s = "No ROM selected.\r\n\r\nClick \"Select ROM\" or drop your own Nintendo DS ROM (.nds) onto this window.\r\n"
            "The ROM stays where it is; BISR only reads it.";
    } else if (!g.rom->error.empty()) {
        s = "File:          " + path_utf8(g.rom_path) + "\r\n\r\nCompatibility: INVALID ROM\r\n" + g.rom->error;
    } else {
        const auto& r = *g.rom;
        const std::string title = r.header ? r.header->title : "-";
        const std::string code = r.header ? r.header->game_code : "-";
        const bool bis = code.rfind("CLJ", 0) == 0;
        s += "File:          " + path_utf8(g.rom_path.filename()) + "\r\n";
        s += "Game:          " + (bis ? std::string("Mario & Luigi: Bowser's Inside Story") : title) +
             (r.header ? "  [" + title + "]" : "") + "\r\n";
        s += "Region:        " + (r.header ? rom::region_of(code) : std::string("-")) + "\r\n";
        s += "Revision:      " + (r.header ? std::to_string(r.header->rom_version) : std::string("-")) + "\r\n";
        s += "Game code:     " + code + "\r\n";
        s += "File size:     " + size_text(r.file_size) + "\r\n";
        s += "SHA-1:         " + r.sha1 + "\r\n";
        s += "SHA-256:\r\n  " + r.sha256 + "\r\n";
        if (r.header) {
            s += std::string("Secure area:   ") + rom::to_string(r.secure_area) + "\r\n";
            s += std::string("Padding:       ") + rom::to_string(r.padding) + "\r\n";
        }
        s += std::string("Compatibility: ") + rom::to_string(r.id.status) + "\r\n";
        s += "               " + r.id.reason + "\r\n";
        if (r.needs_arm7_bios()) {
            s += "               The secure area is encrypted: BUILD GAME asks for your own ARM7 BIOS dump.\r\n";
        }
        if (rom_buildable()) {
            s += std::string("Build:         ") + to_string(g.build_state.status) + " - " + g.build_state.detail;
        }
    }
    set_text(g.rom_info, s);
}

void set_status(const std::string& s) { set_text(g.status, s); }

void layout() {
    RECT r;
    GetClientRect(g.wnd, &r);
    const int w = r.right, m = px(16);
    MoveWindow(g.title, m, px(12), w - 2 * m, px(52), TRUE);
    MoveWindow(g.subtitle, m, px(62), w - 2 * m, px(24), TRUE);
    const int bw = px(170), bh = px(44), gap = px(14);
    const int bx = (w - 3 * bw - 2 * gap) / 2, by = px(98);
    MoveWindow(g.select, bx, by, bw, bh, TRUE);
    MoveWindow(g.build, bx + bw + gap, by, bw, bh, TRUE);
    MoveWindow(g.cancel, bx + bw + gap, by, bw, bh, TRUE);
    MoveWindow(g.play, bx + 2 * (bw + gap), by, bw, bh, TRUE);

    const int top = by + bh + px(16);
    const int bottom_h = px(36);
    const int box_h = r.bottom - top - bottom_h - px(20);
    const int left_w = (w - 3 * m) * 62 / 100, right_w = w - 3 * m - left_w;
    MoveWindow(g.rom_box, m, top, left_w, box_h, TRUE);
    MoveWindow(g.rom_info, m + px(10), top + px(22), left_w - px(20), box_h - px(30), TRUE);
    const int rx = 2 * m + left_w;
    MoveWindow(g.build_box, rx, top, right_w, box_h, TRUE);
    int y = top + px(24);
    for (HWND h : g.stage_lines) {
        MoveWindow(h, rx + px(12), y, right_w - px(24), px(22), TRUE);
        y += px(24);
    }
    MoveWindow(g.progress, rx + px(12), y + px(6), right_w - px(24), px(16), TRUE);
    MoveWindow(g.status, rx + px(12), y + px(28), right_w - px(24), top + box_h - (y + px(34)), TRUE);

    const int n = static_cast<int>(g.bottom.size());
    const int sw = (w - 2 * m - (n - 1) * px(8)) / n;
    for (int i = 0; i < n; ++i) {
        MoveWindow(g.bottom[static_cast<std::size_t>(i)], m + i * (sw + px(8)), r.bottom - bottom_h - px(8), sw,
                   bottom_h, TRUE);
    }
}

// ---------------------------------------------------------------- ROM

void select_rom(const fs::path& p) {
    if (g.building || g.hashing) return;
    g.rom_path = p;
    g.rom.reset();
    g.hashing = true;
    g.cancel_hash = false;
    show_rom();
    update_buttons();
    set_status("Identifying the ROM ...");
    HWND wnd = g.wnd;
    std::thread([wnd, p] {
        int last = -1;
        auto rep = std::make_unique<rom::RomReport>(rom::identify_rom_file(p, [&](std::uint64_t d, std::uint64_t t) {
            const int pct = t ? static_cast<int>(d * 100 / t) : 0;
            if (pct != last) {
                last = pct;
                PostMessageW(wnd, WM_APP_HASH_PROGRESS, static_cast<WPARAM>(pct), 0);
            }
            return !g.cancel_hash.load();
        }));
        PostMessageW(wnd, WM_APP_ROM, 0, reinterpret_cast<LPARAM>(rep.release()));
    }).detach();
}

void on_rom_identified(rom::RomReport* rep) {
    g.rom.reset(rep);
    g.bios_requested = false;
    g.hashing = false;
    SendMessageW(g.progress, PBM_SETPOS, 0, 0);
    write_text(g.paths.data / "last_rom.txt", path_utf8(g.rom_path));
    refresh_build_state(true);
    show_rom();
    update_buttons();
    switch (g.rom->id.status) {
    case rom::RomStatus::Supported:
        set_status(g.build_state.status == BuildStatus::Ready ? "Ready. Click PLAY."
                   : g.build_state.status == BuildStatus::Outdated
                       ? "Playable. Rebuilding with this BISR version is recommended."
                       : "Supported ROM. Click BUILD GAME (takes a few minutes, once).");
        break;
    case rom::RomStatus::AlternateDump:
        set_status(g.build_state.status == BuildStatus::Ready
                       ? "Ready. This dump's game code was verified during the build. Click PLAY."
                       : "Alternate dump of the supported version. BUILD GAME checks its game code first.");
        break;
    case rom::RomStatus::IdentifiedUnsupported:
        set_status("This ROM is recognised but cannot be built yet. See Compatibility.");
        break;
    default:
        set_status("This file cannot be used. Select your own Bowser's Inside Story ROM.");
    }
    g.stage_state.assign(build_stages().size(), g.build_state.status == BuildStatus::Ready ? 2 : 0);
    show_stages();
}

void pick_rom() {
    wchar_t file[MAX_PATH * 4] = L"";
    OPENFILENAMEW of{};
    of.lStructSize = sizeof of;
    of.hwndOwner = g.wnd;
    of.lpstrFilter = L"Nintendo DS ROM (*.nds)\0*.nds\0All files (*.*)\0*.*\0";
    of.lpstrFile = file;
    of.nMaxFile = static_cast<DWORD>(std::size(file));
    of.lpstrTitle = L"Select your Mario & Luigi: Bowser's Inside Story ROM";
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    if (GetOpenFileNameW(&of)) select_rom(fs::path(file));
}

// ---------------------------------------------------------------- processes

struct Pipe {
    HANDLE read{}, write{};
};

bool make_pipe(Pipe& p) {
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    if (!CreatePipe(&p.read, &p.write, &sa, 0)) return false;
    SetHandleInformation(p.read, HANDLE_FLAG_INHERIT, 0);
    return true;
}

// Starts a hidden console program with stdout+stderr going to `out`; returns the process.
HANDLE start_process(const fs::path& exe, const std::vector<std::string>& args, const fs::path& cwd, HANDLE out,
                     HANDLE job, const std::wstring& extra_env = {}) {
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = out;
    si.hStdError = out;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = command_line(exe, args);
    std::vector<wchar_t> env;
    if (!extra_env.empty()) {
        // current environment + extra "NAME=value\0" entries
        wchar_t* cur = GetEnvironmentStringsW();
        for (const wchar_t* e = cur; *e; e += wcslen(e) + 1) env.insert(env.end(), e, e + wcslen(e) + 1);
        FreeEnvironmentStringsW(cur);
        env.insert(env.end(), extra_env.begin(), extra_env.end());
        env.push_back(L'\0');
    }
    const DWORD flags = CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | (job ? CREATE_SUSPENDED : 0);
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, flags, env.empty() ? nullptr : env.data(),
                        cwd.c_str(), &si, &pi)) {
        return nullptr;
    }
    if (job) {
        AssignProcessToJobObject(job, pi.hProcess);
        ResumeThread(pi.hThread);
    }
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

std::string last_error_text() {
    wchar_t* buf = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
                   GetLastError(), 0, reinterpret_cast<wchar_t*>(&buf), 0, nullptr);
    std::string s = buf ? narrow(buf) : "unknown error";
    if (buf) LocalFree(buf);
    return s;
}

// ---------------------------------------------------------------- compiler download (BISR 0.2.6)

// Downloads the pinned w64devkit release from its official location, checks its SHA-256 and
// extracts it (it is a self-extracting 7-Zip archive: "-y -o<folder>") into
// <data>/toolchain/w64devkit-<version>. Nothing is used unless the hash matches. Blocking: run
// it on a worker thread. Returns an empty string on success, else what went wrong.
std::string fetch_devkit(const Paths& paths, const std::function<void(const std::string&)>& say) {
    std::error_code ec;
    const fs::path base = paths.data / "toolchain";
    const fs::path dir = devkit_download_dir(paths);
    const fs::path part = dir.string() + ".part";
    const fs::path archive = base / (std::string(kDevkit.file_name) + ".download");
    fs::create_directories(base, ec);
    say("Downloading the compiler (w64devkit " + std::string(kDevkit.version) + ", " +
        std::to_string(kDevkit.size / 1000000) + " MB) from " + std::string(kDevkit.url));
    fs::remove(archive, ec);
    const HRESULT hr = URLDownloadToFileW(nullptr, widen(kDevkit.url).c_str(), archive.c_str(), 0, nullptr);
    if (FAILED(hr)) {
        char code[16];
        std::snprintf(code, sizeof code, "0x%08lX", static_cast<unsigned long>(hr));
        return "The download failed (error " + std::string(code) + "). Check the internet connection.";
    }
    say("Checking the download (SHA-256)");
    std::string want(kDevkit.sha256);
    std::transform(want.begin(), want.end(), want.begin(), [](unsigned char c) { return char(std::toupper(c)); });
    const std::string got = file_sha256(archive);
    if (got != want) {
        fs::remove(archive, ec);
        return "The downloaded file is not the expected one (SHA-256 " + got + ", expected " + want +
               "). It was deleted and not used.";
    }
    say("Extracting the compiler");
    fs::remove_all(part, ec);
    fs::create_directories(part, ec);
    std::wstring cmd = L"\"" + archive.wstring() + L"\" -y -o\"" + part.wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(archive.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        return "Could not start the extraction: " + last_error_text();
    }
    CloseHandle(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    if (code != 0 || !fs::exists(part / "w64devkit" / "bin" / "gcc.exe", ec)) {
        fs::remove_all(part, ec);
        return "Extracting the compiler failed (exit code " + std::to_string(code) + ").";
    }
    fs::remove_all(dir, ec);
    fs::rename(part, dir, ec);
    if (ec) return "Could not move the compiler into place: " + ec.message();
    fs::remove(archive, ec);
    say("Compiler ready: " + path_utf8(dir / "w64devkit"));
    return {};
}

void start_build();

void offer_devkit_download() {
    const std::string text =
        "Building the game needs a C compiler. BISR uses w64devkit " + std::string(kDevkit.version) +
        " (GCC, binutils and Mingw-w64; free software, GPL and other licences), which is not included in "
        "BISR's zip.\n\nBISR can download it now from its official release on GitHub (" +
        std::to_string(kDevkit.size / 1000000) + " MB):\n" + std::string(kDevkit.url) +
        "\n\nThe file is checked against its known SHA-256 before it is used, and it is extracted to\n" +
        path_utf8(devkit_download_dir(g.paths)) + "\n\nDownload it now?";
    if (MessageBoxW(g.wnd, widen(text).c_str(), L"BISR - compiler needed", MB_YESNO | MB_ICONQUESTION) != IDYES) {
        set_status("The compiler is needed to build the game. See README: \"Building the game\".");
        return;
    }
    g.downloading = true;
    update_buttons();
    set_status("Downloading the compiler ...");
    HWND wnd = g.wnd;
    const Paths paths = g.paths;
    std::thread([wnd, paths] {
        auto say = [wnd](const std::string& m) { PostMessageW(wnd, WM_APP_STATUS, 0, reinterpret_cast<LPARAM>(new std::string(m))); };
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        auto* err = new std::string(fetch_devkit(paths, say));
        CoUninitialize();
        PostMessageW(wnd, WM_APP_DEVKIT_DONE, 0, reinterpret_cast<LPARAM>(err));
    }).detach();
}

void on_devkit_done(std::string* err) {
    g.downloading = false;
    update_buttons();
    if (!err->empty()) {
        log_line("compiler download: " + *err);
        set_status("Compiler download failed (see Log).");
        MessageBoxW(g.wnd, widen(*err + "\n\nYou can try again with BUILD GAME.").c_str(), L"BISR", MB_ICONERROR);
    } else {
        start_build();   // continue where the user left off
    }
    delete err;
}

// ---------------------------------------------------------------- build

void start_build() {
    if (!rom_buildable() || g.building) return;
    fs::path bios;
    if (g.rom->needs_arm7_bios() || g.bios_requested) {
        bios = utf8_path(read_text(g.paths.data / "arm7_bios.txt"));
        std::error_code bec;
        if (bios.empty() || fs::file_size(bios, bec) != 16384 || bec) {
            MessageBoxW(g.wnd,
                        L"This dump stores the ARM9 secure area encrypted, as on the cartridge. To read the game "
                        L"code, BISR needs the Nintendo DS ARM7 BIOS (biosnds7.rom, 16 KiB) dumped from your own "
                        L"console.\n\nBISR only reads the file; it never copies, ships or uploads it. Select it in "
                        L"the next window.",
                        L"BISR - ARM7 BIOS needed", MB_ICONINFORMATION);
            wchar_t file[MAX_PATH * 4] = L"";
            OPENFILENAMEW of{};
            of.lStructSize = sizeof of;
            of.hwndOwner = g.wnd;
            of.lpstrFilter = L"ARM7 BIOS (*.rom;*.bin)\0*.rom;*.bin\0All files (*.*)\0*.*\0";
            of.lpstrFile = file;
            of.nMaxFile = static_cast<DWORD>(std::size(file));
            of.lpstrTitle = L"Select your own Nintendo DS ARM7 BIOS (16 KiB)";
            of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
            if (!GetOpenFileNameW(&of)) return;
            bios = fs::path(file);
            if (fs::file_size(bios, bec) != 16384 || bec) {
                MessageBoxW(g.wnd, L"That file is not 16384 bytes, so it is not an ARM7 BIOS dump.", L"BISR",
                            MB_ICONERROR);
                return;
            }
            write_text(g.paths.data / "arm7_bios.txt", path_utf8(bios));
        }
    }
    const auto tools = check_toolchain(g.paths.install, false, devkit_dir(g.paths));
    if (!all_ok(tools) && only_downloads_missing(tools)) {   // BISR 0.2.6
        offer_devkit_download();
        return;
    }
    if (!all_ok(tools)) {
        std::string s = "BISR's build tools are incomplete:\n\n";
        for (const auto& t : tools) {
            if (!t.ok) s += "- " + t.name + ": " + t.detail + "\n";
        }
        s += "\nDownload the complete BISR-Windows-x64.zip again and extract all files.";
        MessageBoxW(g.wnd, widen(s).c_str(), L"BISR", MB_ICONERROR);
        return;
    }
    std::error_code ec;
    fs::create_directories(g.work, ec);
    fs::create_directories(g.paths.logs(), ec);
    const auto log_path = g.paths.logs() / ("build-" + stamp() + ".log");
    g.build_log.open(log_path, std::ios::binary);
    log_line("BISR " + std::string(kVersion) + " build started");
    log_line("ROM:      " + path_utf8(g.rom_path) + " (SHA-1 " + g.rom->sha1 + ")");
    log_line("Program:  " + path_utf8(g.paths.install));
    log_line("Output:   " + path_utf8(g.work));
    log_line("Log file: " + path_utf8(log_path));

    Pipe p;
    if (!make_pipe(p)) {
        set_status("Could not start the build: " + last_error_text());
        return;
    }
    g.job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(g.job, JobObjectExtendedLimitInformation, &li, sizeof li);

    const fs::path py = g.paths.install / "tools" / "python" / "python.exe";
    std::vector<std::string> args{"-I", path_utf8(g.paths.install / "recomp" / "setup_game.py"),
                                  "--rom", path_utf8(g.rom_path), "--root", path_utf8(g.paths.install),
                                  "--work", path_utf8(g.work), "--tag", std::string(kVersion),
                                  "--devkit", path_utf8(devkit_dir(g.paths))};   // BISR 0.2.6
    if (g.rom && g.rom->id.profile) {   // BISR 0.2.8: setup_game.py confirms the release from the header
        args.push_back("--region");
        args.push_back(std::string(g.rom->id.profile->id));
    }
    if (!bios.empty()) {
        args.push_back("--arm7-bios");
        args.push_back(path_utf8(bios));
    }
    std::wstring env = std::wstring(L"PYTHONUNBUFFERED=1") + L'\0' + L"PYTHONIOENCODING=utf-8" + L'\0';
    HANDLE proc = start_process(py, args, g.work, p.write, g.job, env);
    CloseHandle(p.write);
    if (!proc) {
        const std::string err = last_error_text();
        CloseHandle(p.read);
        CloseHandle(g.job);
        g.job = nullptr;
        log_line("error: could not start Python: " + err);
        set_status("Could not start the build: " + err);
        g.build_log.close();
        return;
    }
    g.building = true;
    g.last_error.clear();
    g.current_stage = -1;
    g.stage_state.assign(build_stages().size(), 0);
    show_stages();
    SendMessageW(g.progress, PBM_SETPOS, 0, 0);
    set_status("Building ...");
    update_buttons();

    HWND wnd = g.wnd;
    HANDLE rd = p.read;
    std::thread([wnd, rd, proc] {
        std::string buf;
        char chunk[4096];
        DWORD n = 0;
        while (ReadFile(rd, chunk, sizeof chunk, &n, nullptr) && n > 0) {
            buf.append(chunk, n);
            std::size_t pos;
            while ((pos = buf.find('\n')) != std::string::npos) {
                PostMessageW(wnd, WM_APP_LINE, 0, reinterpret_cast<LPARAM>(new std::string(buf.substr(0, pos))));
                buf.erase(0, pos + 1);
            }
        }
        if (!buf.empty()) PostMessageW(wnd, WM_APP_LINE, 0, reinterpret_cast<LPARAM>(new std::string(buf)));
        CloseHandle(rd);
        WaitForSingleObject(proc, INFINITE);
        DWORD code = 1;
        GetExitCodeProcess(proc, &code);
        CloseHandle(proc);
        PostMessageW(wnd, WM_APP_BUILD_DONE, code, 0);
    }).detach();
}

void on_build_line(const std::string& line) {
    log_line(line);
    const auto e = parse_setup_line(line);
    switch (e.kind) {
    case SetupEvent::Stage: {
        const int i = stage_index(e.stage);
        if (i < 0) break;
        for (int k = 0; k < i; ++k) g.stage_state[static_cast<std::size_t>(k)] = 2;
        g.stage_state[static_cast<std::size_t>(i)] = 1;
        g.current_stage = i;
        show_stages();
        break;
    }
    case SetupEvent::Progress:
        SendMessageW(g.progress, PBM_SETPOS, static_cast<WPARAM>(e.value * 1000), 0);
        set_status(e.text);
        break;
    case SetupEvent::Error:
        g.last_error = e.text;
        break;
    case SetupEvent::Text:
        if (!g.last_error.empty() && g.last_error.size() < 3000) g.last_error += "\n" + e.text;
        break;
    }
}

void on_build_done(DWORD code) {
    g.building = false;
    if (g.job) {
        CloseHandle(g.job);
        g.job = nullptr;
    }
    refresh_build_state(true);
    const bool ok = code == 0 && g.build_state.status == BuildStatus::Ready;
    if (ok) {
        for (auto& s : g.stage_state) s = 2;
        SendMessageW(g.progress, PBM_SETPOS, 1000, 0);
        set_status("Build finished. Click PLAY.");
        log_line("Build finished: " + path_utf8(g.build_state.exe));
    } else {
        if (g.current_stage >= 0) g.stage_state[static_cast<std::size_t>(g.current_stage)] = 3;
        if (code == 4) {
            // BISR: setup_game.py rejected the ARM7 BIOS; ask again next time
            std::error_code rec;
            fs::remove(g.paths.data / "arm7_bios.txt", rec);
            g.bios_requested = true;
        }
        std::string msg = code == 0xC000013A || code == 1223 ? std::string("Build cancelled.")
                          : g.last_error.empty() ? "Build failed (exit code " + std::to_string(code) + ")."
                                                 : "Build failed: " + g.last_error;
        if (code == 0 && g.build_state.status != BuildStatus::Ready) msg = "Build check failed: " + g.build_state.detail;
        log_line(msg);
        set_status(msg.substr(0, 600) + "\n\nFull details: Log.");
        if (code != 0xC000013A && code != 1223) ShowWindow(g.log_wnd, SW_SHOW);
    }
    g.build_log.close();
    show_stages();
    show_rom();
    update_buttons();
}

void cancel_build() {
    if (g.job) TerminateJobObject(g.job, 1223);   // ERROR_CANCELLED
}

// ---------------------------------------------------------------- play

void play() {
    refresh_build_state(true);
    if (g.build_state.status != BuildStatus::Ready && g.build_state.status != BuildStatus::Outdated) {
        show_rom();
        update_buttons();
        set_status(g.build_state.detail);
        return;
    }
    std::error_code ec;
    if (!fs::exists(g.rom_path, ec)) {
        // BISR: the game reads its data from the ROM while it runs
        set_status("The ROM file is no longer at " + path_utf8(g.rom_path) + ". Select it again.");
        return;
    }
    const auto save = g.paths.save_file(g.rom->id.profile->id);
    fs::create_directories(save.parent_path(), ec);
    const auto backup = backup_save(save, stamp());
    fs::create_directories(g.paths.logs(), ec);
    const auto log_path = g.paths.logs() / "game.log";
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE out = CreateFileW(log_path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, &sa,
                             g.game_running_since_reset ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    const auto args = play_command_args(g.build_state, g.rom_path, save, g.settings);
    // Soft reset in the game: it exits with 75 and BISR starts it again (see on_game_done).
    const std::wstring env = std::wstring(L"BISR_RESTART_EXIT=1") + L'\0';
    HANDLE proc = start_process(g.build_state.exe, args, g.build_state.exe.parent_path(), out, nullptr, env);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    if (!proc) {
        set_status("Could not start the game: " + last_error_text());
        return;
    }
    log_line("Game started: " + path_utf8(g.build_state.exe) + " (save " + path_utf8(save) +
             (backup.empty() ? "" : ", backup " + path_utf8(backup.filename())) + ")");
    g.game_running = true;
    update_buttons();
    set_status("The game is running. Its output goes to logs\\game.log.");
    HWND wnd = g.wnd;
    std::thread([wnd, proc] {
        WaitForSingleObject(proc, INFINITE);
        DWORD code = 0;
        GetExitCodeProcess(proc, &code);
        CloseHandle(proc);
        PostMessageW(wnd, WM_APP_GAME_DONE, code, 0);
    }).detach();
}

void on_game_done(DWORD code) {
    g.game_running = false;
    update_buttons();
    if (code == 75) {   // soft reset (L+R+Start+Select): save is written, start again
        log_line("Soft reset: starting the game again");
        g.game_running_since_reset = true;
        play();
        g.game_running_since_reset = false;
        return;
    }
    if (code == 0) {
        set_status("Game closed. Your progress is saved.");
    } else if (code == 2) {
        set_status("The game program did not accept its start options (exit code 2). Click REBUILD GAME; "
                   "if it happens again, please report logs\\game.log.");
    } else if (code == 3) {
        set_status("The game window could not be opened (exit code 3). See logs\\game.log.");
    } else if (code == 4) {
        set_status("The game could not read the ROM file (exit code 4). Select the ROM again and click PLAY.");
    } else {
        set_status("The game stopped with code " + std::to_string(code) +
                   ". Please report logs\\game.log (it contains no game data).");
    }
    log_line("Game ended with code " + std::to_string(code));
    if (code != 0) {
        // BISR: show the end of the game's own output, so the cause is visible without opening files
        const std::string text = read_text(g.paths.logs() / "game.log");
        std::size_t start = text.size();
        for (int lines = 0; start > 0 && lines < 15; --start) {
            if (text[start - 1] == '\n') ++lines;
        }
        if (!text.empty()) log_line("Last lines of logs\\game.log:\n" + text.substr(start));
    }
}

// ---------------------------------------------------------------- settings window

HWND g_settings{};
std::vector<HWND> g_settings_combos;
// BISR 0.2.4: one page per section (General / Display / Touchscreen / Accessibility);
// every row has a label, a combo box and a help text
std::vector<std::array<HWND, 3>> g_settings_rows;
std::vector<HWND> g_settings_pages;

void show_settings_page(std::size_t page) {
    const auto& schema = settings_schema();
    const auto& sections = settings_sections();
    for (std::size_t i = 0; i < schema.size() && i < g_settings_rows.size(); ++i) {
        const int cmd = schema[i].section == sections[page] ? SW_SHOW : SW_HIDE;
        for (HWND w : g_settings_rows[i]) ShowWindow(w, cmd);
    }
    for (std::size_t p = 0; p < g_settings_pages.size(); ++p) {
        SendMessageW(g_settings_pages[p], BM_SETCHECK, p == page ? BST_CHECKED : BST_UNCHECKED, 0);
    }
}

LRESULT CALLBACK settings_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND:
        if (LOWORD(wp) == ID_SETTINGS_OK) {
            const auto& schema = settings_schema();
            for (std::size_t i = 0; i < schema.size(); ++i) {
                const auto sel = SendMessageW(g_settings_combos[i], CB_GETCURSEL, 0, 0);
                if (sel >= 0 && static_cast<std::size_t>(sel) < schema[i].choices.size()) {
                    g.settings.set(schema[i].key, schema[i].choices[static_cast<std::size_t>(sel)].first);
                }
            }
            write_text(g.paths.settings_file(), g.settings.to_ini());
            DestroyWindow(h);
        } else if (LOWORD(wp) == ID_SETTINGS_CANCEL) {
            DestroyWindow(h);
        } else if (LOWORD(wp) >= ID_SETTINGS_PAGE && LOWORD(wp) < ID_SETTINGS_COMBO) {
            show_settings_page(static_cast<std::size_t>(LOWORD(wp) - ID_SETTINGS_PAGE));
        }
        return 0;
    case WM_CLOSE:
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        EnableWindow(g.wnd, TRUE);
        SetForegroundWindow(g.wnd);
        g_settings = nullptr;
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

void open_settings(std::size_t first_page = 0) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = settings_proc;
        wc.hInstance = g.inst;
        wc.lpszClassName = L"BISRSettings";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        RegisterClassW(&wc);
        registered = true;
    }
    const auto& schema = settings_schema();
    const auto& sections = settings_sections();
    std::size_t rows_max = 0;
    for (auto sec : sections) {
        std::size_t n = 0;
        for (const auto& st : schema) n += st.section == sec ? 1 : 0;
        rows_max = std::max(rows_max, n);
    }
    const int row = px(34), w = px(720), top = px(52);
    const int h = static_cast<int>(rows_max) * row + top + px(110);
    RECT pr;
    GetWindowRect(g.wnd, &pr);
    g_settings = CreateWindowExW(WS_EX_DLGMODALFRAME, L"BISRSettings", L"BISR - Settings",
                                 WS_POPUP | WS_CAPTION | WS_SYSMENU, pr.left + px(60), pr.top + px(60), w, h, g.wnd,
                                 nullptr, g.inst, nullptr);
    g_settings_combos.clear();
    g_settings_rows.clear();
    g_settings_pages.clear();
    for (std::size_t p = 0; p < sections.size(); ++p) {
        HWND b = make(L"BUTTON", widen(sections[p]).c_str(), BS_AUTORADIOBUTTON | BS_PUSHLIKE | WS_TABSTOP,
                      ID_SETTINGS_PAGE + static_cast<int>(p), g_settings);
        const int bw = (w - px(28)) / static_cast<int>(sections.size());   // BISR 0.2.6: 4 pages fit
        MoveWindow(b, px(14) + static_cast<int>(p) * bw, px(12), bw - px(8), px(30), TRUE);
        g_settings_pages.push_back(b);
    }
    std::vector<int> page_y(sections.size(), top);
    for (std::size_t i = 0; i < schema.size(); ++i) {
        std::size_t page = 0;
        for (std::size_t p = 0; p < sections.size(); ++p) {
            if (sections[p] == schema[i].section) page = p;
        }
        int& y = page_y[page];
        HWND l = make(L"STATIC", widen(schema[i].label).c_str(), SS_LEFT, -1, g_settings);
        MoveWindow(l, px(14), y + px(4), px(200), px(22), TRUE);
        HWND c = make(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL,
                      ID_SETTINGS_COMBO + static_cast<int>(i), g_settings);
        MoveWindow(c, px(220), y, px(140), px(200), TRUE);
        const std::string cur = g.settings.get(schema[i].key);
        for (std::size_t k = 0; k < schema[i].choices.size(); ++k) {
            SendMessageW(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(widen(schema[i].choices[k].second).c_str()));
            if (schema[i].choices[k].first == cur) SendMessageW(c, CB_SETCURSEL, k, 0);
        }
        HWND hint = make(L"STATIC", widen(schema[i].help).c_str(), SS_LEFT | SS_ENDELLIPSIS, -1, g_settings);
        MoveWindow(hint, px(372), y + px(4), w - px(390), px(22), TRUE);
        g_settings_combos.push_back(c);
        g_settings_rows.push_back({l, c, hint});
        y += row;
    }
    const int y = top + static_cast<int>(rows_max) * row;
    HWND note = make(L"STATIC",
                     L"Applies the next time you click PLAY. While playing: F8 FPS, F9 overlay, F10 swap screens, "
                     L"F11 fullscreen, F12 screenshot, Tab fast forward, R3 controller stylus.",
                     SS_LEFT, -1, g_settings);
    MoveWindow(note, px(14), y + px(4), w - px(28), px(40), TRUE);
    HWND ok = make(L"BUTTON", L"Save", BS_DEFPUSHBUTTON | WS_TABSTOP, ID_SETTINGS_OK, g_settings);
    HWND cancel = make(L"BUTTON", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, ID_SETTINGS_CANCEL, g_settings);
    RECT cr;
    GetClientRect(g_settings, &cr);
    MoveWindow(ok, cr.right - px(220), cr.bottom - px(42), px(100), px(30), TRUE);
    MoveWindow(cancel, cr.right - px(112), cr.bottom - px(42), px(100), px(30), TRUE);
    show_settings_page(first_page < sections.size() ? first_page : 0);
    EnableWindow(g.wnd, FALSE);
    ShowWindow(g_settings, SW_SHOW);
}

// ---------------------------------------------------------------- info boxes

void show_controls() {
    MessageBoxW(g.wnd,
                L"Keyboard\n"
                L"  W A S D / arrow keys\tD-pad\n"
                L"  K / J\t\t\tA / B\n"
                L"  I / U\t\t\tX / Y\n"
                L"  Q / E\t\t\tL / R\n"
                L"  Enter / Backspace\t\tStart / Select\n"
                L"  Left mouse button\t\tTouch screen (bottom screen)\n"
                L"  M (hold)\t\tMicrophone (blow)\n"
                L"  Tab\t\t\tFast forward\n"
                L"  F10\t\t\tSwap screens\n"
                L"  F11 / Esc\t\tFullscreen / Quit\n"
                L"  L + R + Start + Select\tSoft reset\n\n"
                L"Controller (Xbox, PlayStation and other SDL controllers, plug in any time)\n"
                L"  Face buttons\t\tA / B / X / Y by position like the DS (Settings: by label)\n"
                L"  D-pad / left stick\t\tD-pad\n"
                L"  LB, LT / RB, RT\t\tL / R\n"
                L"  Start / Back\t\tStart / Select\n"
                L"  L3\t\t\tMicrophone (blow)\n\n"
                L"Touch screen with a controller (no mouse needed)\n"
                L"  Right stick\t\tMoves the stylus cursor\n"
                L"  R3 (press right stick)\tStylus mode on/off. In stylus mode:\n"
                L"    Left stick\t\tMoves the cursor (D-pad still walks)\n"
                L"    A / LB / RT (hold)\tTouch, drag, draw\n"
                L"    X (hold)\t\tRapid tapping\n"
                L"    Y (hold)\t\tCircles around the cursor\n\n"
                L"  F8 / F9 / F12\t\tFPS display / second screen overlay / screenshot",
                L"BISR - Controls", MB_ICONINFORMATION);
}

void show_compat() {
    std::string s = "Compatibility list\n\n";
    for (const auto& p : rom::rom_profiles()) {
        s += std::string(p.region) + " (" + std::string(p.game_code) + ")";
        if (p.rom_version >= 0) s += ", revision " + std::to_string(p.rom_version);
        s += "\n  " + std::string(p.status) + "\n";
        if (!p.sha1.empty()) s += "  SHA-1 " + std::string(p.sha1) + "\n";
        s += "\n";
    }
    s += "Only an untrimmed dump of your own game card works. Other revisions or modified dumps are "
         "rejected because the recompiler profile describes one exact program.";
    MessageBoxW(g.wnd, widen(s).c_str(), L"BISR - Compatibility", MB_ICONINFORMATION);
}

void show_about() {
    std::string s = "BISR " + std::string(kVersion) +
                    "\nMario & Luigi: Bowser's Inside Story - Recompiled\n\n"
                    "Builds a native PC version of the game from your own ROM, on your PC. BISR contains no "
                    "game data and no game code.\n\n"
                    "Based on bis-recomp by DenisTRW (GPL-3.0). BISR is licensed under GPL-3.0-only. "
                    "Bundled tools: dsd, Ninja, w64devkit (GCC), SDL 3, Python - see the licenses folder.\n\n"
                    "Mario & Luigi: Bowser's Inside Story is a trademark of Nintendo. This project is not "
                    "affiliated with or endorsed by Nintendo.\n\n"
                    "Program folder: " + path_utf8(g.paths.install) + "\nData folder: " + path_utf8(g.paths.data) +
                    (g.paths.portable ? " (portable)" : "");
    MessageBoxW(g.wnd, widen(s).c_str(), L"About BISR", MB_ICONINFORMATION);
}

void open_saves() {
    const auto dir = g.paths.saves_for(g.rom && g.rom->id.profile ? g.rom->id.profile->id : "eur");
    std::error_code ec;
    fs::create_directories(dir, ec);
    ShellExecuteW(g.wnd, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// ---------------------------------------------------------------- main window

LRESULT CALLBACK main_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_SIZE:
        layout();
        return 0;
    case WM_GETMINMAXINFO: {
        auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
        mm->ptMinTrackSize = {px(760), px(560)};
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wp);
        if (reinterpret_cast<HWND>(lp) == g.title) SetTextColor(dc, RGB(200, 40, 48));
        SetBkColor(dc, GetSysColor(COLOR_BTNFACE));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_SELECT: pick_rom(); break;
        case ID_BUILD: start_build(); break;
        case ID_CANCEL: cancel_build(); break;
        case ID_PLAY: play(); break;
        case ID_SETTINGS: open_settings(); break;
        case ID_CONTROLS: show_controls(); break;
        case ID_COMPAT: show_compat(); break;
        case ID_SAVES: open_saves(); break;
        case ID_LOG: ShowWindow(g.log_wnd, SW_SHOW); SetForegroundWindow(g.log_wnd); break;
        case ID_ABOUT: show_about(); break;
        }
        return 0;
    case WM_DROPFILES: {
        HDROP drop = reinterpret_cast<HDROP>(wp);
        wchar_t file[MAX_PATH * 4];
        if (DragQueryFileW(drop, 0, file, static_cast<UINT>(std::size(file)))) select_rom(fs::path(file));
        DragFinish(drop);
        return 0;
    }
    case WM_APP_HASH_PROGRESS:
        SendMessageW(g.progress, PBM_SETPOS, wp * 10, 0);
        return 0;
    case WM_APP_ROM:
        on_rom_identified(reinterpret_cast<rom::RomReport*>(lp));
        return 0;
    case WM_APP_LINE: {
        std::unique_ptr<std::string> line(reinterpret_cast<std::string*>(lp));
        on_build_line(*line);
        return 0;
    }
    case WM_APP_BUILD_DONE:
        on_build_done(static_cast<DWORD>(wp));
        return 0;
    case WM_APP_DEVKIT_DONE:   // BISR 0.2.6
        on_devkit_done(reinterpret_cast<std::string*>(lp));
        return 0;
    case WM_APP_STATUS: {      // BISR 0.2.6
        auto* text = reinterpret_cast<std::string*>(lp);
        log_line(*text);
        set_status(*text);
        delete text;
        return 0;
    }
    case WM_APP_GAME_DONE:
        on_game_done(static_cast<DWORD>(wp));
        return 0;
    case WM_CLOSE:
        if (g.building && MessageBoxW(h, L"A build is running. Stop it and quit?", L"BISR",
                                      MB_YESNO | MB_ICONQUESTION) != IDYES) {
            return 0;
        }
        cancel_build();
        g.cancel_hash = true;
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

fs::path exe_dir() {
    std::wstring buf(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    buf.resize(n);
    return fs::path(buf).parent_path();
}

std::optional<fs::path> local_app_data() {
    PWSTR p = nullptr;
    std::optional<fs::path> r;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) r = fs::path(p);
    CoTaskMemFree(p);
    return r;
}

// "BISR.exe --selftest": checks the package without a window (used by CI). Exit 0 = complete.
int selftest(const Paths& paths, bool hashes) {
    const auto checks = check_toolchain(paths.install, hashes, devkit_dir(paths));
    std::string out = "BISR " + std::string(kVersion) + " self-test\n";
    for (const auto& c : checks) out += std::string(c.ok ? "ok   " : "FAIL ") + c.name + ": " + c.detail + "\n";
    AttachConsole(ATTACH_PARENT_PROCESS);
    HANDLE so = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD written = 0;
    if (so && so != INVALID_HANDLE_VALUE) WriteFile(so, out.data(), static_cast<DWORD>(out.size()), &written, nullptr);
    write_text(paths.install / "selftest.txt", out);
    // BISR 0.2.6: a package without the compiler is complete; it is downloaded on the first build
    return all_ok(checks) || only_downloads_missing(checks) ? 0 : 1;
}

// BISR 0.2.6: "BISR.exe --fetch-toolchain": downloads, checks and extracts the compiler without a
// window (the same code path as BUILD GAME; used by CI). Output also in toolchain.txt. Exit 0 = ok.
int fetch_toolchain_cli(const Paths& paths) {
    std::string out;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const std::string err = fetch_devkit(paths, [&](const std::string& m) { out += m + "\n"; });
    CoUninitialize();
    if (!err.empty()) out += "FAILED: " + err + "\n";
    AttachConsole(ATTACH_PARENT_PROCESS);
    HANDLE so = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD written = 0;
    if (so && so != INVALID_HANDLE_VALUE) WriteFile(so, out.data(), static_cast<DWORD>(out.size()), &written, nullptr);
    std::error_code ec;
    fs::create_directories(paths.data, ec);
    write_text(paths.data / "toolchain.txt", out);
    return err.empty() ? 0 : 1;
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    g.inst = inst;
    g.paths = resolve_paths(exe_dir(), local_app_data());

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::optional<fs::path> initial_rom;
    int settings_page = -1;   // BISR 0.2.6: "--settings-page N" opens the settings window (CI screenshots)
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        if (a == L"--selftest") return selftest(g.paths, false);
        if (a == L"--selftest-full") return selftest(g.paths, true);
        if (a == L"--fetch-toolchain") return fetch_toolchain_cli(g.paths);
        if (a == L"--settings-page" && i + 1 < argc) { settings_page = _wtoi(argv[++i]); continue; }
        initial_rom = fs::path(a);
    }
    LocalFree(argv);

    SetProcessDPIAware();
    HDC screen = GetDC(nullptr);
    g.dpi = GetDeviceCaps(screen, LOGPIXELSY);
    ReleaseDC(nullptr, screen);
    INITCOMMONCONTROLSEX icc{sizeof icc, ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    g.font = make_font(10, FW_NORMAL);
    g.font_bold = make_font(10, FW_SEMIBOLD);
    g.font_title = make_font(30, FW_BOLD);
    g.font_sub = make_font(12, FW_SEMIBOLD);
    g.font_mono = make_font(9, FW_NORMAL, L"Consolas");

    std::error_code ec;
    fs::create_directories(g.paths.data, ec);
    g.settings = Settings::from_ini(read_text(g.paths.settings_file()));

    WNDCLASSW wc{};
    wc.lpfnWndProc = main_proc;
    wc.hInstance = inst;
    wc.lpszClassName = L"BISRMain";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.hIcon = LoadIconW(inst, L"APPICON");
    RegisterClassW(&wc);
    g.wnd = CreateWindowExW(WS_EX_ACCEPTFILES, L"BISRMain", L"BISR - Bowser's Inside Story Recompiled",
                            WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, px(940), px(660), nullptr, nullptr,
                            inst, nullptr);

    g.title = make(L"STATIC", L"BISR", SS_CENTER, -1);
    SendMessageW(g.title, WM_SETFONT, reinterpret_cast<WPARAM>(g.font_title), TRUE);
    g.subtitle = make(L"STATIC", L"BOWSER'S INSIDE STORY  \x2022  RECOMPILED", SS_CENTER, -1);
    SendMessageW(g.subtitle, WM_SETFONT, reinterpret_cast<WPARAM>(g.font_sub), TRUE);
    g.select = make(L"BUTTON", L"SELECT ROM", BS_PUSHBUTTON | WS_TABSTOP, ID_SELECT);
    g.build = make(L"BUTTON", L"BUILD GAME", BS_PUSHBUTTON | WS_TABSTOP, ID_BUILD);
    g.cancel = make(L"BUTTON", L"CANCEL BUILD", BS_PUSHBUTTON | WS_TABSTOP, ID_CANCEL);
    g.play = make(L"BUTTON", L"PLAY", BS_DEFPUSHBUTTON | WS_TABSTOP, ID_PLAY);
    for (HWND b : {g.select, g.build, g.cancel, g.play}) {
        SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(g.font_sub), TRUE);
    }
    g.rom_box = make(L"BUTTON", L"Your ROM", BS_GROUPBOX, -1);
    g.rom_info = make(L"EDIT", L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, -1);
    SendMessageW(g.rom_info, WM_SETFONT, reinterpret_cast<WPARAM>(g.font_mono), TRUE);
    g.build_box = make(L"BUTTON", L"Build", BS_GROUPBOX, -1);
    for (std::size_t i = 0; i < build_stages().size(); ++i) g.stage_lines.push_back(make(L"STATIC", L"", SS_LEFT, -1));
    g.progress = make(PROGRESS_CLASSW, L"", 0, -1);
    SendMessageW(g.progress, PBM_SETRANGE32, 0, 1000);
    g.status = make(L"STATIC", L"", SS_LEFT, -1);
    const std::pair<const wchar_t*, int> bottom[] = {
        {L"Settings", ID_SETTINGS}, {L"Controls", ID_CONTROLS}, {L"Compatibility", ID_COMPAT},
        {L"Save folder", ID_SAVES}, {L"Log", ID_LOG},           {L"About", ID_ABOUT}};
    for (const auto& [text, id] : bottom) g.bottom.push_back(make(L"BUTTON", text, BS_PUSHBUTTON | WS_TABSTOP, id));

    create_log_window();
    log_line("BISR " + std::string(kVersion));
    log_line("Program folder: " + path_utf8(g.paths.install));
    log_line("Data folder:    " + path_utf8(g.paths.data) + (g.paths.portable ? " (portable)" : ""));
    for (const auto& c : check_toolchain(g.paths.install, false, devkit_dir(g.paths))) {
        log_line(std::string(c.ok ? "  ok   " : c.download ? "  LATER " : "  MISSING ") + c.name + ": " + c.detail);
    }

    g.stage_state.assign(build_stages().size(), 0);
    show_stages();
    layout();
    show_rom();
    update_buttons();
    const auto startup_tools = check_toolchain(g.paths.install, false, devkit_dir(g.paths));
    if (!all_ok(startup_tools) && !only_downloads_missing(startup_tools)) {
        set_status("Some build tools are missing (see Log). Extract the complete BISR zip.");
    } else {
        set_status("Select your ROM to begin.");
    }
    {   // BISR 0.2.6: keep the window inside the work area (the default position could put
        // the bottom button row behind the taskbar on 768-pixel-high screens)
        RECT wa{}, wr{};
        MONITORINFO mi{};
        mi.cbSize = sizeof mi;
        if (GetMonitorInfoW(MonitorFromWindow(g.wnd, MONITOR_DEFAULTTOPRIMARY), &mi) && GetWindowRect(g.wnd, &wr)) {
            wa = mi.rcWork;
            const int w = std::min<int>(wr.right - wr.left, wa.right - wa.left);
            const int h = std::min<int>(wr.bottom - wr.top, wa.bottom - wa.top);
            const int x = std::clamp<int>(wr.left, wa.left, wa.right - w);
            const int y = std::clamp<int>(wr.top, wa.top, wa.bottom - h);
            if (x != wr.left || y != wr.top || w != wr.right - wr.left || h != wr.bottom - wr.top)
                SetWindowPos(g.wnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    ShowWindow(g.wnd, show);
    UpdateWindow(g.wnd);

    if (!initial_rom) {
        const auto last = read_text(g.paths.data / "last_rom.txt");
        if (!last.empty() && fs::exists(utf8_path(last), ec)) initial_rom = utf8_path(last);
    }
    if (initial_rom) select_rom(*initial_rom);
    if (settings_page >= 0) open_settings(static_cast<std::size_t>(settings_page));

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (g_settings && IsDialogMessageW(g_settings, &msg)) continue;
        if (IsDialogMessageW(g.wnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CoUninitialize();
    return 0;
}
