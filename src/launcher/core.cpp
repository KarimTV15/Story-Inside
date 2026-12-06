#include "bisr/launcher/core.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

#include "bisr/rom/hash.h"

namespace bisr::launcher {

// ---------------------------------------------------------------- folders

Paths resolve_paths(const fs::path& install, const std::optional<fs::path>& local_app_data) {
    Paths p;
    p.install = install;
    std::error_code ec;
    if (fs::exists(install / "portable.txt", ec) || !local_app_data) {
        p.portable = true;
        p.data = install / "data";
    } else {
        p.data = *local_app_data / "BISR";
    }
    return p;
}

fs::path Paths::work_for(std::string_view profile, std::string_view rom_sha1) const {
    std::string name(profile);
    name += '-';
    name += std::string(rom_sha1.substr(0, 12));
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return data / "builds" / name;
}

fs::path Paths::saves_for(std::string_view profile) const { return data / "saves" / std::string(profile); }

// ---------------------------------------------------------------- build cache

std::map<std::string, std::string> parse_flat_json(std::string_view t) {
    std::map<std::string, std::string> out;
    std::size_t i = 0;
    auto skip_ws = [&] { while (i < t.size() && std::isspace(static_cast<unsigned char>(t[i]))) ++i; };
    auto read_string = [&](std::string& s) {
        // at the opening quote
        ++i;
        while (i < t.size() && t[i] != '"') {
            if (t[i] == '\\' && i + 1 < t.size()) {
                ++i;
                const char c = t[i];
                s += c == 'n' ? '\n' : c == 't' ? '\t' : c;
            } else {
                s += t[i];
            }
            ++i;
        }
        ++i;
    };
    while (i < t.size()) {
        const auto q = t.find('"', i);
        if (q == std::string_view::npos) break;
        i = q;
        std::string key;
        read_string(key);
        skip_ws();
        if (i >= t.size() || t[i] != ':') continue;
        ++i;
        skip_ws();
        std::string value;
        if (i < t.size() && t[i] == '"') {
            read_string(value);
        } else {
            while (i < t.size() && t[i] != ',' && t[i] != '}' && t[i] != '\n') value += t[i++];
            while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) value.pop_back();
        }
        out[key] = value;
    }
    return out;
}

std::string file_sha256(const fs::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    rom::Sha256 h;
    std::vector<std::uint8_t> buf(1u << 20);
    while (f) {
        f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        const auto n = static_cast<std::size_t>(f.gcount());
        if (n == 0) break;
        h.update({buf.data(), n});
    }
    return rom::to_hex(h.finish());
}

namespace {
std::string upper(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::toupper(c)); });
    return s;
}
std::string read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}
} // namespace

BuildCheck check_build(const fs::path& work, std::string_view rom_sha1, bool verify_hash) {
    BuildCheck r;
    std::error_code ec;
    if (!fs::exists(work, ec)) {
        r.detail = "Not built yet.";
        return r;
    }
    const auto info_path = work / "bisr_build.json";
    if (!fs::exists(info_path, ec)) {
        r.status = BuildStatus::Incomplete;
        r.detail = "A previous build did not finish. Build again.";
        return r;
    }
    const auto info = parse_flat_json(read_file(info_path));
    auto get = [&](const char* k) {
        auto it = info.find(k);
        return it == info.end() ? std::string() : it->second;
    };
    r.exe = work / fs::path(get("exe").empty() ? "build/pc/bis_pc.exe" : get("exe"));
    r.extract = work / fs::path(get("extract").empty() ? "extract/eur" : get("extract"));
    if (upper(get("rom_sha1")) != upper(std::string(rom_sha1))) {
        r.status = BuildStatus::Damaged;
        r.detail = "The build belongs to a different ROM. Build again.";
        return r;
    }
    if (!fs::exists(r.exe, ec) || !fs::exists(r.exe.parent_path() / "SDL3.dll", ec)) {
        r.status = BuildStatus::Damaged;
        r.detail = "The game program is missing. Build again.";
        return r;
    }
    if (!fs::exists(r.extract / "arm9" / "arm9.bin", ec)) {
        r.status = BuildStatus::Damaged;
        r.detail = "The extracted game data is missing. Build again.";
        return r;
    }
    if (verify_hash && upper(get("exe_sha256")) != file_sha256(r.exe)) {
        r.status = BuildStatus::Damaged;
        r.detail = "The game program was changed or damaged. Build again.";
        return r;
    }
    if (std::atoi(get("format").c_str()) < kBuildFormat) {
        r.status = BuildStatus::Incomplete;
        r.detail = "Made by an older BISR; its game program does not understand the current settings. Click BUILD GAME again.";
        return r;
    }
    if (get("bisr") != kVersion) {
        r.status = BuildStatus::Outdated;
        r.detail = "Built by another BISR version (" + (get("bisr").empty() ? std::string("unknown") : get("bisr")) +
                   "). It can be played; building again is recommended.";
        return r;
    }
    r.status = BuildStatus::Ready;
    r.detail = "Ready to play.";
    return r;
}

