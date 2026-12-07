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

#include "bisr/rom/profiles.h"

namespace bisr::launcher {

namespace fs = std::filesystem;

inline constexpr std::string_view kVersion = "0.3.3-preview";
// bisr_build.json "format": 2 = takes --rom; 3 = takes --language/--audio-buffer/--vsync/--hide-fps;
// 4 = immersive 16:9 layouts, --overlay*, --backdrop, controller stylus options (0.2.4);
// 5 = --audio-interp, sound effects (LFO/portamento/sweep), crash-safe saves, UTF-8 paths (0.2.5);
// 6 = --devkit (downloaded compiler), corrected sound effects, master volume, F8 sound line (0.2.6);
// 7 = sound driver memory-safety and accuracy fixes, saves written sooner, frontend fixes (0.2.7);
// 8 = one build per release (profile eur/usa, extract/<release>) (0.2.8).
// 9 = checked saves and save notices, 2D frame timing and renderer, DS mixer level (0.2.9).
// 10 = indirect calls into functions dsd merged, computed jumps via a register, crash report (0.3.0).
inline constexpr int kBuildFormat = 15;   // must equal setup_game.py BUILD_FORMAT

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

// ---------------------------------------------------------------- home screen (BISR 0.2.8)
// What the home page shows: status chips, one headline, the next step, and which actions are
// possible. Pure logic, so every combination is unit-tested.
enum class ChipTone { Good, Warn, Bad, Info };
struct StatusChip {
    std::string label;
    ChipTone tone;
};
struct HomeInput {
    const rom::RomReport* rom = nullptr;   // null: no ROM selected (yet)
    bool hashing = false, building = false, downloading = false, game_running = false;
    bool last_build_failed = false;        // the last build in this session failed or was cancelled
    BuildStatus build = BuildStatus::None;
    const struct SaveSnapshot* save = nullptr;   // BISR 0.2.9: save file of this release, if known
};
struct HomeState {
    std::vector<StatusChip> chips;
    std::string headline;   // e.g. "Ready to play"
    std::string next_step;  // one sentence: what to do now
    bool can_select = false, can_build = false, can_play = false, can_cancel = false;
    bool rebuild = false;   // label the build button "REBUILD"
};
bool rom_buildable(const rom::RomReport* rom);   // supported or alternate dump of a playable release
HomeState home_state(const HomeInput& in);

// ---------------------------------------------------------------- settings
struct Setting {
    std::string_view key, label, help;
    std::vector<std::pair<std::string_view, std::string_view>> choices;   // value, label; first = default
    std::string_view section = "Advanced";   // page in the launcher (BISR 0.2.8: navigation pages)
};
// the settings pages, in navigation order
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
    bool download = false;   // BISR 0.2.6: missing, but BISR.exe can download it
};

// BISR 0.2.6: the C compiler (w64devkit: GCC, binutils, Mingw-w64) is not part of the package.
// BISR.exe downloads this exact file from the project's official release on the first build,
// checks its SHA-256 and extracts it into the data folder. Not redistributing it means BISR
// does not convey GPL-licensed binaries (see docs/LEGAL.md). Must match scripts/windows_tools.json.
struct DevkitSpec {
    std::string_view version, url, sha256, file_name;
    std::uint64_t size;
};
inline constexpr DevkitSpec kDevkit{
    "2.11.0",
    "https://github.com/skeeto/w64devkit/releases/download/v2.11.0/w64devkit-x64-2.11.0.7z.exe",
    "54c2bb9962e8a30c8270e34c5efc3d5fee579f53087fa7d435b95fbba2af7b2b",
    "w64devkit-x64-2.11.0.7z.exe",
    68801240,
};
// The w64devkit folder (contains bin/gcc.exe): <install>/tools/w64devkit if a developer put one
// there, else <data>/toolchain/w64devkit-<version>/w64devkit (where BISR.exe extracts it).
fs::path devkit_dir(const Paths& paths);
fs::path devkit_download_dir(const Paths& paths);   // <data>/toolchain/w64devkit-<version>

// Checks the build tools. With tools/manifest.txt ("<sha256>  <path>" lines, written when
// the package is made) every listed file must exist; verify_hashes also compares every hash.
// The compiler is looked for in `devkit` (see devkit_dir); its check has download = true when
// it is missing, so the window can offer to download it.
std::vector<ToolCheck> check_toolchain(const fs::path& install, bool verify_hashes, const fs::path& devkit);
bool all_ok(const std::vector<ToolCheck>& checks);
// BISR 0.2.6: everything is there except tools BISR.exe can download
bool only_downloads_missing(const std::vector<ToolCheck>& checks);

