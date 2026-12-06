// BISR.exe - the Windows launcher.
//
// Lets the player pick their own ROM, identifies it, builds the native game from it locally
// (recomp/setup_game.py with the bundled Python, dsd, Ninja, GCC and SDL3) and starts it.
// All decisions live in bisr/launcher/core.h; this file is only the window and the processes.
//
// BISR 0.2.8: redesigned window. A navy sidebar with BISR's own logo (drawn from the vector
// strokes in brand_geometry.h, no image files) and eight pages: Home, Game / ROM, Display,
// Touchscreen, Controller, Sound, Advanced, About. Per-monitor DPI aware; the page area
// scrolls on small screens. No game artwork or Nintendo logo is shown anywhere.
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
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "bisr/launcher/core.h"
#include "bisr/rom/profiles.h"
#include "brand_geometry.h"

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

// BISR 0.3.2: an environment variable as UTF-8 ("" if not set)
std::string env_utf8(const wchar_t* name) {
    wchar_t buf[1024];
    const DWORD n = GetEnvironmentVariableW(name, buf, 1024);
    return n > 0 && n < 1024 ? narrow(std::wstring_view(buf, n)) : std::string();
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

// ---------------------------------------------------------------- theme (BISR 0.2.8)

constexpr COLORREF rgb(unsigned v) { return RGB((v >> 16) & 255u, (v >> 8) & 255u, v & 255u); }
const COLORREF kNavy = rgb(brand::kNavy), kNavy2 = rgb(brand::kNavy2), kCream = rgb(brand::kCream);
const COLORREF kGold = rgb(brand::kGold), kRed = rgb(brand::kRed), kGreen = rgb(brand::kGreen);
const COLORREF kBg = rgb(0xF4F0E7), kCard = rgb(0xFFFFFF), kLine = rgb(0xE2D9C7), kTrack = rgb(0xEBE5D8);
const COLORREF kInk = rgb(0x1B2233), kMuted = rgb(0x5B6372), kSideMuted = rgb(0xB4BBC8);
const COLORREF kDisabledFill = rgb(0xD9D4C9), kDisabledInk = rgb(0x8A8F99);

COLORREF darker(COLORREF c, int pct) {
    auto f = [&](int v) { return static_cast<BYTE>(v * (100 - pct) / 100); };
    return RGB(f(GetRValue(c)), f(GetGValue(c)), f(GetBValue(c)));
}

struct ChipColors {
    COLORREF fill, ink;
};
ChipColors chip_colors(ChipTone t) {
    switch (t) {
    case ChipTone::Good: return {rgb(0xE1F2E6), rgb(0x1C6B3A)};
    case ChipTone::Warn: return {rgb(0xFBEFD2), rgb(0x7A5300)};
    case ChipTone::Bad: return {rgb(0xFAE1E0), rgb(0x9B2224)};
    case ChipTone::Info: break;
    }
    return {rgb(0xE3E8F1), rgb(0x2B3A5C)};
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
    ID_SELECT = 100, ID_BUILD, ID_PLAY, ID_CANCEL, ID_LOG, ID_SELECT2, ID_SAVES, ID_DATA, ID_LOGS, ID_PROGRAM,
    ID_LICENSES, ID_WEBSITE, ID_TOOLS, ID_EXPORT,   // BISR 0.3.2: ID_EXPORT (diagnostic report)
    ID_SETTINGS_COMBO = 400,
    ID_LOG_FOLDER = 500,
    ID_NAV = 600,
};
constexpr UINT_PTR kTimerElapsed = 1;

enum Page : int { P_HOME, P_ROM, P_DISPLAY, P_TOUCH, P_CONTROLLER, P_SOUND, P_ADVANCED, P_ABOUT, P_COUNT };
constexpr std::array<const char*, P_COUNT> kNavLabels{"Home", "Game / ROM", "Display", "Touchscreen",
                                                      "Controller", "Sound", "Advanced", "About"};
constexpr std::array<const char*, P_COUNT> kPageTitles{"Home", "Game / ROM", "Display", "Touchscreen",
                                                       "Controller", "Sound", "Advanced settings", "About BISR"};
constexpr std::array<const char*, P_COUNT> kPageArgs{"home", "rom", "display", "touchscreen",
                                                     "controller", "sound", "advanced", "about"};
// settings section shown on a page (settings_sections() order), or none
std::string_view section_of(int page) {
    switch (page) {
    case P_DISPLAY: return "Display";
    case P_TOUCH: return "Touchscreen";
    case P_CONTROLLER: return "Controller";
    case P_SOUND: return "Sound";
    case P_ADVANCED: return "Advanced";
    default: return {};
    }
}

enum FontId { F_BODY, F_BOLD, F_SMALL, F_CHIP, F_H1, F_H2, F_BUTTON, F_BIG, F_MONO, F_NAV, F_NAV_SEL, F_COUNT };
enum ButtonKind { B_NAV, B_PRIMARY, B_SECONDARY, B_OUTLINE, B_DANGER };

struct Ctl {
    int page = -1;               // -1: sidebar (main window)
    FontId font = F_BODY;
    COLORREF ink = kInk;
    int button = -1;             // ButtonKind for owner-drawn buttons
    COLORREF bg = kCard;         // what is behind the control
};

struct App {
    HINSTANCE inst{};
    HWND wnd{}, page_wnd{};
    std::array<HWND, P_COUNT> nav{};
    std::map<HWND, Ctl> ctls;
    std::array<HFONT, F_COUNT> fonts{};
    HBRUSH card_brush{}, bg_brush{};
    int dpi = 96;
    int page = P_HOME;
    int scroll = 0, content_h = 0;

    // home
    HWND home_headline{}, home_rom{}, home_next{}, play{}, build{}, select{};
    HWND build_title{}, build_op{}, build_time{}, cancel{}, show_log{};
    // game / rom
    HWND rom_title{}, rom_info{}, select2{}, saves{}, compat_title{}, compat{};
    // settings pages
    std::vector<std::array<HWND, 3>> setting_rows;   // label, combo, help (schema order)
    std::array<HWND, P_COUNT> page_note{};
    HWND controls_title{}, controls_text{}, folders_title{};
    std::vector<HWND> folder_buttons;
    std::string cli_log_level;   // BISR 0.3.2: BISR.exe --log-level X (for every game start)
    // about
    HWND about_version{}, about_text{}, about_paths{};
    std::vector<HWND> about_buttons;

    // painted parts (page coordinates, already scrolled)
    std::vector<RECT> cards;
    RECT title_rect{}, chips_rect{}, stages_rect{}, progress_rect{}, wordmark_rect{};
    std::vector<RECT> chip_rects, stage_rects;
    HomeState home;
    int progress = 0;            // 0..1000, from setup_game.py's own progress lines (no estimates)
    bool progress_visible = false;

    HWND log_wnd{}, log_edit{};

    Paths paths;
    Settings settings;
    fs::path rom_path;
    std::unique_ptr<rom::RomReport> rom;
    BuildCheck build_state;
    fs::path work;

    bool hashing = false, building = false, game_running = false;
    bool downloading = false;   // BISR 0.2.6: compiler download running
    bool last_build_failed = false;   // BISR 0.2.8: shown as "Build failed"
    bool game_running_since_reset = false;   // append to game.log after a soft reset
    fs::path play_save;                       // BISR 0.2.9: save file of the running game
    SaveSnapshot save_before;                 // ... and how it looked before PLAY
    bool bios_requested = false;   // BISR: setup_game.py asked for an ARM7 BIOS (exit 4)
    HANDLE job{};
    std::ofstream build_log;
    int current_stage = -1;
    std::vector<int> stage_state;   // 0 waiting, 1 running, 2 done, 3 failed
    std::string last_error;
    std::chrono::steady_clock::time_point build_started;
    std::atomic<bool> cancel_hash{false};
};

App g;

int px(int v) { return MulDiv(v, g.dpi, 96); }
double pxd(double v) { return v * g.dpi / 96.0; }

void create_fonts() {
    for (HFONT& f : g.fonts) {
        if (f) DeleteObject(f);
        f = nullptr;
    }
    auto mk = [](int pt10, int weight, const wchar_t* face = L"Segoe UI") {
        return CreateFontW(-MulDiv(pt10, g.dpi, 720), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
    };
    g.fonts[F_BODY] = mk(100, FW_NORMAL);
    g.fonts[F_BOLD] = mk(100, FW_SEMIBOLD);
    g.fonts[F_SMALL] = mk(90, FW_NORMAL);
    g.fonts[F_CHIP] = mk(90, FW_SEMIBOLD);
    g.fonts[F_H1] = mk(200, FW_SEMIBOLD);
    g.fonts[F_H2] = mk(135, FW_SEMIBOLD);
    g.fonts[F_BUTTON] = mk(105, FW_BOLD);
    g.fonts[F_BIG] = mk(150, FW_BOLD);
    g.fonts[F_MONO] = mk(90, FW_NORMAL, L"Consolas");
    g.fonts[F_NAV] = mk(105, FW_NORMAL);
    g.fonts[F_NAV_SEL] = mk(105, FW_SEMIBOLD);
}

void set_text(HWND h, const std::string& s) {
    if (!h) return;
    const std::wstring w = widen(s);
    wchar_t cur[4096];
    if (GetWindowTextW(h, cur, static_cast<int>(std::size(cur))) && w == cur) return;   // avoid flicker
    SetWindowTextW(h, w.c_str());
}

// A child control of the sidebar (page -1) or of the page area; remembers font and colours.
HWND add(int page, const wchar_t* cls, const std::string& text, DWORD style, int id, FontId font,
         COLORREF ink = kInk, int button = -1) {
    HWND parent = page < 0 ? g.wnd : g.page_wnd;
    HWND h = CreateWindowExW(0, cls, widen(text).c_str(), WS_CHILD | style, 0, 0, 10, 10, parent,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g.inst, nullptr);
    SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(g.fonts[font]), FALSE);
    Ctl c;
    c.page = page;
    c.font = font;
    c.ink = ink;
    c.button = button;
    c.bg = page < 0 ? kNavy : kCard;
    g.ctls[h] = c;
    return h;
}

HWND add_button(int page, const std::string& text, int id, ButtonKind kind, FontId font = F_BUTTON) {
    return add(page, L"BUTTON", text, BS_OWNERDRAW | WS_TABSTOP, id, font, kInk, kind);
}

HWND add_label(int page, const std::string& text, FontId font, COLORREF ink = kInk) {
    return add(page, L"STATIC", text, SS_LEFT | SS_NOPREFIX, -1, font, ink);
}

void refresh_fonts() {
    for (auto& [h, c] : g.ctls) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(g.fonts[c.font]), FALSE);
    SendMessageW(g.log_edit, WM_SETFONT, reinterpret_cast<WPARAM>(g.fonts[F_MONO]), TRUE);
}