const char* to_string(BuildStatus s) {
    switch (s) {
    case BuildStatus::None: return "Not built";
    case BuildStatus::Incomplete: return "Incomplete";
    case BuildStatus::Damaged: return "Damaged";
    case BuildStatus::Outdated: return "Built (older version)";
    case BuildStatus::Ready: return "Ready";
    }
    return "?";
}

// ---------------------------------------------------------------- home screen (BISR 0.2.8)

bool rom_buildable(const rom::RomReport* r) {
    return r && r->error.empty() && r->id.profile && r->id.profile->playable &&
           (r->id.status == rom::RomStatus::Supported || r->id.status == rom::RomStatus::AlternateDump);
}

HomeState home_state(const HomeInput& in) {
    HomeState s;
    const bool busy = in.hashing || in.building || in.downloading;
    s.can_select = !busy;
    s.can_cancel = in.building;
    auto chip = [&](std::string label, ChipTone tone) { s.chips.push_back({std::move(label), tone}); };

    if (in.hashing) {
        chip("Checking ROM", ChipTone::Info);
        s.headline = "Checking your ROM";
        s.next_step = "Reading the file and computing its checksums. This takes a few seconds.";
        return s;
    }
    const rom::RomReport* r = in.rom;
    if (!r) {
        chip("No ROM selected", ChipTone::Info);
        s.headline = "Select your ROM";
        s.next_step = "Click SELECT ROM or drop your own Bowser's Inside Story ROM (.nds) onto this window. "
                      "BISR only reads it.";
        return s;
    }
    if (!r->error.empty() || r->id.status == rom::RomStatus::Invalid) {
        chip("Invalid ROM", ChipTone::Bad);
        s.headline = "This file cannot be used";
        s.next_step = r->error.empty() ? r->id.reason : r->error;
        return s;
    }
    if (r->id.status == rom::RomStatus::Unknown) {
        chip("Not Bowser's Inside Story", ChipTone::Bad);
        s.headline = "This is another game";
        s.next_step = r->id.reason;
        return s;
    }
    const auto* p = r->id.profile;
    chip(std::string("ROM recognised") + (p ? ": " + std::string(p->region) : std::string()), ChipTone::Good);
    if (!rom_buildable(r)) {
        chip("Not supported yet", ChipTone::Bad);
        s.headline = "Recognised, but BISR cannot build it";
        s.next_step = r->id.reason;
        return s;
    }
    if (r->id.status == rom::RomStatus::Supported) chip("Supported", ChipTone::Good);
    else chip("Code checked during build", ChipTone::Warn);
    if (!p->tested_in_game) chip("Untested in game", ChipTone::Warn);

    const bool built = in.build == BuildStatus::Ready || in.build == BuildStatus::Outdated;
    s.rebuild = built;
    s.can_build = !busy && !in.game_running;
    s.can_play = built && !busy && !in.game_running;
    if (in.building) {
        chip("Building", ChipTone::Info);
        s.headline = "Building the PC version";
        s.next_step = "This takes a few minutes and happens once per ROM. You can cancel at any time.";
    } else if (in.downloading) {
        chip("Downloading compiler", ChipTone::Info);
        s.headline = "Getting the compiler";
        s.next_step = "Downloading and checking w64devkit; the build continues afterwards.";
    } else if (in.last_build_failed && !built) {
        chip("Build failed", ChipTone::Bad);
        s.headline = "The build did not finish";
        s.next_step = "The reason is shown under Build and in the log. Fix it and click BUILD GAME again.";
    } else if (!built) {
        chip("Build required", ChipTone::Warn);
        s.headline = "Ready to build";
        s.next_step = "Click BUILD GAME. BISR translates the game from your ROM on this PC (a few minutes, once).";
    } else {
        chip("Build completed", ChipTone::Good);
        if (in.build == BuildStatus::Outdated) chip("Rebuild recommended", ChipTone::Warn);
        chip("Game ready", ChipTone::Good);
        s.headline = in.game_running ? "The game is running" : "Ready to play";
        if (in.save && in.save->exists)   // BISR 0.2.9
            chip(in.save->size == kSaveSize ? "Save file found" : "Save file size unexpected",
                 in.save->size == kSaveSize ? ChipTone::Good : ChipTone::Warn);
        s.next_step = in.game_running ? "Close the game window to return here. Save in the game's menu: BISR writes "
                                        "the save file a moment later and shows a message if that fails."
                      : in.build == BuildStatus::Outdated
                          ? "Click PLAY. Rebuilding with this BISR version is recommended."
                          : "Click PLAY.";
    }
    if (in.game_running) chip("Game running", ChipTone::Info);
    if (!p->tested_in_game && !in.building) {
        // BISR 0.3.0: the owner ran the USA build for ~5 minutes (0.2.9); still far from tested
        s.next_step += " The " + std::string(p->region) + " release has only had a short play test with BISR "
                       "(not fully tested in game): please report what works and what does not.";
    }
    return s;
}

