#include <algorithm>
#include "bisr/launcher/core.h"
#include "test_framework.h"

#include <fstream>

using namespace bisr::launcher;

namespace {

fs::path fresh_dir(const char* name) {
    auto d = fs::temp_directory_path() / name;
    fs::remove_all(d);
    fs::create_directories(d);
    return d;
}

void write(const fs::path& p, const std::string& s) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << s;
}

std::string read(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

const std::string kSha = "5F35BFBF79A0947740795DD770D99E8EEA3AC85E";

// A finished build as setup_game.py leaves it (synthetic files, no game content).
fs::path make_build(const char* name, const std::string& tag, int format = kBuildFormat) {
    auto w = fresh_dir(name);
    write(w / "build/pc/bis_pc.exe", "not a real program");
    write(w / "build/pc/SDL3.dll", "x");
    write(w / "extract/eur/arm9/arm9.bin", "x");
    write(w / "bisr_build.json", "{\n  \"format\": " + std::to_string(format) + ",\n  \"bisr\": \"" + tag + "\",\n  \"rom_sha1\": \"" + kSha +
                                     "\",\n  \"exe\": \"build/pc/bis_pc.exe\",\n  \"exe_sha256\": \"" +
                                     file_sha256(w / "build/pc/bis_pc.exe") + "\",\n  \"seconds\": 95\n}\n");
    return w;
}

} // namespace

TEST_CASE("launcher: portable mode and data folders") {
    auto inst = fresh_dir("bisr_test_install");
    auto p = resolve_paths(inst, fs::path("/appdata"));
    CHECK(!p.portable);
    CHECK(p.data == fs::path("/appdata") / "BISR");
    CHECK(p.work_for("eur", kSha) == fs::path("/appdata") / "BISR" / "builds" / "eur-5f35bfbf79a0");
    CHECK(p.save_file("eur") == fs::path("/appdata") / "BISR" / "saves" / "eur" / "bis.sav");
    write(inst / "portable.txt", "");
    auto q = resolve_paths(inst, fs::path("/appdata"));
    CHECK(q.portable);
    CHECK(q.data == inst / "data");
    CHECK(resolve_paths(inst, std::nullopt).portable);
    fs::remove_all(inst);
}

TEST_CASE("launcher: flat JSON") {
    auto m = parse_flat_json("{ \"a\": \"x y\", \"n\": 42 , \"esc\": \"q\\\"q\", \"b\":true}");
    CHECK(m["a"] == "x y");
    CHECK(m["n"] == "42");
    CHECK(m["esc"] == "q\"q");
    CHECK(m["b"] == "true");
}

TEST_CASE("launcher: build cache states") {
    auto none = fs::temp_directory_path() / "bisr_test_no_build";
    fs::remove_all(none);
    CHECK(check_build(none, kSha, true).status == BuildStatus::None);

    auto w = make_build("bisr_test_build", std::string(kVersion));
    auto ok = check_build(w, kSha, true);
    CHECK(ok.status == BuildStatus::Ready);
    CHECK(ok.exe == w / "build/pc/bis_pc.exe");
    CHECK(ok.extract == w / "extract/eur");
    CHECK(check_build(w, "0000", true).status == BuildStatus::Damaged);   // other ROM

    write(w / "build/pc/bis_pc.exe", "tampered");
    CHECK(check_build(w, kSha, false).status == BuildStatus::Ready);      // quick check
    CHECK(check_build(w, kSha, true).status == BuildStatus::Damaged);     // hash check

    fs::remove(w / "bisr_build.json");
    CHECK(check_build(w, kSha, true).status == BuildStatus::Incomplete);
    fs::remove_all(w);

    auto old = make_build("bisr_test_build_old", "0.0.1");
    CHECK(check_build(old, kSha, true).status == BuildStatus::Outdated);
    fs::remove(old / "extract/eur/arm9/arm9.bin");
    CHECK(check_build(old, kSha, true).status == BuildStatus::Damaged);
    fs::remove_all(old);

    // 0.2.0 builds (format 1) cannot start the game: they must be rebuilt, not played
    auto v1 = make_build("bisr_test_build_v1", "0.2.0-preview", 1);
    auto c1 = check_build(v1, kSha, true);
    CHECK(c1.status == BuildStatus::Incomplete);
    CHECK(c1.detail.find("BUILD GAME") != std::string::npos);
    fs::remove_all(v1);
    auto v2 = make_build("bisr_test_build_v2", "0.2.2-preview", 2);   // no --language yet
    CHECK(check_build(v2, kSha, true).status == BuildStatus::Incomplete);
    fs::remove_all(v2);
}