UINT window_dpi(HWND h) {
    using Fn = UINT(WINAPI*)(HWND);
    static const Fn fn = reinterpret_cast<Fn>(reinterpret_cast<void (*)()>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow")));
    if (fn && h) return fn(h);
    HDC dc = GetDC(nullptr);
    const int d = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(nullptr, dc);
    return static_cast<UINT>(d);
}

// ---------------------------------------------------------------- drawing (BISR 0.2.8)

// Paints with `paint(dc, k)` at k-times resolution into a bitmap filled with `bg`, then scales
// it down onto `dc` at `r`: antialiased shapes with plain GDI. Used for small elements only.
void ssaa(HDC dc, const RECT& r, COLORREF bg, const std::function<void(HDC, int)>& paint) {
    constexpr int k = 4;
    const int w = r.right - r.left, h = r.bottom - r.top;
    if (w <= 0 || h <= 0) return;
    HDC m = CreateCompatibleDC(dc);
    HBITMAP b = CreateCompatibleBitmap(dc, w * k, h * k);
    HGDIOBJ old = SelectObject(m, b);
    RECT all{0, 0, w * k, h * k};
    HBRUSH br = CreateSolidBrush(bg);
    FillRect(m, &all, br);
    DeleteObject(br);
    paint(m, k);
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, nullptr);
    StretchBlt(dc, r.left, r.top, w, h, m, 0, 0, w * k, h * k, SRCCOPY);
    SelectObject(m, old);
    DeleteObject(b);
    DeleteDC(m);
}

void round_rect(HDC dc, int x, int y, int w, int h, int radius, COLORREF fill, COLORREF line = CLR_INVALID,
                int line_w = 1) {
    HBRUSH b = fill == CLR_INVALID ? static_cast<HBRUSH>(GetStockObject(NULL_BRUSH)) : CreateSolidBrush(fill);
    HPEN p = line == CLR_INVALID ? static_cast<HPEN>(GetStockObject(NULL_PEN)) : CreatePen(PS_INSIDEFRAME, line_w, line);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    RoundRect(dc, x, y, x + w + (line == CLR_INVALID ? 1 : 0), y + h + (line == CLR_INVALID ? 1 : 0), 2 * radius,
              2 * radius);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    if (fill != CLR_INVALID) DeleteObject(b);
    if (line != CLR_INVALID) DeleteObject(p);
}

const brand::Glyph* glyph(char c) {
    for (const auto& gl : brand::kGlyphs)
        if (gl.ch == c) return &gl;
    return nullptr;
}

// Adds the figures of a glyph to the current path; figure -1 = all.
void glyph_path(HDC dc, const brand::Glyph& gl, double ox, double oy, double s, int figure) {
    int fig = -1;
    for (int i = 0; i < gl.count; ++i) {
        const auto& sg = gl.segs[i];
        if (sg.op == 'M') ++fig;
        if (figure >= 0 && fig != figure) continue;
        auto pt = [&](int k) { return POINT{std::lround(ox + sg.x[k] * s), std::lround(oy + sg.y[k] * s)}; };
        if (sg.op == 'M') {
            const POINT p = pt(0);
            MoveToEx(dc, p.x, p.y, nullptr);
        } else if (sg.op == 'L') {
            const POINT p = pt(0);
            LineTo(dc, p.x, p.y);
        } else if (sg.op == 'C') {
            const POINT pts[3] = {pt(0), pt(1), pt(2)};
            PolyBezierTo(dc, pts, 3);
        } else if (sg.op == 'Z') {
            CloseFigure(dc);
        }
    }
}

void stroke_current_path(HDC dc, double width, COLORREF c, bool square_ends = false) {
    LOGBRUSH lb{BS_SOLID, c, 0};
    HPEN pen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | (square_ends ? PS_ENDCAP_SQUARE : PS_ENDCAP_ROUND) | PS_JOIN_ROUND,
                            static_cast<DWORD>(std::max(1L, std::lround(width))), &lb, 0, nullptr);
    HGDIOBJ old = SelectObject(dc, pen);
    StrokePath(dc);
    SelectObject(dc, old);
    DeleteObject(pen);
}

// BISR's monoline lettering (same rules as scripts/branding/make_branding.py text_group)
double brand_text_width(std::string_view t, double cap, double weight, double tracking) {
    const double s = cap / 100.0, sw = weight / s;
    double pen = 0;
    for (std::size_t i = 0; i < t.size(); ++i) {
        const auto* gl = glyph(t[i]);
        if (!gl) continue;
        pen += gl->advance;
        if (i + 1 < t.size()) pen += sw + tracking / s;
    }
    return pen * s + weight;
}

void draw_brand_text(HDC dc, std::string_view t, double x, double y, double cap, double weight, double tracking,
                     COLORREF c) {
    const double s = cap / 100.0, sw = weight / s;
    double pen = 0;
    BeginPath(dc);
    for (std::size_t i = 0; i < t.size(); ++i) {
        const auto* gl = glyph(t[i]);
        if (!gl) continue;
        glyph_path(dc, *gl, x + weight / 2 + pen * s, y + weight / 2, s, -1);
        pen += gl->advance;
        if (i + 1 < t.size()) pen += sw + tracking / s;
    }
    EndPath(dc);
    stroke_current_path(dc, weight, c);
}

// The mark: B with a red upper and a green lower bowl (make_branding.py monogram)
void draw_monogram(HDC dc, double x, double y, double size, double ratio) {
    const double cap = size * 0.62, w = cap * ratio, s = cap / 100.0;
    const auto* b = glyph('B');
    if (!b) return;
    const double gw = b->advance * s + w;
    const double ox = x + (size - gw) / 2 + w / 2, oy = y + (size - cap - w) / 2 + w / 2;
    const struct {
        int figure;
        COLORREF c;
        bool square;
    } parts[] = {{2, kGreen, false}, {1, kRed, false}, {0, kCream, true}};
    for (const auto& p : parts) {
        BeginPath(dc);
        glyph_path(dc, *b, ox, oy, s, p.figure);
        EndPath(dc);
        stroke_current_path(dc, w, p.c, p.square);
    }
}

void draw_mark(HDC dc, double x, double y, double size, COLORREF plate, bool ring) {
    const int r = static_cast<int>(size * 0.22);
    round_rect(dc, static_cast<int>(x), static_cast<int>(y), static_cast<int>(size), static_cast<int>(size), r, plate);
    if (ring) {
        const double in = size * 0.055;
        round_rect(dc, static_cast<int>(x + in), static_cast<int>(y + in), static_cast<int>(size - 2 * in),
                   static_cast<int>(size - 2 * in), static_cast<int>(r - in), CLR_INVALID, kGold,
                   std::max(1, static_cast<int>(size * 0.03)));
    }
    draw_monogram(dc, x, y, size, ring ? 0.19 : 0.25);
}

void draw_text(HDC dc, const std::string& s, RECT r, FontId f, COLORREF ink, UINT flags) {
    HGDIOBJ old = SelectObject(dc, g.fonts[f]);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, ink);
    const std::wstring w = widen(s);
    DrawTextW(dc, w.c_str(), static_cast<int>(w.size()), &r, flags | DT_NOPREFIX);
    SelectObject(dc, old);
}

SIZE text_size(const std::string& s, FontId f) {
    HDC dc = GetDC(g.wnd);
    HGDIOBJ old = SelectObject(dc, g.fonts[f]);
    const std::wstring w = widen(s);
    SIZE sz{};
    GetTextExtentPoint32W(dc, w.c_str(), static_cast<int>(w.size()), &sz);
    SelectObject(dc, old);
    ReleaseDC(g.wnd, dc);
    return sz;
}

// Height a wrapped text control needs at `width`.
int text_height(HWND h, int width) {
    const int n = GetWindowTextLengthW(h);
    std::wstring w(static_cast<std::size_t>(n) + 1, L'\0');
    GetWindowTextW(h, w.data(), n + 1);
    w.resize(static_cast<std::size_t>(n));
    if (w.empty()) return 0;
    HDC dc = GetDC(h);
    HGDIOBJ old = SelectObject(dc, g.fonts[g.ctls[h].font]);
    RECT r{0, 0, width, 0};
    DrawTextW(dc, w.c_str(), -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX | DT_EXPANDTABS);
    SelectObject(dc, old);
    ReleaseDC(h, dc);
    return r.bottom;
}