// ---------------------------------------------------------------- build steps

const std::vector<Stage>& build_stages() {
    static const std::vector<Stage> s{
        {"verify", "ROM verification"},
        {"tools", "Toolchain verification"},
        {"extract", "Extraction"},
        {"disasm", "Disassembly"},
        {"recomp", "Recompilation (ARM to C)"},
        {"compile", "Native compilation"},
        {"link", "Linking"},
        {"check", "Verification"},
    };
    return s;
}

int stage_index(std::string_view id) {
    const auto& s = build_stages();
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i].id == id) return static_cast<int>(i);
    }
    return -1;
}

SetupEvent parse_setup_line(std::string_view line) {
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.remove_suffix(1);
    SetupEvent e;
    e.text = std::string(line);
    if (line.rfind("stage ", 0) == 0) {
        e.kind = SetupEvent::Stage;
        e.stage = std::string(line.substr(6));
    } else if (line.rfind("progress ", 0) == 0) {
        const auto rest = line.substr(9);
        const auto sp = rest.find(' ');
        try {
            e.value = std::stod(std::string(rest.substr(0, sp)));
            e.kind = SetupEvent::Progress;
            e.text = sp == std::string_view::npos ? std::string() : std::string(rest.substr(sp + 1));
        } catch (...) {
            e.kind = SetupEvent::Text;
        }
    } else if (line.rfind("error: ", 0) == 0) {
        e.kind = SetupEvent::Error;
        e.text = std::string(line.substr(7));
    }
    return e;
}

// ---------------------------------------------------------------- settings