TEST_CASE("launcher: setup_game.py output lines") {
    auto s = parse_setup_line("stage compile\r\n");
    CHECK(s.kind == SetupEvent::Stage);
    CHECK(s.stage == "compile");
    CHECK(stage_index("compile") == 5);
    CHECK(stage_index("nope") == -1);
    auto p = parse_setup_line("progress 0.55 Compiling (300/600)");
    CHECK(p.kind == SetupEvent::Progress);
    CHECK(p.value > 0.549 && p.value < 0.551);
    CHECK(p.text == "Compiling (300/600)");
    auto e = parse_setup_line("error: dsd failed (exit 1):");
    CHECK(e.kind == SetupEvent::Error);
    CHECK(e.text == "dsd failed (exit 1):");
    CHECK(parse_setup_line("[12/600] CC main.c").kind == SetupEvent::Text);
    CHECK(parse_setup_line("progress abc").kind == SetupEvent::Text);
}

TEST_CASE("launcher: settings round trip and game arguments") {
    Settings s;
    CHECK(s.get("scale") == "2");
    CHECK(s.get("ff_mode") == "hold");
    s.set("scale", "3");
    s.set("scale", "99");          // not a choice: ignored
    s.set("fullscreen", "1");
    s.set("unknown", "1");
    CHECK(s.get("scale") == "3");
    auto t = Settings::from_ini(s.to_ini() + "volume=40\r\nbogus line\n");
    CHECK(t.get("scale") == "3");
    CHECK(t.get("volume") == "40");
    auto a = t.game_args();
    CHECK(a.back() == "--fullscreen");
    auto lang = std::find(a.begin(), a.end(), std::string("--language"));
    REQUIRE(lang != a.end());
    CHECK(*(lang + 1) == "english");                     // default
    t.set("language", "german");
    t.set("audio_buffer", "12");
    t.set("vsync", "1");
    t.set("show_fps", "0");
    t.set("language", "klingon");                        // not a choice: ignored
    auto b2 = t.game_args();
    CHECK(*(std::find(b2.begin(), b2.end(), std::string("--language")) + 1) == "german");
    CHECK(*(std::find(b2.begin(), b2.end(), std::string("--audio-buffer")) + 1) == "12");
    CHECK(std::find(b2.begin(), b2.end(), std::string("--vsync")) != b2.end());
    CHECK(std::find(b2.begin(), b2.end(), std::string("--hide-fps")) != b2.end());
    BuildCheck b;
    b.extract = "/w/extract/eur";
    auto pa = play_command_args(b, "/r/My ROM.nds", "/d/bis.sav", t);
    CHECK(pa[0] == path_utf8(b.extract));
    CHECK(pa[1] == "--rom");
    CHECK(pa[2] == path_utf8(fs::path("/r/My ROM.nds")));
    CHECK(pa[3] == "--save");
}

