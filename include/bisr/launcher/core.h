#pragma once
// BISR launcher logic without any user interface, so it can be unit-tested on every platform.
// The Windows window (src/launcher/win32_main.cpp) only calls into this.

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bisr::launcher {

namespace fs = std::filesystem;

inline constexpr std::string_view kVersion = "0.2.5-preview";
// bisr_build.json "format": 2 = takes --rom; 3 = takes --language/--audio-buffer/--vsync/--hide-fps;
// 4 = immersive 16:9 layouts, --overlay*, --backdrop, controller stylus options (0.2.4);
// 5 = --audio-interp, sound effects (LFO/portamento/sweep), crash-safe saves, UTF-8 paths (0.2.5).
inline constexpr int kBuildFormat = 5;

// ---------------------------------------------------------------- folders
// install: where BISR.exe, tools/, config/ and recomp/ are (may be read-only, e.g. Program Files).
// data:    everything BISR writes: builds made from the ROM, saves, logs, settings.
//          <install>/data when <install>/portable.txt exists, else <local app data>/BISR.
struct Paths {
    fs::path install;
    fs::path data;
    bool portable = false;

    fs::path work_for(std::string_view profile, std::string_view rom_sha1) const;   // builds/<profile>-<sha1[0:12]>
    fs::path saves_for(std::string_view profile) const;                            // saves/<profile>
    fs::path save_file(std::string_view profile) const { return saves_for(profile) / "bis.sav"; }
    fs::path logs() const { return data / "logs"; }
    fs::path settings_file() const { return data / "settings.ini"; }
};

Paths resolve_paths(const fs::path& install, const std::optional<fs::path>& local_app_data);

// ---------------------------------------------------------------- build cache
enum class BuildStatus {
    None,         // never built for this ROM
    Incomplete,   // a build was started but did not finish (interrupted or failed)
    Damaged,      // finished once, but files are missing or the program does not match its hash
    Outdated,     // made by another BISR version; playable, but a rebuild is recommended
    Ready,
};

struct BuildCheck {
    BuildStatus status = BuildStatus::None;
    std::string detail;
    fs::path exe;        // the game program
    fs::path extract;    // extracted game data the program needs
};

// verify_hash: also compare the program's SHA-256 with the one recorded after the build.
BuildCheck check_build(const fs::path& work, std::string_view rom_sha1, bool verify_hash);
const char* to_string(BuildStatus s);

// Reads "key": "value" / "key": number from a flat JSON object (enough for bisr_build.json).
std::map<std::string, std::string> parse_flat_json(std::string_view text);

std::string file_sha256(const fs::path& path);   // uppercase hex, empty if unreadable

// ---------------------------------------------------------------- build steps
struct Stage {
    std::string_view id;      // as printed by setup_game.py ("stage <id>")
    std::string_view label;   // shown in the window
};
const std::vector<Stage>& build_stages();
int stage_index(std::string_view id);   // -1 if unknown

struct SetupEvent {
    enum Kind { Text, Stage, Progress, Error } kind = Text;
    std::string stage;   // Stage
    double value = 0;    // Progress, 0..1
    std::string text;    // Progress text, Error message, or the raw line
};
SetupEvent parse_setup_line(std::string_view line);

// ---------------------------------------------------------------- settings
struct Setting {
    std::string_view key, label, help;
    std::vector<std::pair<std::string_view, std::string_view>> choices;   // value, label; first = default
    std::string_view section = "General";   // BISR 0.2.4: page in the settings window
};
// BISR 0.2.4: the settings window pages, in order
const std::vector<std::string_view>& settings_sections();
const std::vector<Setting>& settings_schema();

class Settings {
public:
    std::string get(std::string_view key) const;   // falls back to the schema default
    void set(std::string_view key, std::string_view value);   // ignored if not a valid choice
    std::string to_ini() const;
    static Settings from_ini(std::string_view text);
    std::vector<std::string> game_args() const;   // command-line options for the game program

private:
    std::map<std::string, std::string, std::less<>> values_;
};

// The arguments for starting the game.
std::vector<std::string> play_command_args(const BuildCheck& build, const fs::path& rom, const fs::path& save_file,
                                           const Settings& s);

// ---------------------------------------------------------------- tools
struct ToolCheck {
    std::string name;
    bool ok = false;
    std::string detail;
};

// Checks the bundled build tools. With tools/manifest.txt ("<sha256>  <path>" lines, written when
// the package is made) every listed file must exist; verify_hashes also compares every hash.
std::vector<ToolCheck> check_toolchain(const fs::path& install, bool verify_hashes);
bool all_ok(const std::vector<ToolCheck>& checks);

// ---------------------------------------------------------------- saves
// Copies the save into <saves>/backups/bis-<stamp>.sav unless the newest backup is identical,
// then keeps only the newest `keep` backups. Returns the new backup, or empty if none was made.
fs::path backup_save(const fs::path& save_file, std::string_view stamp, std::size_t keep = 10);

// UTF-8 conversions that work the same on Windows (wide paths) and elsewhere.
std::string path_utf8(const fs::path& p);
fs::path utf8_path(std::string_view s);

// Quotes one argument for a Windows command line (CommandLineToArgvW rules).
std::string quote_windows_arg(std::string_view arg);

} // namespace bisr::launcher