void draw_button(const DRAWITEMSTRUCT* d) {
    const auto it = g.ctls.find(d->hwndItem);
    if (it == g.ctls.end()) return;
    const Ctl& c = it->second;
    const RECT r = d->rcItem;
    const bool disabled = (d->itemState & ODS_DISABLED) != 0, down = (d->itemState & ODS_SELECTED) != 0;
    const bool focus = (d->itemState & ODS_FOCUS) != 0 && (d->itemState & ODS_NOFOCUSRECT) == 0;
    wchar_t text[256];
    GetWindowTextW(d->hwndItem, text, static_cast<int>(std::size(text)));
    const int id = GetDlgCtrlID(d->hwndItem);
    const bool selected = c.button == B_NAV && id - ID_NAV == g.page;

    COLORREF fill = CLR_INVALID, line = CLR_INVALID, ink = kInk;
    switch (c.button) {
    case B_NAV:
        fill = selected ? kNavy2 : (down ? darker(kNavy2, 10) : CLR_INVALID);
        ink = selected ? kCream : kSideMuted;
        break;
    case B_PRIMARY: fill = disabled ? kDisabledFill : down ? darker(kGreen, 18) : kGreen; ink = disabled ? kDisabledInk : RGB(255, 255, 255); break;
    case B_SECONDARY: fill = disabled ? kDisabledFill : down ? darker(kNavy, 25) : kNavy; ink = disabled ? kDisabledInk : kCream; break;
    case B_OUTLINE: fill = down ? kTrack : kCard; line = disabled ? kLine : kNavy; ink = disabled ? kDisabledInk : kNavy; break;
    case B_DANGER: fill = down ? rgb(0xFAE1E0) : kCard; line = disabled ? kLine : kRed; ink = disabled ? kDisabledInk : kRed; break;
    default: break;
    }
    const int w = r.right - r.left, h = r.bottom - r.top;
    ssaa(d->hDC, r, c.bg, [&](HDC m, int k) {
        const int rad = (c.button == B_NAV ? px(8) : px(10)) * k;
        if (fill != CLR_INVALID || line != CLR_INVALID)
            round_rect(m, 0, 0, w * k, h * k, rad, fill, line, line == CLR_INVALID ? 1 : std::max(1, px(2)) * k);
        if (selected) round_rect(m, 0, h * k / 4, px(4) * k, h * k / 2, px(2) * k, kGold);
        if (focus) round_rect(m, px(2) * k, px(2) * k, (w - px(4)) * k, (h - px(4)) * k, rad, CLR_INVALID, kGold, px(2) * k);
    });
    RECT tr = r;
    UINT flags = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS;
    if (c.button == B_NAV) {
        tr.left += px(18);
        flags |= DT_LEFT;
    } else {
        flags |= DT_CENTER;
    }
    draw_text(d->hDC, narrow(text), tr, c.button == B_NAV ? (selected ? F_NAV_SEL : F_NAV) : c.font, ink, flags);
}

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
    SendMessageW(g.log_edit, WM_SETFONT, reinterpret_cast<WPARAM>(g.fonts[F_MONO]), TRUE);
    SendMessageW(g.log_edit, EM_SETLIMITTEXT, 0, 0);
    HWND b = CreateWindowExW(0, L"BUTTON", L"Open logs folder", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10,
                             g.log_wnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_LOG_FOLDER)), g.inst, nullptr);
    SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(g.fonts[F_BODY]), TRUE);
    RECT r;
    GetClientRect(g.log_wnd, &r);
    SendMessageW(g.log_wnd, WM_SIZE, 0, MAKELPARAM(r.right, r.bottom));
}

void show_log_window() {
    ShowWindow(g.log_wnd, SW_SHOW);
    SetForegroundWindow(g.log_wnd);
}

// ---------------------------------------------------------------- page layout (BISR 0.2.8)

void layout_page();

void place(HWND h, int x, int y, int w, int hh) {
    SetWindowPos(h, nullptr, x, y, std::max(0, w), std::max(0, hh), SWP_NOZORDER | SWP_NOACTIVATE);
}

void invalidate_page() { InvalidateRect(g.page_wnd, nullptr, FALSE); }

// The parts of the home page that change while building are repainted, not re-laid out.
void invalidate_build() {
    RECT r = g.stages_rect;
    UnionRect(&r, &r, &g.progress_rect);
    InflateRect(&r, px(4), px(4));
    InvalidateRect(g.page_wnd, &r, FALSE);
}

void set_progress(int v) {
    g.progress = std::clamp(v, 0, 1000);
    g.progress_visible = true;
    invalidate_build();
}

void set_status(const std::string& s) {
    set_text(g.build_op, s);
    layout_page();
}

void show_page(int page) {
    if (page < 0 || page >= P_COUNT) return;
    g.page = page;
    g.scroll = 0;
    for (auto& [h, c] : g.ctls) {
        if (c.page >= 0) ShowWindow(h, c.page == page ? SW_SHOW : SW_HIDE);
    }
    for (HWND n : g.nav) InvalidateRect(n, nullptr, FALSE);
    layout_page();
    invalidate_page();
}

// Row of buttons that wraps; returns the y below it.
int button_row(const std::vector<std::pair<HWND, int>>& buttons, int x, int y, int w, int h, int gap) {
    int cx = x, rowy = y;
    for (const auto& [b, bw] : buttons) {
        const int ww = std::min(bw, w);
        if (cx > x && cx + ww > x + w) {
            cx = x;
            rowy += h + gap;
        }
        place(b, cx, rowy, ww, h);
        cx += ww + gap;
    }
    return rowy + h;
}