TEST_CASE("launcher: 0.2.4 display and touchscreen settings") {
    Settings s;
    CHECK(s.get("layout") == "immersive");      // default for new installs
    CHECK(s.get("overlay") == "auto");
    CHECK(s.get("touch_assist") == "1");
    // an existing settings.ini keeps the layout it had
    CHECK(Settings::from_ini("layout=vertical\n").get("layout") == "vertical");
    s.set("overlay_pos", "top-left");
    s.set("overlay_size", "40");
    s.set("stylus_speed", "8");
    s.set("cursor", "never");
    s.set("cursor", "sometimes");               // not a choice: ignored
    auto a = s.game_args();
    auto val = [&](const char* opt) {
        auto it = std::find(a.begin(), a.end(), std::string(opt));
        return it == a.end() || it + 1 == a.end() ? std::string("<missing>") : *(it + 1);
    };
    CHECK(val("--layout") == "immersive");
    CHECK(val("--overlay") == "auto");
    CHECK(val("--overlay-pos") == "top-left");
    CHECK(val("--overlay-size") == "40");
    CHECK(val("--overlay-opacity") == "90");
    CHECK(val("--backdrop") == "1");
    CHECK(val("--stylus-speed") == "8");
    CHECK(val("--stylus-precise") == "1");
    CHECK(val("--touch-assist") == "1");
    CHECK(val("--cursor") == "never");
    CHECK(val("--hints") == "1");
    CHECK(val("--audio-interp") == "0");        // 0.2.5: DS behaviour by default
    // every setting belongs to a page of the settings window
    const auto& sections = settings_sections();
    for (const auto& st : settings_schema())
        CHECK(std::find(sections.begin(), sections.end(), st.section) != sections.end());
}

TEST_CASE("launcher: toolchain check with manifest") {
    auto inst = fresh_dir("bisr_test_tools");
    const fs::path devkit = inst / "tools/w64devkit";
    auto checks = check_toolchain(inst, false, devkit);
    CHECK(!all_ok(checks));
    CHECK(!only_downloads_missing(checks));   // the package itself is incomplete
    for (const char* f : {"recomp/setup_game.py", "config/eur/arm9/config.yaml", "config/usa/arm9/config.yaml", "tools/python/python.exe",
                          "tools/dsd.exe", "tools/ninja.exe", "tools/w64devkit/bin/gcc.exe",
                          "tools/SDL3-3.4.20/x86_64-w64-mingw32/include/SDL3/SDL.h"}) {
        write(inst / f, f);
    }
    CHECK(all_ok(check_toolchain(inst, true, devkit)));
    write(inst / "tools/manifest.txt", "# test\n" + file_sha256(inst / "tools/dsd.exe") + "  tools/dsd.exe\n");
    CHECK(all_ok(check_toolchain(inst, true, devkit)));
    write(inst / "tools/dsd.exe", "changed");
    CHECK(all_ok(check_toolchain(inst, false, devkit)));
    CHECK(!all_ok(check_toolchain(inst, true, devkit)));
    fs::remove(inst / "tools/dsd.exe");
    CHECK(!all_ok(check_toolchain(inst, false, devkit)));
    fs::remove_all(inst);
}

TEST_CASE("launcher: compiler is downloaded into the data folder (0.2.6)") {
    auto root = fresh_dir("bisr_test_devkit");
    Paths p{root / "app", root / "data", false};
    for (const char* f : {"recomp/setup_game.py", "config/eur/arm9/config.yaml", "config/usa/arm9/config.yaml", "tools/python/python.exe",
                          "tools/dsd.exe", "tools/ninja.exe", "tools/SDL3-3.4.20/x86_64-w64-mingw32/include/SDL3/SDL.h"}) {
        write(p.install / f, f);
    }
    // not bundled: the download location in the data folder, versioned
    CHECK(devkit_download_dir(p) == p.data / "toolchain" / ("w64devkit-" + std::string(kDevkit.version)));
    CHECK(devkit_dir(p) == devkit_download_dir(p) / "w64devkit");
    auto checks = check_toolchain(p.install, false, devkit_dir(p));
    CHECK(!all_ok(checks));
    CHECK(only_downloads_missing(checks));    // the window offers the download
    write(devkit_dir(p) / "bin/gcc.exe", "gcc");
    CHECK(all_ok(check_toolchain(p.install, false, devkit_dir(p))));
    // a developer's bundled copy in <install>/tools wins
    write(p.install / "tools/w64devkit/bin/gcc.exe", "gcc");
    CHECK(devkit_dir(p) == p.install / "tools" / "w64devkit");
    // the pinned file matches scripts/windows_tools.json
    const std::string json = read(fs::path(BISR_SOURCE_DIR) / "scripts/windows_tools.json");
    CHECK(json.find(std::string(kDevkit.url)) != std::string::npos);
    CHECK(json.find(std::string(kDevkit.sha256)) != std::string::npos);
    fs::remove_all(root);
}