const std::vector<Setting>& settings_schema() {
    static const std::vector<Setting> s{
        {"scale", "Window size", "Initial size; reduced automatically if it does not fit the screen.",
         {{"2", "2x"}, {"1", "1x"}, {"3", "3x"}, {"4", "4x"}}, "Display"},
        {"fullscreen", "Start in fullscreen", "F11 switches while playing.", {{"0", "Off"}, {"1", "On"}}, "Display"},
        // BISR 0.2.4: Immersive 16:9 is the default for new installs (existing settings.ini keep theirs)
        {"layout", "Screens", "Immersive: main screen large in 16:9, the other one as an overlay when needed.",
         {{"immersive", "Immersive 16:9"}, {"vertical", "Original DS"}, {"horizontal", "Side by side"},
          {"overlay", "Main + overlay"}, {"top", "Main screen only"}, {"bottom", "Bottom screen only"}},
         "Display"},
        {"overlay", "Second screen overlay", "Immersive: Auto shows it while you use the touch screen. F9 toggles.",
         {{"auto", "Auto"}, {"always", "Always"}, {"never", "Never"}}, "Display"},
        {"overlay_pos", "Overlay position", "Corner of the second screen in the 16:9 layouts.",
         {{"bottom-right", "Bottom right"}, {"bottom-left", "Bottom left"}, {"top-right", "Top right"},
          {"top-left", "Top left"}}, "Display"},
        {"overlay_size", "Overlay size", "Height of the second screen as a share of the window height.",
         {{"30", "30 %"}, {"20", "20 %"}, {"25", "25 %"}, {"35", "35 %"}, {"40", "40 %"}, {"50", "50 %"}}, "Display"},
        {"overlay_opacity", "Overlay opacity", "Lower values let the main screen show through.",
         {{"90", "90 %"}, {"100", "100 %"}, {"75", "75 %"}, {"60", "60 %"}, {"40", "40 %"}}, "Display"},
        {"backdrop", "Side backdrop", "Immersive: blurred, darkened copy of the main screen instead of black bars.",
         {{"1", "On"}, {"0", "Off (black)"}}, "Display"},
        {"swap", "Swap screens", "F10 swaps while playing.", {{"0", "Off"}, {"1", "On"}}, "Display"},
        {"integer", "Integer scaling", "Whole-number scaling only (sharpest, may leave borders).",
         {{"0", "Off"}, {"1", "On"}}, "Display"},
        {"filter", "Pixel filter", "Sharp keeps the original pixels.", {{"sharp", "Sharp"}, {"smooth", "Smooth"}},
         "Display"},
        {"volume", "Volume", "Sound volume.",
         {{"100", "100 %"}, {"80", "80 %"}, {"60", "60 %"}, {"40", "40 %"}, {"20", "20 %"}, {"0", "Muted"}}, "Sound"},
        {"text_speed", "Text speed", "Dialogue only; the game itself keeps its speed.",
         {{"1", "Original"}, {"1.5", "1.5x"}, {"2", "2x"}, {"instant", "Instant"}}},
        {"ff_speed", "Fast forward speed", "Hold Tab while playing.", {{"3", "3x"}, {"2", "2x"}, {"4", "4x"}}},
        {"ff_mode", "Fast forward key", "Hold Tab, or press Tab to switch on and off.",
         {{"hold", "Hold"}, {"toggle", "Toggle"}}},
        {"pad_layout", "Controller buttons", "Position: like the DS (Xbox B = DS A). Label: by printed name.",
         {{"position", "By position"}, {"label", "By label"}}, "Controller"},
        {"stylus_speed", "Stylus speed", "Controller stylus cursor speed (R3 switches stylus mode).",
         {{"4", "Normal"}, {"2", "Slow"}, {"3", "Medium"}, {"6", "Fast"}, {"8", "Very fast"}},
         "Touchscreen"},
        {"stylus_precise", "Stylus precision", "Fine: small stick movements move the cursor slowly.",
         {{"1", "Fine"}, {"0", "Linear"}}, "Touchscreen"},
        {"touch_assist", "Touch assists", "Stylus mode: X taps rapidly, Y draws circles at the cursor.",
         {{"1", "On"}, {"0", "Off"}}, "Touchscreen"},
        {"cursor", "Stylus cursor", "Auto: shown in stylus mode and for 2 s after it moved.",
         {{"auto", "Auto"}, {"always", "Always"}, {"never", "Never"}}, "Touchscreen"},
        {"hints", "On-screen hints", "Short control hints in stylus mode and when the game wants the microphone.",
         {{"1", "On"}, {"0", "Off"}}, "Touchscreen"},
        {"language", "Language", "Game text language, for releases with several languages (the European one has five). "
                                 "Takes effect when the game starts.",
         {{"english", "English"}, {"french", "Fran\xC3\xA7" "ais"}, {"german", "Deutsch"}, {"italian", "Italiano"},
          {"spanish", "Espa\xC3\xB1" "ol"}}},
        {"vsync", "VSync", "Sync the picture to the monitor (no tearing). Off: paced by the sound.",
         {{"0", "Off"}, {"1", "On"}}, "Display"},
        {"show_fps", "Show FPS", "Game rate, drawn frames, frame time; sound queue, delay, underruns (F8). "
                                 "The game always runs at the DS rate (59.8 Hz).",
         {{"1", "On"}, {"0", "Off"}}},
        {"audio_buffer", "Sound buffer", "Larger = fewer crackles on a slow PC, slightly more sound delay.",
         {{"8", "Normal (135 ms)"}, {"5", "Small (85 ms)"}, {"12", "Large (200 ms)"}, {"16", "Very large (270 ms)"}},
         "Sound"},
        {"audio_interp", "Sound interpolation", "Original: like the DS. Smooth: softer high tones, slightly "
                                                "different sound.",
         {{"0", "Original (DS)"}, {"1", "Smooth"}}, "Sound"},
        {"card_delay", "Accurate card timing", "Off brings back the old behaviour where a new game stays black.",
         {{"2048", "On"}, {"0", "Off"}}},
    };
    return s;
}