// ---------------------------------------------------------------- saves
// BISR 0.2.9: what the save file looked like before and after a game session, so BISR.exe can
// say whether the game saved (instead of always "your progress is saved").
inline constexpr std::uintmax_t kSaveSize = 8192;   // the game's 64-kbit EEPROM
struct SaveSnapshot {
    bool exists = false;
    std::uintmax_t size = 0;
    fs::file_time_type mtime{};
};
SaveSnapshot snapshot_save(const fs::path& save);
std::string describe_save(const SaveSnapshot& s);
// Status line after the game process ended (exit code of the game).
std::string game_end_message(int exit_code, const SaveSnapshot& before, const SaveSnapshot& after);
// BISR 0.2.10: the game's own save verdict from game.log (the last "[save] result: ..." line),
// e.g. "the game did not try to save in this session (no backupWrite call)". Empty if none.
std::string save_verdict(std::string_view game_log);

// Copies the save into <saves>/backups/bis-<stamp>.sav unless the newest backup is identical,
// then keeps only the newest `keep` backups. Returns the new backup, or empty if none was made.
fs::path backup_save(const fs::path& save_file, std::string_view stamp, std::size_t keep = 10);

// UTF-8 conversions that work the same on Windows (wide paths) and elsewhere.
std::string path_utf8(const fs::path& p);
fs::path utf8_path(std::string_view s);

// Quotes one argument for a Windows command line (CommandLineToArgvW rules).
std::string quote_windows_arg(std::string_view arg);

// ---------------------------------------------------------------- diagnostics (BISR 0.3.2)
std::string_view git_commit();   // short commit of the sources BISR.exe was built from ("unknown" if not known)
bool valid_log_level(std::string_view level);   // normal, detailed, trace (lower case)
// The log level for the next game start: BISR.exe --log-level > BIS_LOG_LEVEL > the setting.
// Invalid values are ignored (the next source is used).
std::string effective_log_level(std::string_view cli, std::string_view env, const Settings& s);
// BISR.exe --diagnostic-snapshot: the file the running game polls for (see port/recomp/runtime/diag.h)
fs::path snapshot_request_file(const Paths& paths);

// Text that must not leave the PC in a diagnostic report, longest first, each with its placeholder.
struct PrivacyWords {
    std::vector<std::pair<std::string, std::string>> words;   // (text, placeholder)
};
// data -> <DATA>, install -> <INSTALL>, rom folder -> <ROM_FOLDER>, home -> <HOME>, user -> <USER>
PrivacyWords make_privacy_words(const Paths& paths, const fs::path& home, std::string_view user,
                                const fs::path& rom_folder);
// Replaces every occurrence (case-insensitive; '\' and '/' count as the same) with its placeholder.
std::string privacy_filter(std::string_view text, const PrivacyWords& w);

// A ZIP archive without compression ("stored"), UTF-8 names. Enough for text logs; no dependency.
struct ZipEntry {
    std::string name;
    std::string data;
};
std::string zip_store(const std::vector<ZipEntry>& entries, std::uint16_t dos_time = 0, std::uint16_t dos_date = 0x21);

// Which files of the log folder go into the report: text logs, summaries and crash reports.
// Never minidumps (*.dmp hold the game's memory), never anything else.
bool report_includes_log(std::string_view file_name);

struct ReportInfo {
    std::string os, cpu_arch, log_level, game, rom_sha1;   // filled by the caller (BISR.exe or a test)
    fs::path save_file;   // its size and CRC-32 are reported, never its contents
    fs::path build_info;  // bisr_build.json of the current build (optional)
    std::vector<std::string> notes;   // extra lines (e.g. the last status of the launcher)
};
struct ReportResult {
    bool ok = false;
    std::string error;
    std::vector<std::string> files;     // names inside the ZIP
    std::vector<std::string> skipped;   // log files left out, with the reason
};
// Builds the diagnostic ZIP at out_zip: report_info.txt plus the filtered log folder.
ReportResult export_diagnostic_report(const Paths& paths, const ReportInfo& info, const fs::path& out_zip,
                                      const PrivacyWords& privacy, std::uintmax_t max_file_bytes = 32u << 20);

} // namespace bisr::launcher