TEST_CASE("launcher: save backups skip duplicates and keep the newest") {
    auto d = fresh_dir("bisr_test_saves");
    auto save = d / "bis.sav";
    CHECK(backup_save(save, "20260101-000000").empty());   // nothing to back up
    write(save, "one");
    auto b1 = backup_save(save, "20260101-000001", 2);
    CHECK(!b1.empty());
    CHECK(read(b1) == "one");
    CHECK(backup_save(save, "20260101-000002", 2).empty());   // unchanged
    write(save, "two");
    CHECK(!backup_save(save, "20260101-000003", 2).empty());
    write(save, "three");
    CHECK(!backup_save(save, "20260101-000004", 2).empty());
    CHECK(!fs::exists(b1));   // pruned
    std::size_t n = 0;
    for (const auto& e : fs::directory_iterator(d / "backups")) n += e.path().extension() == ".sav";
    CHECK(n == 2);
    fs::remove_all(d);
}

TEST_CASE("launcher: save status after a game session (0.2.9)") {
    auto d = fresh_dir("bisr_test_save_status");
    auto save = d / "bis.sav";
    const auto none = snapshot_save(save);
    CHECK(!none.exists);
    CHECK(describe_save(none).find("No save file yet") != std::string::npos);
    CHECK(game_end_message(0, none, none).find("not changed") != std::string::npos);
    // BISR 0.2.10: the game's verdict from game.log (last one wins; none -> empty)
    CHECK(save_verdict("").empty());
    CHECK(save_verdict("  [save] card PROGRAM_BACKUP\n").empty());
    CHECK(save_verdict("x\r\n  [save] result: first\r\n  [save] result: the game did not try to save\r\nBISR: normal exit\r\n") ==
          "the game did not try to save");
    CHECK(save_verdict("  [save] result: no newline at end") == "no newline at end");
    write(save, std::string(kSaveSize, '\xff'));
    const auto first = snapshot_save(save);
    CHECK(first.exists && first.size == kSaveSize);
    CHECK(describe_save(first) == "Save file present (8 KiB).");
    CHECK(game_end_message(0, none, first).find("was written") != std::string::npos);
    CHECK(game_end_message(0, first, first).find("not changed") != std::string::npos);
    // written again: a different modification time counts as a save
    std::error_code ec;
    fs::last_write_time(save, first.mtime + std::chrono::seconds(5), ec);
    const auto second = snapshot_save(save);
    CHECK(game_end_message(0, first, second).find("was written") != std::string::npos);
    // exit code 5: the game could not write the save; never reported as saved
    const auto m5 = game_end_message(5, first, second);
    CHECK(m5.find("could NOT write") != std::string::npos);
    CHECK(m5.find("[save]") != std::string::npos);
    CHECK(game_end_message(7, first, first).find("code 7") != std::string::npos);
    // BISR 0.3.0: a crash (Windows exception code) names the crash report
    const auto crash = game_end_message(static_cast<int>(0xC0000005u), first, first);
    CHECK(crash.find("crashed") != std::string::npos);
    CHECK(crash.find("0xC0000005") != std::string::npos);
    CHECK(crash.find("bisr-crash") != std::string::npos);
    write(save, "short");
    CHECK(describe_save(snapshot_save(save)).find("5 bytes") != std::string::npos);
    fs::remove_all(d);
}