const std::vector<std::string_view>& settings_sections() {
    // BISR 0.2.8: one page each in the launcher's navigation
    static const std::vector<std::string_view> s{"Display", "Touchscreen", "Controller", "Sound", "Advanced"};
    return s;
}

namespace {
const Setting* find_setting(std::string_view key) {
    for (const auto& s : settings_schema()) {
        if (s.key == key) return &s;
    }
    return nullptr;
}
} // namespace

std::string Settings::get(std::string_view key) const {
    if (auto it = values_.find(key); it != values_.end()) return it->second;
    const auto* s = find_setting(key);
    return s && !s->choices.empty() ? std::string(s->choices.front().first) : std::string();
}

void Settings::set(std::string_view key, std::string_view value) {
    const auto* s = find_setting(key);
    if (!s) return;
    for (const auto& c : s->choices) {
        if (c.first == value) {
            values_[std::string(key)] = std::string(value);
            return;
        }
    }
}

std::string Settings::to_ini() const {
    std::string out = "# BISR settings\n";
    for (const auto& s : settings_schema()) out += std::string(s.key) + "=" + get(s.key) + "\n";
    return out;
}

Settings Settings::from_ini(std::string_view text) {
    Settings st;
    std::istringstream in{std::string(text)};
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        st.set(line.substr(0, eq), line.substr(eq + 1));
    }
    return st;
}

std::vector<std::string> Settings::game_args() const {
    std::vector<std::string> a{"--scale", get("scale"), "--filter", get("filter"), "--volume", get("volume"),
                               "--ff-speed", get("ff_speed"), "--ff-mode", get("ff_mode"),
                               "--pad-layout", get("pad_layout"), "--card-delay", get("card_delay")};
    a.emplace_back("--text-speed");
    a.push_back(get("text_speed"));
    a.emplace_back("--layout");
    a.push_back(get("layout"));
    a.emplace_back("--language");
    a.push_back(get("language"));
    a.emplace_back("--audio-buffer");
    a.push_back(get("audio_buffer"));
    a.emplace_back("--audio-interp");   // BISR 0.2.5
    a.push_back(get("audio_interp"));
    // BISR 0.2.4: display and touchscreen options
    for (const char* k : {"overlay", "overlay_pos", "overlay_size", "overlay_opacity", "backdrop", "stylus_speed",
                          "stylus_precise", "touch_assist", "cursor", "hints"}) {
        std::string opt = std::string("--") + k;
        for (auto& ch : opt) {
            if (ch == '_') ch = '-';
        }
        a.push_back(std::move(opt));
        a.push_back(get(k));
    }
    if (get("vsync") == "1") a.emplace_back("--vsync");
    if (get("show_fps") == "0") a.emplace_back("--hide-fps");
    if (get("swap") == "1") a.emplace_back("--swap-screens");
    if (get("integer") == "1") a.emplace_back("--integer-scale");
    if (get("fullscreen") == "1") a.emplace_back("--fullscreen");
    return a;
}

std::vector<std::string> play_command_args(const BuildCheck& build, const fs::path& rom, const fs::path& save_file,
                                           const Settings& s) {
    std::vector<std::string> a{path_utf8(build.extract), "--rom", path_utf8(rom), "--save", path_utf8(save_file)};
    for (auto& x : s.game_args()) a.push_back(std::move(x));
    return a;
}

// ---------------------------------------------------------------- tools

fs::path devkit_download_dir(const Paths& paths) {
    return paths.data / "toolchain" / ("w64devkit-" + std::string(kDevkit.version));
}