void layout_page() {
    if (!g.page_wnd) return;
    RECT cr;
    GetClientRect(g.page_wnd, &cr);
    const int pad = cr.right < px(560) ? px(14) : px(28);
    const int in = px(20);                      // padding inside a card
    const int x = pad, w = std::max(px(200), static_cast<int>(cr.right) - 2 * pad);
    const int ix = x + in, iw = w - 2 * in;
    int y = pad - g.scroll;
    g.cards.clear();
    g.title_rect = {x, y, x + w, y + px(40)};
    y += px(52);
    auto card_begin = [&]() { return y; };
    auto card_end = [&](int top) {
        g.cards.push_back({x, top, x + w, y + in});
        y += in + px(16);
    };
    auto text = [&](HWND h, int tx, int tw, int min_h = 0) {
        const int hh = std::max(min_h, text_height(h, tw));
        place(h, tx, y, tw, hh);
        y += hh;
    };

    switch (g.page) {
    case P_HOME: {
        int top = card_begin();
        y += in;
        text(g.home_headline, ix, iw);
        y += px(4);
        text(g.home_rom, ix, iw);
        y += px(12);
        // status chips, wrapped
        g.chip_rects.clear();
        int cx = ix, cy = y;
        const int ch = px(26);
        for (const auto& c : g.home.chips) {
            const int cw = text_size(c.label, F_CHIP).cx + px(24);
            if (cx > ix && cx + cw > ix + iw) {
                cx = ix;
                cy += ch + px(8);
            }
            g.chip_rects.push_back({cx, cy, cx + cw, cy + ch});
            cx += cw + px(8);
        }
        g.chips_rect = {ix, y, ix + iw, cy + ch};
        y = cy + ch + px(14);
        text(g.home_next, ix, iw);
        y += px(16);
        y = button_row({{g.play, px(200)}, {g.build, px(190)}, {g.select, px(160)}}, ix, y, iw, px(52), px(12));
        card_end(top);

        top = card_begin();
        y += in;
        const int head_h = px(32);
        place(g.build_title, ix, y + px(2), iw / 2, head_h);
        int bx = ix + iw;
        for (HWND b : {g.show_log, g.cancel}) {
            if (b == g.cancel && !g.home.can_cancel) continue;
            const int bw = px(b == g.cancel ? 140 : 120);
            bx -= bw;
            place(b, bx, y, bw, px(34));
            bx -= px(10);
        }
        y += head_h + px(12);
        const auto& st = build_stages();
        const int cols = iw >= px(560) ? 2 : 1;
        const int rows = static_cast<int>((st.size() + static_cast<std::size_t>(cols) - 1) / static_cast<std::size_t>(cols));
        const int rh = px(28);
        g.stage_rects.clear();
        for (std::size_t i = 0; i < st.size(); ++i) {
            const int col = static_cast<int>(i) / rows, row = static_cast<int>(i) % rows;
            const int sx = ix + col * (iw / cols);
            g.stage_rects.push_back({sx, y + row * rh, sx + iw / cols - px(8), y + (row + 1) * rh});
        }
        g.stages_rect = {ix, y, ix + iw, y + rows * rh};
        y += rows * rh + px(14);
        g.progress_rect = {ix, y, ix + iw, y + px(10)};
        y += px(22);
        text(g.build_op, ix, iw, px(20));
        y += px(6);
        text(g.build_time, ix, iw);
        card_end(top);
        break;
    }
    case P_ROM: {
        int top = card_begin();
        y += in;
        text(g.rom_title, ix, iw);
        y += px(10);
        const int lines = std::max(3, static_cast<int>(SendMessageW(g.rom_info, EM_GETLINECOUNT, 0, 0)));
        const int lh = text_size("Ag", F_MONO).cy;
        place(g.rom_info, ix, y, iw, lines * lh + px(8));
        y += lines * lh + px(18);
        y = button_row({{g.select2, px(170)}, {g.saves, px(190)}}, ix, y, iw, px(40), px(10));
        card_end(top);
        top = card_begin();
        y += in;
        text(g.compat_title, ix, iw);
        y += px(10);
        text(g.compat, ix, iw);
        card_end(top);
        break;
    }
    case P_DISPLAY: case P_TOUCH: case P_CONTROLLER: case P_SOUND: case P_ADVANCED: {
        int top = card_begin();
        y += in;
        const auto& schema = settings_schema();
        const int lw = std::min(px(240), iw * 45 / 100), cw = std::min(px(220), iw - lw);
        const bool stacked = iw < px(420);   // very narrow: combo below the label
        bool first = true;
        for (std::size_t i = 0; i < schema.size(); ++i) {
            if (schema[i].section != section_of(g.page)) continue;
            const auto& [label, combo, help] = g.setting_rows[i];
            if (!first) y += px(14);
            first = false;
            if (stacked) {
                text(label, ix, iw);
                y += px(4);
                place(combo, ix, y, iw, px(300));
                y += px(30);
            } else {
                place(label, ix, y + px(4), lw - px(10), px(24));
                place(combo, ix + lw, y, cw, px(300));
                y += px(30);
            }
            y += px(2);
            text(help, ix, iw);
        }
        y += px(16);
        text(g.page_note[static_cast<std::size_t>(g.page)], ix, iw);
        card_end(top);
        if (g.page == P_CONTROLLER) {
            top = card_begin();
            y += in;
            text(g.controls_title, ix, iw);
            y += px(10);
            const int lines = static_cast<int>(SendMessageW(g.controls_text, EM_GETLINECOUNT, 0, 0));
            const int lh = text_size("Ag", F_BODY).cy;
            place(g.controls_text, ix, y, iw, lines * lh + px(8));
            y += lines * lh + px(8);
            card_end(top);
        }
        if (g.page == P_ADVANCED) {
            top = card_begin();
            y += in;
            text(g.folders_title, ix, iw);
            y += px(12);
            std::vector<std::pair<HWND, int>> row;
            for (HWND b : g.folder_buttons) row.push_back({b, px(180)});
            y = button_row(row, ix, y, iw, px(38), px(10));
            card_end(top);
        }
        break;
    }
    case P_ABOUT: {
        int top = card_begin();
        y += in;
        g.wordmark_rect = {ix, y, ix + std::min(iw, px(420)), y + px(96)};
        y += px(108);
        text(g.about_version, ix, iw);
        y += px(10);
        text(g.about_text, ix, iw);
        y += px(12);
        text(g.about_paths, ix, iw);
        y += px(16);
        std::vector<std::pair<HWND, int>> row;
        for (HWND b : g.about_buttons) row.push_back({b, px(170)});
        y = button_row(row, ix, y, iw, px(38), px(10));
        card_end(top);
        break;
    }
    default: break;
    }

    // scrolling: the whole page is laid out at -scroll; clamp and lay out again if needed
    const int total = y + g.scroll + pad - px(16);
    g.content_h = total;
    const int max_scroll = std::max(0, total - static_cast<int>(cr.bottom));
    SCROLLINFO si{sizeof si, SIF_RANGE | SIF_PAGE | SIF_POS | SIF_DISABLENOSCROLL, 0, std::max(0, total - 1),
                  static_cast<UINT>(cr.bottom), std::min(g.scroll, max_scroll), 0};
    SetScrollInfo(g.page_wnd, SB_VERT, &si, TRUE);
    if (g.scroll > max_scroll) {
        g.scroll = max_scroll;
        layout_page();
        return;
    }
    invalidate_page();
}

void scroll_to(int pos) {
    const int max_scroll = std::max(0, g.content_h - [] {
        RECT r;
        GetClientRect(g.page_wnd, &r);
        return static_cast<int>(r.bottom);
    }());
    pos = std::clamp(pos, 0, max_scroll);
    if (pos == g.scroll) return;
    g.scroll = pos;
    layout_page();
}

// ---------------------------------------------------------------- page painting (BISR 0.2.8)