TEST_CASE("launcher: Windows argument quoting") {
    CHECK(quote_windows_arg("plain") == "plain");
    CHECK(quote_windows_arg("") == "\"\"");
    CHECK(quote_windows_arg("C:\\Program Files\\x") == "\"C:\\Program Files\\x\"");
    CHECK(quote_windows_arg("a\"b") == "\"a\\\"b\"");
    CHECK(quote_windows_arg("dir with space\\") == "\"dir with space\\\\\"");
}

// ---------------------------------------------------------------- BISR 0.2.8: home screen

namespace {
bisr::rom::RomReport report(const char* code, std::string_view sha1) {
    bisr::rom::RomReport r;
    bisr::rom::NdsHeader h;
    h.game_code = code;
    h.header_crc_valid = true;
    r.header = h;
    r.file_size = 134217728ull;
    r.sha1 = std::string(sha1);
    r.id = bisr::rom::identify(&*r.header, r.file_size, r.sha1);
    return r;
}
bool has_chip(const HomeState& s, std::string_view label, ChipTone tone) {
    for (const auto& c : s.chips)
        if (c.label == label && c.tone == tone) return true;
    return false;
}
} // namespace

TEST_CASE("home: no ROM, hashing, invalid and other games") {
    HomeInput in;
    auto s = home_state(in);
    CHECK(has_chip(s, "No ROM selected", ChipTone::Info));
    CHECK(s.can_select);
    CHECK(!s.can_build);
    CHECK(!s.can_play);
    in.hashing = true;
    s = home_state(in);
    CHECK(!s.can_select);
    CHECK(has_chip(s, "Checking ROM", ChipTone::Info));
    in.hashing = false;
    bisr::rom::RomReport bad;
    bad.error = "Reading the file failed.";
    in.rom = &bad;
    s = home_state(in);
    CHECK(has_chip(s, "Invalid ROM", ChipTone::Bad));
    CHECK(!s.can_build);
    auto other = report("ABCD", "00");
    in.rom = &other;
    s = home_state(in);
    CHECK(has_chip(s, "Not Bowser's Inside Story", ChipTone::Bad));
    CHECK(!s.can_build);
}

TEST_CASE("home: European ROM through build, ready, running") {
    auto eur = report("CLJP", kSha);
    HomeInput in;
    in.rom = &eur;
    auto s = home_state(in);
    CHECK(has_chip(s, "ROM recognised: Europe", ChipTone::Good));
    CHECK(has_chip(s, "Supported", ChipTone::Good));
    CHECK(has_chip(s, "Build required", ChipTone::Warn));
    CHECK(!has_chip(s, "Untested in game", ChipTone::Warn));
    CHECK(s.can_build);
    CHECK(!s.can_play);
    CHECK(!s.rebuild);
    in.building = true;
    s = home_state(in);
    CHECK(has_chip(s, "Building", ChipTone::Info));
    CHECK(s.can_cancel);
    CHECK(!s.can_build);
    CHECK(!s.can_select);
    in.building = false;
    in.last_build_failed = true;
    s = home_state(in);
    CHECK(has_chip(s, "Build failed", ChipTone::Bad));
    CHECK(s.can_build);
    in.last_build_failed = false;
    in.build = BuildStatus::Ready;
    s = home_state(in);
    CHECK(has_chip(s, "Build completed", ChipTone::Good));
    CHECK(has_chip(s, "Game ready", ChipTone::Good));
    CHECK(s.can_play);
    CHECK(s.rebuild);
    CHECK(s.headline == "Ready to play");
    in.build = BuildStatus::Outdated;
    CHECK(has_chip(home_state(in), "Rebuild recommended", ChipTone::Warn));
    in.game_running = true;
    s = home_state(in);
    CHECK(!s.can_play);
    CHECK(!s.can_build);
    CHECK(has_chip(s, "Game running", ChipTone::Info));
}