fs::path devkit_dir(const Paths& paths) {
    std::error_code ec;
    const auto bundled = paths.install / "tools" / "w64devkit";
    if (fs::exists(bundled / "bin" / "gcc.exe", ec)) return bundled;
    return devkit_download_dir(paths) / "w64devkit";
}

std::vector<ToolCheck> check_toolchain(const fs::path& install, bool verify_hashes, const fs::path& devkit) {
    std::vector<ToolCheck> out;
    std::error_code ec;
    auto need = [&](const std::string& name, const fs::path& p) {
        ToolCheck c{name, fs::exists(install / p, ec), {}};
        c.detail = c.ok ? p.generic_string() : "missing: " + p.generic_string();
        out.push_back(std::move(c));
    };
    need("Recompiler", "recomp/setup_game.py");
    need("Recompiler profile (Europe)", "config/eur/arm9/config.yaml");
    need("Recompiler profile (USA, untested in game)", "config/usa/arm9/config.yaml");   // BISR 0.2.8
    need("Python", "tools/python/python.exe");
    need("dsd", "tools/dsd.exe");
    need("Ninja", "tools/ninja.exe");
    {
        ToolCheck c{"GCC (w64devkit " + std::string(kDevkit.version) + ")", fs::exists(devkit / "bin" / "gcc.exe", ec), {}};
        c.detail = c.ok ? path_utf8(devkit) : "not downloaded yet (" + path_utf8(devkit) + ")";
        c.download = !c.ok;
        out.push_back(std::move(c));
    }
    bool sdl = false;
    if (fs::exists(install / "tools", ec)) {
        for (const auto& d : fs::directory_iterator(install / "tools", ec)) {
            if (d.path().filename().string().rfind("SDL3-", 0) == 0 &&
                fs::exists(d.path() / "x86_64-w64-mingw32" / "include" / "SDL3" / "SDL.h", ec)) {
                sdl = true;
            }
        }
    }
    out.push_back({"SDL3 (MinGW)", sdl, sdl ? "tools/SDL3-*" : "missing: tools/SDL3-*/x86_64-w64-mingw32"});

    const auto manifest = install / "tools" / "manifest.txt";
    if (fs::exists(manifest, ec)) {
        std::istringstream in(read_file(manifest));
        std::string line;
        std::size_t files = 0, missing = 0, bad = 0;
        std::string first_problem;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.size() < 67 || line[0] == '#') continue;
            const std::string hash = line.substr(0, 64);
            const fs::path rel = utf8_path(line.substr(66));
            ++files;
            const auto p = install / rel;
            if (!fs::exists(p, ec)) {
                ++missing;
                if (first_problem.empty()) first_problem = "missing " + path_utf8(rel);
            } else if (verify_hashes && upper(hash) != file_sha256(p)) {
                ++bad;
                if (first_problem.empty()) first_problem = "changed " + path_utf8(rel);
            }
        }
        ToolCheck c{"Bundled files", missing == 0 && bad == 0 && files > 0, {}};
        c.detail = std::to_string(files) + " files" + (verify_hashes ? ", hashes checked" : "") +
                   (first_problem.empty() ? "" : "; " + std::to_string(missing) + " missing, " +
                                                     std::to_string(bad) + " changed (" + first_problem + ")");
        out.push_back(std::move(c));
    }
    return out;
}

bool all_ok(const std::vector<ToolCheck>& checks) {
    return std::all_of(checks.begin(), checks.end(), [](const ToolCheck& c) { return c.ok; });
}

bool only_downloads_missing(const std::vector<ToolCheck>& checks) {
    bool any = false;
    for (const auto& c : checks) {
        if (c.ok) continue;
        if (!c.download) return false;
        any = true;
    }
    return any;
}

// ---------------------------------------------------------------- saves

SaveSnapshot snapshot_save(const fs::path& save) {
    SaveSnapshot s;
    std::error_code ec;
    if (!fs::is_regular_file(save, ec)) return s;
    s.exists = true;
    s.size = fs::file_size(save, ec);
    if (ec) s.size = 0;
    s.mtime = fs::last_write_time(save, ec);
    return s;
}

std::string describe_save(const SaveSnapshot& s) {
    if (!s.exists) return "No save file yet. The game creates it the first time it starts.";
    if (s.size == kSaveSize) return "Save file present (8 KiB).";
    return "The save file has " + std::to_string(s.size) + " bytes instead of " + std::to_string(kSaveSize) +
           ". The game may not accept it; older copies are in saves\\backups.";
}