void paint_page(HDC dc, const RECT& cr) {
    HBRUSH bg = CreateSolidBrush(kBg);
    FillRect(dc, &cr, bg);
    DeleteObject(bg);
    draw_text(dc, kPageTitles[static_cast<std::size_t>(g.page)], g.title_rect, F_H1, kInk,
              DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    for (const RECT& c : g.cards) {
        round_rect(dc, c.left, c.top, c.right - c.left, c.bottom - c.top, px(12), kCard, kLine, 1);
    }
    if (g.page == P_HOME) {
        for (std::size_t i = 0; i < g.chip_rects.size() && i < g.home.chips.size(); ++i) {
            const RECT r = g.chip_rects[i];
            const auto col = chip_colors(g.home.chips[i].tone);
            ssaa(dc, r, kCard, [&](HDC m, int k) {
                round_rect(m, 0, 0, (r.right - r.left) * k, (r.bottom - r.top) * k, (r.bottom - r.top) * k / 2, col.fill);
            });
            draw_text(dc, g.home.chips[i].label, r, F_CHIP, col.ink, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
        }
        // build stages: marker + label
        const auto& st = build_stages();
        for (std::size_t i = 0; i < g.stage_rects.size() && i < st.size(); ++i) {
            const RECT r = g.stage_rects[i];
            const int state = i < g.stage_state.size() ? g.stage_state[i] : 0;
            const int d = px(18);
            const RECT mr{r.left, r.top + (r.bottom - r.top - d) / 2, r.left + d, r.top + (r.bottom - r.top - d) / 2 + d};
            ssaa(dc, mr, kCard, [&](HDC m, int k) {
                const int s = d * k;
                if (state == 0) {
                    round_rect(m, 0, 0, s, s, s / 2, CLR_INVALID, kLine, std::max(1, px(2)) * k);
                } else {
                    round_rect(m, 0, 0, s, s, s / 2, state == 1 ? kGold : state == 2 ? kGreen : kRed);
                    BeginPath(m);
                    if (state == 2) {   // check mark
                        MoveToEx(m, s * 27 / 100, s * 52 / 100, nullptr);
                        LineTo(m, s * 44 / 100, s * 68 / 100);
                        LineTo(m, s * 73 / 100, s * 34 / 100);
                    } else if (state == 3) {   // cross
                        MoveToEx(m, s * 32 / 100, s * 32 / 100, nullptr);
                        LineTo(m, s * 68 / 100, s * 68 / 100);
                        MoveToEx(m, s * 68 / 100, s * 32 / 100, nullptr);
                        LineTo(m, s * 32 / 100, s * 68 / 100);
                    } else {   // running: dot
                        MoveToEx(m, s / 2, s / 2, nullptr);
                        LineTo(m, s / 2 + 1, s / 2);
                    }
                    EndPath(m);
                    stroke_current_path(m, s * (state == 1 ? 0.30 : 0.14), RGB(255, 255, 255));
                }
            });
            RECT tr = r;
            tr.left += d + px(10);
            draw_text(dc, std::string(st[i].label), tr, state == 1 ? F_BOLD : F_BODY, state == 0 ? kMuted : kInk,
                      DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
        }
        const RECT pr = g.progress_rect;
        ssaa(dc, pr, kCard, [&](HDC m, int k) {
            const int w = (pr.right - pr.left) * k, h = (pr.bottom - pr.top) * k;
            round_rect(m, 0, 0, w, h, h / 2, kTrack);
            if (g.progress_visible && g.progress > 0) {
                const bool failed = std::find(g.stage_state.begin(), g.stage_state.end(), 3) != g.stage_state.end();
                round_rect(m, 0, 0, std::max(h, static_cast<int>(static_cast<long long>(w) * g.progress / 1000)), h, h / 2,
                           failed ? kRed : kGreen);
            }
        });
    }
    if (g.page == P_ABOUT) {
        const RECT r = g.wordmark_rect;
        ssaa(dc, r, kCard, [&](HDC m, int k) {
            const double s = static_cast<double>(k);
            const double mark = pxd(84) * s;
            draw_mark(m, 0, pxd(6) * s, mark, kNavy, true);
            const double cap = pxd(56) * s, wt = pxd(12) * s;
            const double tx = mark + pxd(24) * s, ty = pxd(10) * s;
            draw_brand_text(m, "BISR", tx, ty, cap, wt, pxd(10) * s, kNavy);
            const double tw = brand_text_width("BISR", cap, wt, pxd(10) * s);
            const COLORREF cols[3] = {kRed, kGreen, kGold};
            for (int i = 0; i < 3; ++i) {
                const double seg = tw / 3;
                round_rect(m, static_cast<int>(tx + i * seg), static_cast<int>(ty + cap + wt + pxd(8) * s),
                           static_cast<int>(seg - pxd(5) * s), static_cast<int>(pxd(6) * s), static_cast<int>(pxd(3) * s),
                           cols[i]);
            }
        });
    }
}

// The sidebar: logo, navigation (child buttons), version.
int sidebar_width() {
    RECT r;
    GetClientRect(g.wnd, &r);
    return r.right < px(820) ? px(184) : px(224);
}

void paint_sidebar(HDC dc, const RECT& cr) {
    const int sw = sidebar_width();
    RECT side{0, 0, sw, cr.bottom};
    HBRUSH b = CreateSolidBrush(kNavy);
    FillRect(dc, &side, b);
    DeleteObject(b);
    const RECT logo{px(18), px(20), sw - px(12), px(20) + px(48)};
    ssaa(dc, logo, kNavy, [&](HDC m, int k) {
        const double s = static_cast<double>(k);
        const double mark = pxd(48) * s;
        draw_mark(m, 0, 0, mark, kNavy2, true);
        draw_brand_text(m, "BISR", mark + pxd(14) * s, pxd(9) * s, pxd(24) * s, pxd(5.5) * s, pxd(4) * s, kCream);
    });
    RECT sub{px(18), px(74), sw - px(10), px(96)};
    draw_text(dc, "Unofficial PC recompilation", sub, F_SMALL, kSideMuted, DT_SINGLELINE | DT_LEFT | DT_END_ELLIPSIS);
    RECT ver{px(18), cr.bottom - px(46), sw - px(10), cr.bottom - px(12)};
    if (ver.top > px(110) + static_cast<int>(P_COUNT) * px(32)) {
        draw_text(dc, "Version " + std::string(kVersion) + "\nFan-made, not an official product", ver, F_SMALL,
                  kSideMuted, DT_LEFT | DT_BOTTOM);
    }
}

void layout_main() {
    RECT r;
    GetClientRect(g.wnd, &r);
    const int sw = sidebar_width();
    const int top = px(112), bottom_reserve = r.bottom > px(560) ? px(56) : px(8);
    const int avail = static_cast<int>(r.bottom) - top - bottom_reserve;
    const int item_h = std::clamp(avail / static_cast<int>(P_COUNT), px(30), px(44));
    for (int i = 0; i < P_COUNT; ++i) {
        place(g.nav[static_cast<std::size_t>(i)], px(10), top + i * item_h, sw - px(20), item_h - px(4));
    }
    place(g.page_wnd, sw, 0, r.right - sw, r.bottom);
    InvalidateRect(g.wnd, nullptr, FALSE);
    layout_page();
}

// ---------------------------------------------------------------- display

std::string rom_details() {
    if (g.hashing) return "Reading " + path_utf8(g.rom_path.filename()) + " ...";
    if (!g.rom)
        return "No ROM selected.\r\n\r\nClick SELECT ROM or drop your own Nintendo DS ROM (.nds) onto this window.\r\n"
               "The ROM stays where it is; BISR only reads it.";
    if (!g.rom->error.empty())
        return "File:          " + path_utf8(g.rom_path) + "\r\n\r\nCompatibility: INVALID ROM\r\n" + g.rom->error;
    const auto& r = *g.rom;
    const std::string title = r.header ? r.header->title : "-";
    const std::string code = r.header ? r.header->game_code : "-";
    const bool bis = code.rfind("CLJ", 0) == 0;
    std::string s;
    s += "File:          " + path_utf8(g.rom_path.filename()) + "\r\n";
    s += "Game:          " + (bis ? std::string("Mario & Luigi: Bowser's Inside Story") : title) +
         (r.header ? "  [" + title + "]" : "") + "\r\n";
    s += "Region:        " + (r.header ? rom::region_of(code) : std::string("-")) + "\r\n";
    s += "Revision:      " + (r.header ? std::to_string(r.header->rom_version) : std::string("-")) + "\r\n";
    s += "Game code:     " + code + "\r\n";
    s += "File size:     " + size_text(r.file_size) + "\r\n";
    s += "SHA-1:         " + r.sha1 + "\r\n";
    s += "SHA-256:       " + r.sha256 + "\r\n";
    if (r.header) {
        s += std::string("Secure area:   ") + rom::to_string(r.secure_area) + "\r\n";
        s += std::string("Padding:       ") + rom::to_string(r.padding) + "\r\n";
    }
    s += std::string("Compatibility: ") + rom::to_string(r.id.status) + "\r\n";
    s += "               " + r.id.reason + "\r\n";
    if (r.id.profile && r.id.profile->playable && !r.id.profile->tested_in_game)
        s += "               NOT FULLY TESTED IN GAME: only a short play test of this release so far.\r\n";
    if (r.needs_arm7_bios())
        s += "               The secure area is encrypted: BUILD GAME asks for your own ARM7 BIOS dump.\r\n";
    if (rom_buildable(g.rom.get()))
        s += std::string("Build:         ") + to_string(g.build_state.status) + " - " + g.build_state.detail;
    return s;
}

std::string rom_summary() {
    if (g.hashing) return "Reading " + path_utf8(g.rom_path.filename()) + " ...";
    if (!g.rom) return "No ROM selected yet.";
    std::string s = path_utf8(g.rom_path.filename());
    if (g.rom->header) {
        s += "  \xC2\xB7  " + rom::region_of(g.rom->header->game_code) + "  \xC2\xB7  " + g.rom->header->game_code +
             "  \xC2\xB7  revision " + std::to_string(g.rom->header->rom_version);
    }
    return s;
}

void refresh_ui() {
    HomeInput in;
    in.rom = g.rom.get();
    in.hashing = g.hashing;
    in.building = g.building;
    in.downloading = g.downloading;
    in.game_running = g.game_running;
    in.last_build_failed = g.last_build_failed;
    in.build = g.build_state.status;
    SaveSnapshot save;   // BISR 0.2.9
    if (g.rom && g.rom->id.profile) {
        save = snapshot_save(g.paths.save_file(g.rom->id.profile->id));
        in.save = &save;
    }
    g.home = home_state(in);
    set_text(g.home_headline, g.home.headline);
    set_text(g.home_rom, rom_summary());
    set_text(g.home_next, g.home.next_step);
    set_text(g.rom_info, rom_details());
    set_text(g.build, g.home.rebuild ? "REBUILD" : "BUILD GAME");
    EnableWindow(g.select, g.home.can_select);
    EnableWindow(g.select2, g.home.can_select);
    EnableWindow(g.build, g.home.can_build);
    EnableWindow(g.play, g.home.can_play);
    ShowWindow(g.cancel, g.home.can_cancel && g.page == P_HOME ? SW_SHOW : SW_HIDE);
    for (HWND b : {g.play, g.build, g.select, g.select2}) InvalidateRect(b, nullptr, FALSE);
    layout_page();
}

// compatibility list (Game / ROM page)
std::string compat_text() {
    std::string s;
    for (const auto& p : rom::rom_profiles()) {
        s += std::string(p.region) + " (" + std::string(p.game_code) + ")";
        if (p.rom_version >= 0) s += ", revision " + std::to_string(p.rom_version);
        s += ":  " + std::string(p.status) + "\n";
        if (!p.sha1.empty()) s += "     reference SHA-1 " + std::string(p.sha1) + "\n";
    }
    s += "\nOnly a dump of your own game card works. A dump with a different SHA-1 is accepted only if every "
         "code module is identical to the supported release (checked during the build); modified or other "
         "revisions are rejected because the recompiler configuration describes one exact program.";
    return s;
}

// ---------------------------------------------------------------- ROM

void select_rom(const fs::path& p) {
    if (g.building || g.hashing) return;
    g.rom_path = p;
    g.rom.reset();
    g.hashing = true;
    g.last_build_failed = false;
    g.cancel_hash = false;
    g.progress_visible = true;
    g.progress = 0;
    refresh_ui();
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

void refresh_build_state(bool verify_hash) {
    g.build_state = {};
    g.work.clear();
    if (rom_buildable(g.rom.get())) {
        g.work = g.paths.work_for(g.rom->id.profile->id, g.rom->sha1);
        g.build_state = check_build(g.work, g.rom->sha1, verify_hash);
    }
}

void on_rom_identified(rom::RomReport* rep) {
    g.rom.reset(rep);
    g.bios_requested = false;
    g.hashing = false;
    g.progress_visible = false;
    g.progress = 0;
    write_text(g.paths.data / "last_rom.txt", path_utf8(g.rom_path));
    refresh_build_state(true);
    g.stage_state.assign(build_stages().size(), g.build_state.status == BuildStatus::Ready ? 2 : 0);
    if (g.build_state.status == BuildStatus::Ready) {
        g.progress_visible = true;
        g.progress = 1000;
    }
    refresh_ui();
    switch (g.rom->id.status) {
    case rom::RomStatus::Supported:
    case rom::RomStatus::AlternateDump:
        set_status(rom_buildable(g.rom.get()) ? "Build: " + std::string(to_string(g.build_state.status)) + ". " +
                                                    g.build_state.detail
                                              : g.rom->id.reason);
        break;
    default:
        set_status(g.rom->id.reason);
    }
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
    refresh_ui();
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
    refresh_ui();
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
    if (!rom_buildable(g.rom.get()) || g.building) return;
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
    g.last_build_failed = false;
    g.build_started = std::chrono::steady_clock::now();
    set_text(g.build_time, "Elapsed 0:00");
    SetTimer(g.wnd, kTimerElapsed, 1000, nullptr);
    g.last_error.clear();
    g.current_stage = -1;
    g.stage_state.assign(build_stages().size(), 0);
    invalidate_build();
    set_progress(0);
    set_status("Building ...");
    refresh_ui();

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
        invalidate_build();
        break;
    }
    case SetupEvent::Progress:
        set_progress(static_cast<int>(e.value * 1000));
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
    KillTimer(g.wnd, kTimerElapsed);
    if (g.job) {
        CloseHandle(g.job);
        g.job = nullptr;
    }
    refresh_build_state(true);
    const bool ok = code == 0 && g.build_state.status == BuildStatus::Ready;
    if (ok) {
        for (auto& s : g.stage_state) s = 2;
        set_progress(1000);
        set_status("Build finished. Click PLAY.");
        log_line("Build finished: " + path_utf8(g.build_state.exe));
    } else {
        g.last_build_failed = true;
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
        set_status(msg.substr(0, 600) + "\n\nFull details: SHOW LOG.");
        if (code != 0xC000013A && code != 1223) ShowWindow(g.log_wnd, SW_SHOW);
    }
    g.build_log.close();
    invalidate_build();
    refresh_ui();
    refresh_ui();
}

void cancel_build() {
    if (g.job) TerminateJobObject(g.job, 1223);   // ERROR_CANCELLED
}

// ---------------------------------------------------------------- play

void play() {
    refresh_build_state(true);
    if (g.build_state.status != BuildStatus::Ready && g.build_state.status != BuildStatus::Outdated) {
        refresh_ui();
        refresh_ui();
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
    if (!g.game_running_since_reset) {       // BISR 0.2.9: compared when the game ends
        g.play_save = save;
        g.save_before = snapshot_save(save);
    }
    fs::create_directories(g.paths.logs(), ec);
    const auto log_path = g.paths.logs() / "game.log";
    // BISR 0.3.2: keep the output of the previous run as game.prev.log (not after a soft reset)
    if (!g.game_running_since_reset && fs::exists(log_path, ec))
        MoveFileExW(log_path.c_str(), (g.paths.logs() / "game.prev.log").c_str(), MOVEFILE_REPLACE_EXISTING);
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE out = CreateFileW(log_path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, &sa,
                             g.game_running_since_reset ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    // BISR 0.3.2: diagnostic level: BISR.exe --log-level > BIS_LOG_LEVEL > the setting
    Settings run_settings = g.settings;
    run_settings.set("log_level", effective_log_level(g.cli_log_level, env_utf8(L"BIS_LOG_LEVEL"), g.settings));
    const auto args = play_command_args(g.build_state, g.rom_path, save, run_settings);
    // Soft reset in the game: it exits with 75 and BISR starts it again (see on_game_done).
    // BISR 0.3.0: BISR_CRASH_DIR: where the game writes a minidump if it crashes (next to game.log)
    const std::wstring env = std::wstring(L"BISR_RESTART_EXIT=1") + L'\0' + L"BISR_CRASH_DIR=" +
                             g.paths.logs().wstring() + L'\0' +
                             // BISR 0.3.2: game.log is the game's stderr; diag.c does not open it again
                             L"BISR_GAME_LOG_STDERR=1" + L'\0';
    HANDLE proc = start_process(g.build_state.exe, args, g.build_state.exe.parent_path(), out, nullptr, env);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    if (!proc) {
        set_status("Could not start the game: " + last_error_text());
        return;
    }
    log_line("Game started: " + path_utf8(g.build_state.exe) + " (save " + path_utf8(save) +
             (backup.empty() ? "" : ", backup " + path_utf8(backup.filename())) + ")");
    g.game_running = true;
    refresh_ui();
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
    refresh_ui();
    if (code == 75) {   // soft reset (L+R+Start+Select): save is written, start again
        log_line("Soft reset: starting the game again");
        g.game_running_since_reset = true;
        play();
        g.game_running_since_reset = false;
        return;
    }
    // BISR 0.2.9: say what happened to the save file, from the file itself and the exit code
    const auto save_after = snapshot_save(g.play_save);
    {
        // BISR 0.2.10: plus the game's own verdict (what its save code did, what reached the file)
        std::string msg = game_end_message(static_cast<int>(code), g.save_before, save_after);
        const std::string verdict = save_verdict(read_text(g.paths.logs() / "game.log"));
        if (!verdict.empty()) msg += " Save check: " + verdict + ".";
        set_status(msg);
    }
    log_line("Game ended with code " + std::to_string(code) + ". " + describe_save(save_after));
    if (code == 0 || code == 5) {
        // the game's own save log lines, so the result is visible here
        const std::string text = read_text(g.paths.logs() / "game.log");
        std::string lines;
        std::size_t pos = 0;
        int n = 0;
        while (pos < text.size() && n < 12) {
            std::size_t end = text.find('\n', pos);
            if (end == std::string::npos) end = text.size();
            const std::string line = text.substr(pos, end - pos);
            if (line.find("[save] file written") != std::string::npos || line.find("[save] ERROR") != std::string::npos ||
                line.find("SAVE COULD NOT") != std::string::npos) {
                lines += line + "\n";
                ++n;
            }
            pos = end + 1;
        }
        if (!lines.empty()) log_line("Save log of this session:\n" + lines);
    }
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


// ---------------------------------------------------------------- settings (pages, BISR 0.2.8)

void on_setting_changed(std::size_t i) {
    const auto& schema = settings_schema();
    if (i >= schema.size()) return;
    const auto sel = SendMessageW(g.setting_rows[i][1], CB_GETCURSEL, 0, 0);
    if (sel < 0 || static_cast<std::size_t>(sel) >= schema[i].choices.size()) return;
    g.settings.set(schema[i].key, schema[i].choices[static_cast<std::size_t>(sel)].first);
    write_text(g.paths.settings_file(), g.settings.to_ini());   // saved at once; used by the next PLAY
}

const char* kControlsText =
    "Keyboard\r\n"
    "  W A S D / arrow keys\tD-pad\r\n"
    "  K / J\tA / B\r\n"
    "  I / U\tX / Y\r\n"
    "  Q / E\tL / R\r\n"
    "  Enter / Backspace\tStart / Select\r\n"
    "  Left mouse button\tTouch screen\r\n"
    "  M (hold)\tMicrophone (blow)\r\n"
    "  Tab\tFast forward\r\n"
    "  F8 / F9 / F10 / F11 / F12\tFPS / overlay / swap screens / fullscreen / screenshot\r\n"
    "  Esc\tQuit\r\n"
    "  L + R + Start + Select\tSoft reset\r\n"
    "\r\n"
    "Controller (Xbox, PlayStation and other SDL controllers; plug in at any time)\r\n"
    "  Face buttons\tA / B / X / Y by position like the DS (or by label, see above)\r\n"
    "  D-pad / left stick\tD-pad\r\n"
    "  LB, LT / RB, RT\tL / R\r\n"
    "  Start / Back\tStart / Select\r\n"
    "  L3\tMicrophone (blow)\r\n"
    "\r\n"
    "Touch screen with a controller (no mouse needed)\r\n"
    "  Right stick\tMoves the stylus cursor\r\n"
    "  R3 (press right stick)\tStylus mode on / off. In stylus mode:\r\n"
    "    Left stick\tMoves the cursor (D-pad still walks)\r\n"
    "    A / LB / RT (hold)\tTouch, drag, draw\r\n"
    "    X (hold)\tRapid tapping\r\n"
    "    Y (hold)\tCircles around the cursor";

void open_folder(const fs::path& dir) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    ShellExecuteW(g.wnd, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void open_saves() {
    open_folder(g.paths.saves_for(g.rom && g.rom->id.profile ? g.rom->id.profile->id : "eur"));
}

void log_tools() {
    for (const auto& c : check_toolchain(g.paths.install, false, devkit_dir(g.paths))) {
        log_line(std::string(c.ok ? "  ok   " : c.download ? "  LATER " : "  MISSING ") + c.name + ": " + c.detail);
    }
}

// ---------------------------------------------------------------- diagnostic report (BISR 0.3.2)

std::string os_text() {
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
    OSVERSIONINFOW v{};
    v.dwOSVersionInfoSize = sizeof v;
    if (HMODULE nt = GetModuleHandleW(L"ntdll.dll")) {
        auto fn = reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void*>(GetProcAddress(nt, "RtlGetVersion")));
        if (fn && fn(&v) == 0)
            return "Windows " + std::to_string(v.dwMajorVersion) + "." + std::to_string(v.dwMinorVersion) +
                   " build " + std::to_string(v.dwBuildNumber);
    }
    return "Windows (version unknown)";
}

std::string arch_text() {
    SYSTEM_INFO si{};
    GetNativeSystemInfo(&si);
    switch (si.wProcessorArchitecture) {
    case PROCESSOR_ARCHITECTURE_AMD64: return "x64";
    case PROCESSOR_ARCHITECTURE_INTEL: return "x86";
#ifdef PROCESSOR_ARCHITECTURE_ARM64
    case PROCESSOR_ARCHITECTURE_ARM64: return "arm64";
#endif
    default: return "unknown (" + std::to_string(si.wProcessorArchitecture) + ")";
    }
}

void export_report() {
    ReportInfo info;
    info.os = os_text();
    info.cpu_arch = arch_text();
    info.log_level = effective_log_level(g.cli_log_level, env_utf8(L"BIS_LOG_LEVEL"), g.settings);
    if (g.rom && g.rom->header) {
        info.game = g.rom->header->title + " (" + g.rom->header->game_code + ")";
        if (g.rom->id.profile) info.game += ", profile " + std::string(g.rom->id.profile->id);
        info.rom_sha1 = g.rom->sha1;
        if (g.rom->id.profile) info.save_file = g.paths.save_file(g.rom->id.profile->id);
    } else {
        info.game = "no ROM selected";
    }
    if (!g.work.empty()) info.build_info = g.work / "bisr_build.json";
    // Never in the report: the user's name, home folder, ROM folder, data and program folders
    const PrivacyWords privacy = make_privacy_words(g.paths, fs::path(widen(env_utf8(L"USERPROFILE"))),
                                                    env_utf8(L"USERNAME"),
                                                    g.rom_path.empty() ? fs::path() : g.rom_path.parent_path());
    const fs::path out = g.paths.data / ("BISR-diagnostic-" + stamp() + ".zip");
    const ReportResult r = export_diagnostic_report(g.paths, info, out, privacy);
    if (!r.ok) {
        log_line("Diagnostic report failed: " + r.error);
        set_status("Could not export the diagnostic report: " + r.error);
        return;
    }
    log_line("Diagnostic report: " + path_utf8(out) + " (" + std::to_string(r.files.size()) + " files)");
    set_status("Diagnostic report saved as " + path_utf8(out.filename()) +
               ". It contains no ROM data, no save data and no personal folder names.");
    const std::wstring sel = L"/select,\"" + out.wstring() + L"\"";
    ShellExecuteW(g.wnd, L"open", L"explorer.exe", sel.c_str(), nullptr, SW_SHOWNORMAL);
}

void start_build();
void cancel_build();
void play();

void on_command(int id, int code) {
    if (id >= ID_NAV && id < ID_NAV + static_cast<int>(P_COUNT)) {
        show_page(id - ID_NAV);
        refresh_ui();
        return;
    }
    if (id >= ID_SETTINGS_COMBO && id < ID_SETTINGS_COMBO + 100) {
        if (code == CBN_SELCHANGE) on_setting_changed(static_cast<std::size_t>(id - ID_SETTINGS_COMBO));
        return;
    }
    switch (id) {
    case ID_SELECT: case ID_SELECT2: pick_rom(); break;
    case ID_BUILD: start_build(); break;
    case ID_CANCEL: cancel_build(); break;
    case ID_PLAY: play(); break;
    case ID_LOG: show_log_window(); break;
    case ID_SAVES: open_saves(); break;
    case ID_DATA: open_folder(g.paths.data); break;
    case ID_LOGS: open_folder(g.paths.logs()); break;
    case ID_PROGRAM: open_folder(g.paths.install); break;
    case ID_LICENSES: open_folder(g.paths.install / "licenses"); break;
    case ID_TOOLS: log_tools(); show_log_window(); break;
    case ID_EXPORT: export_report(); break;
    case ID_WEBSITE:
        ShellExecuteW(g.wnd, L"open", L"https://github.com/KarimTV15/Story-Inside", nullptr, nullptr, SW_SHOWNORMAL);
        break;
    default: break;
    }
}

// ---------------------------------------------------------------- windows (BISR 0.2.8)

void create_page_controls() {
    // home
    g.home_headline = add_label(P_HOME, "", F_H2);
    g.home_rom = add_label(P_HOME, "", F_BODY, kMuted);
    g.home_next = add_label(P_HOME, "", F_BODY);
    g.play = add_button(P_HOME, "PLAY", ID_PLAY, B_PRIMARY, F_BIG);
    g.build = add_button(P_HOME, "BUILD GAME", ID_BUILD, B_SECONDARY);
    g.select = add_button(P_HOME, "SELECT ROM", ID_SELECT, B_OUTLINE);
    g.build_title = add_label(P_HOME, "Build", F_H2);
    g.cancel = add_button(P_HOME, "CANCEL BUILD", ID_CANCEL, B_DANGER);
    g.show_log = add_button(P_HOME, "SHOW LOG", ID_LOG, B_OUTLINE);
    g.build_op = add_label(P_HOME, "", F_BODY);
    g.build_time = add_label(P_HOME, "", F_SMALL, kMuted);
    // game / rom
    g.rom_title = add_label(P_ROM, "Your ROM", F_H2);
    g.rom_info = add(P_ROM, L"EDIT", "", ES_MULTILINE | ES_READONLY | WS_TABSTOP, -1, F_MONO);
    g.select2 = add_button(P_ROM, "SELECT ROM", ID_SELECT2, B_SECONDARY);
    g.saves = add_button(P_ROM, "OPEN SAVE FOLDER", ID_SAVES, B_OUTLINE);
    g.compat_title = add_label(P_ROM, "Compatibility", F_H2);
    g.compat = add_label(P_ROM, compat_text(), F_BODY);
    // settings rows
    const auto& schema = settings_schema();
    for (std::size_t i = 0; i < schema.size(); ++i) {
        int page = P_ADVANCED;
        for (int p = 0; p < P_COUNT; ++p)
            if (section_of(p) == schema[i].section) page = p;
        HWND l = add_label(page, std::string(schema[i].label), F_BOLD);
        HWND c = add(page, L"COMBOBOX", "", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL,
                     ID_SETTINGS_COMBO + static_cast<int>(i), F_BODY);
        const std::string cur = g.settings.get(schema[i].key);
        for (std::size_t k = 0; k < schema[i].choices.size(); ++k) {
            SendMessageW(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(widen(schema[i].choices[k].second).c_str()));
            if (schema[i].choices[k].first == cur) SendMessageW(c, CB_SETCURSEL, k, 0);
        }
        HWND h = add_label(page, std::string(schema[i].help), F_SMALL, kMuted);
        g.setting_rows.push_back({l, c, h});
    }
    for (int p : {P_DISPLAY, P_TOUCH, P_CONTROLLER, P_SOUND, P_ADVANCED}) {
        g.page_note[static_cast<std::size_t>(p)] = add_label(
            p, "Changes are saved at once and apply the next time you click PLAY.", F_SMALL, kMuted);
    }
    g.controls_title = add_label(P_CONTROLLER, "Controls", F_H2);
    g.controls_text = add(P_CONTROLLER, L"EDIT", kControlsText, ES_MULTILINE | ES_READONLY, -1, F_BODY);
    const DWORD tabs = 150;   // dialog units
    SendMessageW(g.controls_text, EM_SETTABSTOPS, 1, reinterpret_cast<LPARAM>(&tabs));
    g.folders_title = add_label(P_ADVANCED, "Folders and diagnostics", F_H2);
    g.folder_buttons = {add_button(P_ADVANCED, "DATA FOLDER", ID_DATA, B_OUTLINE),
                        add_button(P_ADVANCED, "LOGS FOLDER", ID_LOGS, B_OUTLINE),
                        add_button(P_ADVANCED, "SHOW LOG", ID_LOG, B_OUTLINE),
                        add_button(P_ADVANCED, "CHECK BUILD TOOLS", ID_TOOLS, B_OUTLINE),
                        add_button(P_ADVANCED, "EXPORT DIAGNOSTIC REPORT", ID_EXPORT, B_OUTLINE)};
    // about
    g.about_version = add_label(P_ABOUT, "Version " + std::string(kVersion), F_H2);
    g.about_text = add_label(
        P_ABOUT,
        "BISR builds a native PC version of Mario & Luigi: Bowser's Inside Story from your own ROM, on your PC. "
        "It contains no game data and no game code, and it uploads nothing.\n\n"
        "Unofficial fan project. Not affiliated with, endorsed or sponsored by Nintendo or AlphaDream. "
        "\"Mario & Luigi\" and \"Bowser's Inside Story\" are trademarks of Nintendo, named only to say which game "
        "BISR works with. BISR's logo is original artwork; it uses no game graphics.\n\n"
        "Based on bis-recomp by DenisTRW (GPL-3.0). BISR is licensed under GPL-3.0-only. Bundled tools: dsd, "
        "Ninja, SDL 3 and Python; the compiler (w64devkit) is downloaded from its official release on the first "
        "build. Their licences are in the licenses folder.",
        F_BODY);
    g.about_paths = add_label(P_ABOUT,
                              "Program folder: " + path_utf8(g.paths.install) + "\nData folder: " +
                                  path_utf8(g.paths.data) + (g.paths.portable ? " (portable)" : ""),
                              F_SMALL, kMuted);
    g.about_buttons = {add_button(P_ABOUT, "LICENCES", ID_LICENSES, B_OUTLINE),
                       add_button(P_ABOUT, "PROJECT PAGE", ID_WEBSITE, B_OUTLINE),
                       add_button(P_ABOUT, "PROGRAM FOLDER", ID_PROGRAM, B_OUTLINE)};
}

LRESULT CALLBACK page_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT cr;
        GetClientRect(h, &cr);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, std::max(1L, cr.right), std::max(1L, cr.bottom));
        HGDIOBJ old = SelectObject(mem, bmp);
        paint_page(mem, cr);
        BitBlt(dc, 0, 0, cr.right, cr.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_SIZE:
        layout_page();
        return 0;
    case WM_VSCROLL: {
        SCROLLINFO si{sizeof si, SIF_ALL, 0, 0, 0, 0, 0};
        GetScrollInfo(h, SB_VERT, &si);
        int pos = g.scroll;
        switch (LOWORD(wp)) {
        case SB_LINEUP: pos -= px(40); break;
        case SB_LINEDOWN: pos += px(40); break;
        case SB_PAGEUP: pos -= static_cast<int>(si.nPage); break;
        case SB_PAGEDOWN: pos += static_cast<int>(si.nPage); break;
        case SB_THUMBTRACK: case SB_THUMBPOSITION: pos = si.nTrackPos; break;
        case SB_TOP: pos = 0; break;
        case SB_BOTTOM: pos = g.content_h; break;
        default: break;
        }
        scroll_to(pos);
        return 0;
    }
    case WM_MOUSEWHEEL:
        scroll_to(g.scroll - GET_WHEEL_DELTA_WPARAM(wp) * px(48) / WHEEL_DELTA);
        return 0;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT: {
        HDC dc = reinterpret_cast<HDC>(wp);
        const auto it = g.ctls.find(reinterpret_cast<HWND>(lp));
        SetTextColor(dc, it != g.ctls.end() ? it->second.ink : kInk);
        SetBkColor(dc, kCard);
        return reinterpret_cast<LRESULT>(g.card_brush);
    }
    case WM_DRAWITEM:
        draw_button(reinterpret_cast<const DRAWITEMSTRUCT*>(lp));
        return TRUE;
    case WM_COMMAND:
        on_command(LOWORD(wp), HIWORD(wp));
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

LRESULT CALLBACK main_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT cr;
        GetClientRect(h, &cr);
        cr.right = sidebar_width();
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, std::max(1L, cr.right), std::max(1L, cr.bottom));
        HGDIOBJ old = SelectObject(mem, bmp);
        paint_sidebar(mem, cr);
        BitBlt(dc, 0, 0, cr.right, cr.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_SIZE:
        if (g.page_wnd) layout_main();
        return 0;
    case WM_GETMINMAXINFO: {
        auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
        mm->ptMinTrackSize = {px(600), px(440)};   // BISR 0.2.8: small screens; the page area scrolls
        return 0;
    }
    case WM_DPICHANGED: {   // BISR 0.2.8: moved to a monitor with another scale
        g.dpi = HIWORD(wp);
        create_fonts();
        refresh_fonts();
        const RECT* r = reinterpret_cast<const RECT*>(lp);
        SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        layout_main();
        return 0;
    }
    case WM_DRAWITEM:
        draw_button(reinterpret_cast<const DRAWITEMSTRUCT*>(lp));
        return TRUE;
    case WM_COMMAND:
        on_command(LOWORD(wp), HIWORD(wp));
        return 0;
    case WM_TIMER:
        if (wp == kTimerElapsed && g.building) {
            const auto s = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() -
                                                                             g.build_started).count();
            char b[64];
            std::snprintf(b, sizeof b, "Elapsed %lld:%02lld", static_cast<long long>(s / 60),
                          static_cast<long long>(s % 60));
            set_text(g.build_time, b);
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
        set_progress(static_cast<int>(wp) * 10);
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

// BISR 0.3.2: "BISR.exe --diagnostic-snapshot": writes the request file the running game polls for
// (once a second); the game then writes logs\diagnostic_snapshot.log. Exit 0 = request written.
int snapshot_cli(const Paths& paths) {
    const fs::path req = snapshot_request_file(paths);
    std::error_code ec;
    fs::create_directories(req.parent_path(), ec);
    write_text(req, "snapshot\n");
    const bool ok = fs::exists(req, ec);
    const std::string out = ok ? "Snapshot requested. If the game is running, it writes logs\\diagnostic_snapshot.log "
                                 "within a few seconds.\n"
                               : "Could not write the snapshot request in the logs folder.\n";
    AttachConsole(ATTACH_PARENT_PROCESS);
    HANDLE so = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD written = 0;
    if (so && so != INVALID_HANDLE_VALUE) WriteFile(so, out.data(), static_cast<DWORD>(out.size()), &written, nullptr);
    return ok ? 0 : 1;
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    g.inst = inst;
    g.paths = resolve_paths(exe_dir(), local_app_data());

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::optional<fs::path> initial_rom;
    int start_page = P_HOME;
    int win_w = 1080, win_h = 740;   // BISR 0.2.8: "--window W H" (in 96-DPI pixels) for CI screenshots
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        if (a == L"--selftest") return selftest(g.paths, false);
        if (a == L"--selftest-full") return selftest(g.paths, true);
        if (a == L"--fetch-toolchain") return fetch_toolchain_cli(g.paths);
        // BISR 0.3.2: "--diagnostic-snapshot": asks the running game for a hang snapshot
        if (a == L"--diagnostic-snapshot") return snapshot_cli(g.paths);
        // BISR 0.3.2: "--log-level normal|detailed|trace" for the games started from this window
        if (a == L"--log-level" && i + 1 < argc) {
            const std::string lv = narrow(argv[++i]);
            if (valid_log_level(lv)) g.cli_log_level = lv;
            continue;
        }
        // BISR 0.2.6 "--settings-page N" (0 = first settings page); 0.2.8 "--page <name>"
        if (a == L"--settings-page" && i + 1 < argc) { start_page = static_cast<int>(P_DISPLAY) + _wtoi(argv[++i]); continue; }
        if (a == L"--page" && i + 1 < argc) {
            const std::string want = narrow(argv[++i]);
            for (int p = 0; p < P_COUNT; ++p)
                if (want == kPageArgs[static_cast<std::size_t>(p)]) start_page = p;
            continue;
        }
        if (a == L"--window" && i + 2 < argc) {
            win_w = std::max(320, _wtoi(argv[++i]));
            win_h = std::max(240, _wtoi(argv[++i]));
            continue;
        }
        initial_rom = fs::path(a);
    }
    LocalFree(argv);

    INITCOMMONCONTROLSEX icc{sizeof icc, ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    std::error_code ec;
    fs::create_directories(g.paths.data, ec);
    g.settings = Settings::from_ini(read_text(g.paths.settings_file()));
    g.card_brush = CreateSolidBrush(kCard);
    g.bg_brush = CreateSolidBrush(kBg);

    WNDCLASSW wc{};
    wc.lpfnWndProc = main_proc;
    wc.hInstance = inst;
    wc.lpszClassName = L"BISRMain";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.hIcon = LoadIconW(inst, L"APPICON");
    RegisterClassW(&wc);
    WNDCLASSW pc{};
    pc.lpfnWndProc = page_proc;
    pc.hInstance = inst;
    pc.lpszClassName = L"BISRPage";
    pc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassW(&pc);

    // The window title names the game only to say what BISR is for (no logo, no artwork).
    g.wnd = CreateWindowExW(WS_EX_ACCEPTFILES, L"BISRMain", L"BISR - unofficial PC recompilation of Bowser's Inside Story",
                            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 800, 600, nullptr,
                            nullptr, inst, nullptr);
    g.dpi = static_cast<int>(window_dpi(g.wnd));
    create_fonts();
    g.page_wnd = CreateWindowExW(WS_EX_CONTROLPARENT, L"BISRPage", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_CLIPCHILDREN,
                                 0, 0, 10, 10, g.wnd, nullptr, inst, nullptr);
    for (int i = 0; i < P_COUNT; ++i) {
        g.nav[static_cast<std::size_t>(i)] = add_button(-1, kNavLabels[static_cast<std::size_t>(i)], static_cast<int>(ID_NAV) + i, B_NAV);
        ShowWindow(g.nav[static_cast<std::size_t>(i)], SW_SHOW);
    }
    create_page_controls();

    create_log_window();
    log_line("BISR " + std::string(kVersion));
    log_line("Program folder: " + path_utf8(g.paths.install));
    log_line("Data folder:    " + path_utf8(g.paths.data) + (g.paths.portable ? " (portable)" : ""));
    log_tools();

    g.stage_state.assign(build_stages().size(), 0);
    {   // size: as asked, but inside the monitor's work area (BISR 0.2.6: 768-pixel screens)
        MONITORINFO mi{};
        mi.cbSize = sizeof mi;
        GetMonitorInfoW(MonitorFromWindow(g.wnd, MONITOR_DEFAULTTOPRIMARY), &mi);
        const RECT wa = mi.rcWork;
        const int w = std::min<int>(px(win_w), wa.right - wa.left);
        const int h = std::min<int>(px(win_h), wa.bottom - wa.top);
        SetWindowPos(g.wnd, nullptr, wa.left + (wa.right - wa.left - w) / 2, wa.top + (wa.bottom - wa.top - h) / 2, w, h,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
    show_page(start_page);
    layout_main();
    refresh_ui();
    const auto startup_tools = check_toolchain(g.paths.install, false, devkit_dir(g.paths));
    if (!all_ok(startup_tools) && !only_downloads_missing(startup_tools)) {
        set_status("Some build tools are missing (see Advanced > Check build tools). Extract the complete BISR zip.");
    } else {
        set_status("Nothing is running.");
    }
    ShowWindow(g.wnd, show);
    UpdateWindow(g.wnd);

    if (!initial_rom) {
        const auto last = read_text(g.paths.data / "last_rom.txt");
        if (!last.empty() && fs::exists(utf8_path(last), ec)) initial_rom = utf8_path(last);
    }
    if (initial_rom) select_rom(*initial_rom);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        // BISR 0.2.8: the mouse wheel scrolls the page, also over a closed combo box (which would
        // otherwise change the setting under the pointer)
        if (msg.message == WM_MOUSEWHEEL) {
            POINT pt{static_cast<short>(LOWORD(msg.lParam)), static_cast<short>(HIWORD(msg.lParam))};
            HWND under = WindowFromPoint(pt);
            if (under && (under == g.page_wnd || IsChild(g.page_wnd, under))) {
                wchar_t cls[32] = L"";
                GetClassNameW(under, cls, 32);
                const bool open_combo = lstrcmpiW(cls, L"ComboBox") == 0 && SendMessageW(under, CB_GETDROPPEDSTATE, 0, 0);
                if (!open_combo) {
                    SendMessageW(g.page_wnd, WM_MOUSEWHEEL, msg.wParam, msg.lParam);
                    continue;
                }
            }
        }
        if (IsDialogMessageW(g.wnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CoUninitialize();
    return 0;
}