TEST_CASE("home: USA is buildable but always marked untested in game; Japan is not buildable") {
    auto usa = report("CLJE", "099B07D55C43601C4866D475032AB9431356CC5D");
    HomeInput in;
    in.rom = &usa;
    auto s = home_state(in);
    CHECK(has_chip(s, "ROM recognised: USA", ChipTone::Good));
    CHECK(has_chip(s, "Untested in game", ChipTone::Warn));
    CHECK(s.can_build);
    CHECK(s.next_step.find("not fully tested in game") != std::string::npos);
    auto usa_alt = report("CLJE", "1111111111111111111111111111111111111111");
    in.rom = &usa_alt;
    s = home_state(in);
    CHECK(has_chip(s, "Code checked during build", ChipTone::Warn));
    CHECK(s.can_build);
    auto jpn = report("CLJJ", "00");
    in.rom = &jpn;
    s = home_state(in);
    CHECK(has_chip(s, "Not supported yet", ChipTone::Bad));
    CHECK(!s.can_build);
    CHECK(!s.can_play);
}

TEST_CASE("launcher: settings pages match the navigation") {
    const auto& sec = settings_sections();
    REQUIRE(sec.size() == 5);
    CHECK(sec[0] == "Display");
    CHECK(sec[1] == "Touchscreen");
    CHECK(sec[2] == "Controller");
    CHECK(sec[3] == "Sound");
    CHECK(sec[4] == "Advanced");
    for (auto page : sec) {
        int n = 0;
        for (const auto& st : settings_schema()) n += st.section == page ? 1 : 0;
        CHECK(n >= 1);
        CHECK(n <= 12);   // short pages (they scroll on small screens)
    }
}

TEST_CASE("launcher: home shows the save file (0.2.9)") {
    auto r = report("CLJP", kSha);
    HomeInput in;
    in.rom = &r;
    in.build = BuildStatus::Ready;
    SaveSnapshot s;
    in.save = &s;
    CHECK(!has_chip(home_state(in), "Save file found", ChipTone::Good));
    s.exists = true;
    s.size = kSaveSize;
    CHECK(has_chip(home_state(in), "Save file found", ChipTone::Good));
    s.size = 100;
    CHECK(has_chip(home_state(in), "Save file size unexpected", ChipTone::Warn));
    in.game_running = true;
    CHECK(home_state(in).next_step.find("Save in the game's menu") != std::string::npos);
}

// ---------------------------------------------------------------- BISR 0.3.2: diagnostics

TEST_CASE("diagnostics: log level setting, BIS_LOG_LEVEL and --log-level") {
    Settings s;
    CHECK(s.get("log_level") == "normal");   // TRACE is never the default
    auto a = s.game_args();
    auto it = std::find(a.begin(), a.end(), std::string("--log-level"));
    REQUIRE(it != a.end());
    CHECK(*(it + 1) == "normal");
    s.set("log_level", "detailed");
    CHECK(s.get("log_level") == "detailed");
    s.set("log_level", "verbose");   // not a choice
    CHECK(s.get("log_level") == "detailed");
    CHECK(effective_log_level("", "", s) == "detailed");
    CHECK(effective_log_level("", "TRACE", s) == "trace");         // environment over the setting
    CHECK(effective_log_level("normal", "trace", s) == "normal");  // command line over everything
    CHECK(effective_log_level("bogus", "bogus", s) == "detailed"); // invalid values are ignored
    CHECK(valid_log_level("trace") && !valid_log_level("Trace2"));
    Settings t;
    t.set("log_level", effective_log_level("trace", "", s));
    auto b = t.game_args();
    CHECK(*(std::find(b.begin(), b.end(), std::string("--log-level")) + 1) == "trace");
    CHECK(!git_commit().empty());
}