std::string game_end_message(int exit_code, const SaveSnapshot& before, const SaveSnapshot& after) {
    const bool changed = after.exists && (!before.exists || before.size != after.size || before.mtime != after.mtime);
    // BISR 0.3.0: a Windows exception ends the process with its code (0xC0000005 ...)
    if ((static_cast<unsigned>(exit_code) & 0xF0000000u) == 0xC0000000u) {
        char code[16];
        std::snprintf(code, sizeof code, "0x%08X", static_cast<unsigned>(exit_code));
        return std::string("The game crashed (Windows exception ") + code + "). " +
               (changed ? "The save file was written during this session. " : "") +
               "BISR keeps the last good save. Please report logs\\game.log and the crash dump "
               "logs\\bisr-crash-*.dmp (the dump contains the game's memory, share it only if you want to).";
    }
    switch (exit_code) {
    case 0:
        return changed ? "Game closed. The save file was written during this session."
                       : "Game closed. The save file was not changed (the game did not save in this session).";
    case 5:
        return "The game could NOT write your save file: progress saved in the game during this session is "
               "not stored. See logs\\game.log (lines with [save]) for the reason; check that the data folder "
               "is not read-only and that no other program is blocking it.";
    case 2:
        return "The game program did not accept its start options (exit code 2). Click REBUILD GAME; "
               "if it happens again, please report logs\\game.log.";
    case 3: return "The game window could not be opened (exit code 3). See logs\\game.log.";
    case 4: return "The game could not read the ROM file (exit code 4). Select the ROM again and click PLAY.";
    default:
        return "The game stopped with code " + std::to_string(exit_code) +
               (changed ? ". The save file was written during this session." : ".") +
               " Please report logs\\game.log (it contains no game data).";
    }
}

std::string save_verdict(std::string_view log) {
    static constexpr std::string_view key = "[save] result: ";
    const auto pos = log.rfind(key);
    if (pos == std::string_view::npos) return {};
    auto line = log.substr(pos + key.size());
    line = line.substr(0, line.find_first_of("\r\n"));
    return std::string(line);
}

fs::path backup_save(const fs::path& save_file, std::string_view stamp, std::size_t keep) {
    std::error_code ec;
    if (!fs::exists(save_file, ec) || fs::file_size(save_file, ec) == 0) return {};
    const auto dir = save_file.parent_path() / "backups";
    fs::create_directories(dir, ec);
    std::vector<fs::path> existing;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        if (e.path().extension() == ".sav") existing.push_back(e.path());
    }
    std::sort(existing.begin(), existing.end());
    const std::string current = read_file(save_file);
    if (!existing.empty() && read_file(existing.back()) == current) return {};
    const auto target = dir / ("bis-" + std::string(stamp) + ".sav");
    const auto tmp = dir / ("bis-" + std::string(stamp) + ".tmp");
    {
        std::ofstream o(tmp, std::ios::binary);
        o.write(current.data(), static_cast<std::streamsize>(current.size()));
        if (!o) return {};
    }
    fs::rename(tmp, target, ec);
    if (ec) return {};
    existing.push_back(target);
    std::sort(existing.begin(), existing.end());
    while (existing.size() > keep) {
        fs::remove(existing.front(), ec);
        existing.erase(existing.begin());
    }
    return target;
}

std::string path_utf8(const fs::path& p) {
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

fs::path utf8_path(std::string_view s) { return fs::path(std::u8string(s.begin(), s.end())); }

std::string quote_windows_arg(std::string_view arg) {
    if (!arg.empty() && arg.find_first_of(" \t\n\v\"") == std::string_view::npos) return std::string(arg);
    std::string out = "\"";
    std::size_t backslashes = 0;
    for (char c : arg) {
        if (c == '\\') {
            ++backslashes;
        } else if (c == '"') {
            out.append(backslashes * 2 + 1, '\\');
            out += '"';
            backslashes = 0;
        } else {
            out.append(backslashes, '\\');
            out += c;
            backslashes = 0;
        }
    }
    out.append(backslashes * 2, '\\');
    out += '"';
    return out;
}

} // namespace bisr::launcher