TEST_CASE("diagnostics: privacy filter") {
    Paths p;
    p.install = "/opt/Games/BISR";
    p.data = "/home/alice/.local/BISR";
    auto w = make_privacy_words(p, "/home/alice", "alice", "/media/alice/roms");
    CHECK(privacy_filter("save /home/alice/.local/BISR/saves/eur/bis.sav", w) == "save <DATA>/saves/eur/bis.sav");
    CHECK(privacy_filter("rom /media/alice/roms/game.nds", w) == "rom <ROM_FOLDER>/game.nds");
    CHECK(privacy_filter("docs in /home/alice/Documents", w) == "docs in <HOME>/Documents");
    CHECK(privacy_filter("user ALICE logged", w) == "user <USER> logged");
    CHECK(privacy_filter("tool /opt/Games/BISR/tools/x", w) == "tool <INSTALL>/tools/x");
    // Windows paths: either slash, any case
    Paths q;
    q.data = "C:\\Users\\Bob Smith\\AppData\\Local\\BISR";
    auto v = make_privacy_words(q, "C:\\Users\\Bob Smith", "Bob Smith", {});
    CHECK(privacy_filter("C:/users/bob smith/AppData/Local/BISR/logs/game.log", v) == "<DATA>/logs/game.log");
    CHECK(privacy_filter("[save] C:\\Users\\Bob Smith\\Desktop\\x", v) == "[save] <HOME>\\Desktop\\x");
    // too short to be safe to replace: kept
    auto z = make_privacy_words(Paths{}, "/", "ab", {});
    CHECK(privacy_filter("a/b ab", z) == "a/b ab");
}

namespace {
std::uint32_t rd32le(const std::string& z, std::size_t at) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(z[at])) |
           static_cast<std::uint32_t>(static_cast<unsigned char>(z[at + 1])) << 8 |
           static_cast<std::uint32_t>(static_cast<unsigned char>(z[at + 2])) << 16 |
           static_cast<std::uint32_t>(static_cast<unsigned char>(z[at + 3])) << 24;
}
// the entries of a stored ZIP, read through its central directory (as an unzip tool would)
std::vector<ZipEntry> unzip_store(const std::string& z) {
    std::vector<ZipEntry> out;
    const auto eocd = z.rfind(std::string("PK\x05\x06", 4));
    if (eocd == std::string::npos) return out;
    const auto count = rd32le(z, eocd + 8) & 0xffff;
    auto cd = rd32le(z, eocd + 16);
    for (std::uint32_t i = 0; i < count; i++) {
        if (rd32le(z, cd) != 0x02014b50u) break;
        const auto size = rd32le(z, cd + 24), nlen = rd32le(z, cd + 28) & 0xffff, off = rd32le(z, cd + 42);
        std::string name = z.substr(cd + 46, nlen);
        const auto lnlen = rd32le(z, off + 26) & 0xffff;
        out.push_back({name, z.substr(off + 30 + lnlen, size)});
        cd += 46 + nlen;
    }
    return out;
}
} // namespace

TEST_CASE("diagnostics: stored ZIP is readable and checksummed") {
    std::vector<ZipEntry> e{{"a.txt", "hello"}, {"logs/b.log", std::string(1000, 'x')}, {"empty.txt", ""}};
    const auto z = zip_store(e);
    CHECK(z.compare(0, 4, std::string("PK\x03\x04", 4)) == 0);
    auto back = unzip_store(z);
    REQUIRE(back.size() == 3);
    CHECK(back[0].name == "a.txt" && back[0].data == "hello");
    CHECK(back[1].name == "logs/b.log" && back[1].data.size() == 1000);
    CHECK(back[2].data.empty());
    // the stored CRC is the CRC-32 of "hello" (3610a686)
    CHECK(rd32le(z, 14) == 0x3610a686u);
}

TEST_CASE("diagnostics: report export (contents, privacy, no save data, no dumps)") {
    auto root = fresh_dir("bisr_diag_export");
    Paths p;
    p.install = root / "install";
    p.data = root / "data";
    auto logs = p.logs();
    const std::string home = path_utf8(root / "home");
    write(logs / "game.log", "[save] save file: " + path_utf8(p.data / "saves/eur/bis.sav") + "\nuser tester\n");
    write(logs / "save.log", "# BISR 0.3.2-preview - save.log\nEEPROM_WRITE_BEGIN address=0x0120\n");
    write(logs / "diagnostic_summary.txt", "BISR DIAGNOSTIC SUMMARY\nFINAL STATUS\n");
    write(logs / "crash_report.json", "{\"kind\": \"crash\", \"where\": \"" + home + "/x\"}");
    write(logs / "save.prev.log", "previous session\n");
    write(logs / "bisr-crash-20261206.dmp", "MDMP memory of the game");
    write(logs / "snapshot.request", "1");
    write(logs / "huge.log", std::string(5000, 'h'));
    // a save file whose contents must not appear in the report
    std::string save(8192, '\0');
    save.replace(100, 18, "SECRET_SAVE_MARKER");
    auto save_path = p.data / "saves/eur/bis.sav";
    write(save_path, save);
    write(root / "build/bisr_build.json", "{\"format\": 14, \"bisr\": \"0.3.2-preview\", \"profile\": \"eur\", "
                                          "\"verification\": \"modules\", \"seconds\": 90}");
    ReportInfo info;
    info.os = "Windows 11 (build 26100)";
    info.cpu_arch = "x64";
    info.log_level = "detailed";
    info.game = "Mario & Luigi: Bowser's Inside Story (EUR)";
    info.save_file = save_path;
    info.build_info = root / "build/bisr_build.json";
    auto words = make_privacy_words(p, root / "home", "tester", {});
    auto out = root / "out" / "BISR-diagnostic.zip";
    auto r = export_diagnostic_report(p, info, out, words, 4096);
    CHECK(r.ok);
    REQUIRE(fs::exists(out));
    auto entries = unzip_store(read(out));
    std::map<std::string, std::string> by;
    for (auto& e : entries) by[e.name] = e.data;
    CHECK(by.count("report_info.txt") == 1);
    CHECK(by.count("logs/game.log") == 1 && by.count("logs/save.log") == 1);
    CHECK(by.count("logs/save.prev.log") == 1);
    CHECK(by.count("logs/diagnostic_summary.txt") == 1 && by.count("logs/crash_report.json") == 1);
    CHECK(by.count("logs/bisr-crash-20261206.dmp") == 0);   // memory dump: never
    CHECK(by.count("logs/snapshot.request") == 0);
    CHECK(by.count("logs/huge.log") == 0);                  // over the size limit
    const auto& ri = by["report_info.txt"];
    CHECK(ri.find("Version:       " + std::string(kVersion)) != std::string::npos);
    CHECK(ri.find("Build format:  " + std::to_string(kBuildFormat)) != std::string::npos);
    CHECK(ri.find("Git commit:") != std::string::npos);
    CHECK(ri.find("Log level:     detailed") != std::string::npos);
    CHECK(ri.find("x64") != std::string::npos);
    CHECK(ri.find("8192 bytes, CRC-32 ") != std::string::npos);
    CHECK(ri.find("format 14, release eur") != std::string::npos);
    CHECK(ri.find("left out: huge.log") != std::string::npos);
    for (const auto& [name, data] : by) {
        CHECK(data.find("SECRET_SAVE_MARKER") == std::string::npos);
        CHECK(data.find(path_utf8(root)) == std::string::npos);   // no absolute path of this PC
        CHECK(data.find("tester") == std::string::npos);
        CHECK(data.find("MDMP") == std::string::npos);
    }
    CHECK(by["logs/game.log"].find("<DATA>/saves/eur/bis.sav") != std::string::npos ||
          by["logs/game.log"].find("<DATA>\\saves") != std::string::npos);
    CHECK(by["logs/crash_report.json"].find("<HOME>/x") != std::string::npos);
    CHECK(report_includes_log("game.log") && report_includes_log("crash_report.json"));
    CHECK(!report_includes_log("x.dmp") && !report_includes_log("../game.log") && !report_includes_log("bis.sav"));
}

TEST_CASE("diagnostics: snapshot request file is in the log folder") {
    Paths p;
    p.data = "/d";
    CHECK(snapshot_request_file(p) == fs::path("/d") / "logs" / "snapshot.request");
}
