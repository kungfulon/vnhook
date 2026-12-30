// The game library's logic: Steam's files, game folders, the library file and
// launch plans. Fixtures are written to a temporary folder.
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

#include "../src/common/config.h"
#include "../src/common/json.h"
#include "../src/common/net.h"
#include "../src/launcher/components.h"
#include "../src/launcher/discord.h"
#include "../src/launcher/fs.h"
#include "../src/launcher/gameinfo.h"
#include "../src/launcher/hook_log.h"
#include "../src/launcher/library.h"
#include "../src/launcher/line_splitter.h"
#include "../src/launcher/plan.h"
#include "../src/launcher/presets.h"
#include "../src/launcher/session.h"
#include "../src/launcher/steam.h"
#include "check.h"

using namespace vnhook;
using namespace vnhook::launcher;

namespace {

// A temporary folder, removed with everything in it at the end of the test.
struct TempDir {
    std::string path;
    TempDir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::from_path(std::filesystem::temp_directory_path() / ("vnhook-test-" + std::to_string(stamp)));
        fs::make_dirs(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(fs::to_path(path), ec);
    }
    std::string file(const std::string& rel, const std::string& data = "x") const {
        std::string p = fs::join(path, rel);
        std::string err;
        fs::write_file_atomic(p, data, err);
        return p;
    }
};

// Just enough of a PE header for pe_bits().
std::string fake_pe(int bits) {
    std::string b(0x100, '\0');
    b[0] = 'M';
    b[1] = 'Z';
    b[0x3C] = static_cast<char>(0x80);
    b[0x80] = 'P';
    b[0x81] = 'E';
    if (bits == 32) {
        b[0x84] = 0x4C;
        b[0x85] = 0x01;
    } else {
        b[0x84] = 0x64;
        b[0x85] = static_cast<char>(0x86);
    }
    return b;
}

bool has(const std::vector<std::string>& v, const std::string& s) {
    return std::find(v.begin(), v.end(), s) != v.end();
}

// The argument after `flag`, or "".
std::string after(const std::vector<std::string>& v, const std::string& flag) {
    auto it = std::find(v.begin(), v.end(), flag);
    return it == v.end() || it + 1 == v.end() ? std::string() : *(it + 1);
}

} // namespace

TEST(json_serialize_roundtrip_and_pretty) {
    Json o = Json::make_object();
    o.set("name", Json::make_string("\xE8\x8A\xB1 \"q\""));
    o.set("n", Json::make_number(1518770));
    o.set("f", Json::make_number(0.25));
    o.set("ok", Json::make_bool(true));
    Json a = Json::make_array();
    a.items.push_back(Json::make_number(-3));
    o.set("list", a);
    o.set("empty", Json::make_object());
    o.set("n", Json::make_number(7));  // replaces, keeps its place
    const std::string compact = json_serialize(o);
    CHECK(compact == "{\"name\":\"\xE8\x8A\xB1 \\\"q\\\"\",\"n\":7,\"f\":0.25,\"ok\":true,\"list\":[-3],\"empty\":{}}");
    const std::string pretty = json_serialize(o, 2);
    CHECK(pretty.find("\n  \"n\": 7,") != std::string::npos);
    Json back;
    CHECK(json_parse(pretty, back));
    CHECK(back.get_string("name") == o.get_string("name"));
    CHECK(back.get_number("f") == 0.25);
}

TEST(vdf_parses_library_folders) {
    const std::string text =
        "\"libraryfolders\"\n{\n"
        "\t\"0\"\n\t{\n\t\t\"path\"\t\t\"F:\\\\Games\\\\Steam\"\n\t\t\"apps\"\n\t\t{\n\t\t\t\"1044620\"\t\t\"100\"\n\t\t}\n\t}\n"
        "\t// a comment\n"
        "\t\"1\" { \"path\" \"D:\\\\Library\" \"label\" \"\" }\n"
        "\t\"key\" \"value\" [$WIN32]\n"
        "}\n";
    VdfNode root;
    CHECK(vdf_parse(text, root));
    const VdfNode* lf = root.find("LibraryFolders");  // keys ignore case
    CHECK(lf && lf->block && lf->children.size() == 3);
    if (lf && lf->children.size() == 3) {
        CHECK(lf->children[0].get("path") == "F:\\Games\\Steam");
        CHECK(lf->children[1].get("path") == "D:\\Library");
        CHECK(lf->find("0")->find("apps")->get("1044620") == "100");
        CHECK(lf->get("key") == "value");
    }
    VdfNode bad;
    CHECK(!vdf_parse("\"a\" { \"b\" \"c\"", bad));
}

TEST(steam_libraries_apps_and_art) {
    TempDir t;
    const std::string root = fs::join(t.path, "Steam");
    const std::string lib2 = fs::join(t.path, "Lib2");
    std::string lib2_escaped;
    for (char c : lib2) {
        lib2_escaped += c;
        if (c == '\\') lib2_escaped += '\\';
    }
    t.file("Steam/steamapps/libraryfolders.vdf", "\"libraryfolders\" { \"0\" { \"path\" \"" + lib2_escaped +
                                                     "\" } \"1\" { \"path\" \"" + lib2_escaped + "\" } }");
    t.file("Steam/steamapps/appmanifest_1144400.acf",
           "\"AppState\" { \"appid\" \"1144400\" \"name\" \"Senren\xEF\xBC\x8A" "Banka\" \"installdir\" \"SenrenBanka\" "
           "\"StateFlags\" \"4\" }");
    t.file("Lib2/steamapps/appmanifest_3418570.acf",
           "\"AppState\" { \"appid\" \"3418570\" \"name\" \"Summer Pockets REFLECTION BLUE\" "
           "\"installdir\" \"Summer Pockets REFLECTION BLUE\" \"StateFlags\" \"1026\" }");
    t.file("Lib2/steamapps/appmanifest_10.acf", "not a manifest");
    CHECK(is_steam_root(root));

    const auto libs = steam_libraries(root);
    CHECK(libs.size() == 2);  // the root, then Lib2 once

    const auto apps = steam_apps(root);
    CHECK(apps.size() == 2);
    if (apps.size() == 2) {
        CHECK(apps[0].appid == 1144400);  // sorted by name
        CHECK(apps[0].installed);
        CHECK(apps[0].dir == fs::join(fs::join(root, "steamapps/common"), "SenrenBanka"));
        CHECK(apps[1].appid == 3418570);
        CHECK(!apps[1].installed);  // 1026: updating
    }
    SteamApp app;
    CHECK(find_steam_app(root, 3418570, app) && app.library == lib2);
    CHECK(!find_steam_app(root, 42, app));

    // Steam since 2024 keeps art under a folder per game, some in hashed subfolders.
    const std::string cover = t.file("Steam/appcache/librarycache/1144400/abc123/library_600x900.jpg");
    const std::string hero = t.file("Steam/appcache/librarycache/1144400/library_hero.jpg");
    const std::string old_logo = t.file("Steam/appcache/librarycache/1144400_logo.png");
    const SteamArt art = steam_art(root, 1144400);
    CHECK(art.cover == cover);
    CHECK(art.hero == hero);
    CHECK(art.logo == old_logo);
    CHECK(art.header.empty());
    CHECK(steam_run_url(1144400) == "steam://rungameid/1144400");
}

TEST(game_folder_inspection) {
    TempDir t;
    const std::string exe32 = t.file("a/Game.exe", fake_pe(32));
    const std::string exe64 = t.file("b/Game.exe", fake_pe(64));
    CHECK(pe_bits(exe32) == 32);
    CHECK(pe_bits(exe64) == 64);
    CHECK(pe_bits(t.file("c/readme.txt", "MZ but not a program")) == 0);
    CHECK(pe_bits(fs::join(t.path, "missing.exe")) == 0);

    t.file("kk/data.xp3");
    CHECK(guess_engine(fs::join(t.path, "kk")) == "KiriKiri");
    t.file("sg/SceneEN.pck");
    CHECK(guess_engine(fs::join(t.path, "sg")) == "SiglusEngine");
    t.file("un/UnityPlayer.dll");
    CHECK(guess_engine(fs::join(t.path, "un")) == "Unity");
    t.file("luca/files/SCRIPT.PAK");
    CHECK(guess_engine(fs::join(t.path, "luca")) == "LUCA System");
    CHECK(guess_engine(fs::join(t.path, "a")).empty());

    t.file("p/unins000.exe", std::string(5000, 'x'));
    t.file("p/Game.exe", std::string(100, 'x'));
    t.file("p/UnityCrashHandler32.exe", std::string(200, 'x'));
    t.file("p/Tool.exe", std::string(50, 'x'));
    const auto programs = candidate_programs(fs::join(t.path, "p"));
    CHECK(programs.size() == 4);
    if (programs.size() == 4) {
        CHECK(programs[0] == "Game.exe");
        CHECK(programs[1] == "Tool.exe");
    }
}

TEST(presets_are_found_by_steam_id_and_program) {
    const Preset* p = find_preset_by_steam(3418570);
    CHECK(p && std::string(p->id) == "sprb" && p->bits == 64 && p->official_english);
    p = find_preset_by_steam(1590600);
    CHECK(p && p == find_preset("oppai") && p->official_english && !p->overlay);
    CHECK(find_preset_by_program("hmaho.exe", "C:/Games/x") == p);
    CHECK(!find_preset_by_steam(0));
    CHECK(find_preset_by_program("KOIKAKE.EXE", "D:/Games/whatever") == find_preset("koikake"));
    // SiglusEngine.exe is every SiglusEngine game: the folder tells which.
    CHECK(find_preset_by_program("SiglusEngine.exe", "C:/Games/anemoi") == find_preset("anemoi"));
    CHECK(find_preset("spss") != nullptr);
    CHECK(find_preset_by_program("SiglusEngine.exe", "F:/key/Summer Pockets Sunnyside Stories") == find_preset("spss"));
    CHECK(!find_preset_by_program("SiglusEngine.exe", "C:/Games/Other"));
    for (const auto& pr : presets()) {
        // A game with an official English has no translator profile, the others one.
        CHECK(pr.official_english == (pr.translate_profile == nullptr));
    }
}

TEST(library_roundtrip) {
    Library lib;
    lib.settings.model = "gpt-5.4-mini";
    lib.settings.learn = false;
    lib.settings.learn_requested = true;
    lib.settings.learn_at_launch = true;
    lib.settings.learn_port = 9000;
    lib.settings.learn_url = "http://192.168.1.20:8765";
    lib.settings.engine = "libretranslate";
    lib.settings.libre_url = "http://192.168.1.20:5000";
    lib.settings.libre_key = "secret";
    lib.settings.libre_port = 9001;
    lib.settings.libre_requested = true;
    lib.settings.discord = false;
    lib.settings.discord_client_id = "1234567890";
    Game g;
    g.id = "aokana";
    g.title = "Aokana";
    g.preset = "aokana";
    g.source = Source::Steam;
    g.steam_app = 1044620;
    g.dir = "F:\\Games\\Steam\\steamapps\\common\\Aokana";
    g.exe = g.dir + "\\Aokana.exe";
    g.bits = 32;
    g.start = StartMode::Launch;
    g.hook["overlay_font_size"] = "0.040";
    g.translator = Toggle::Off;
    g.translate["model"] = "m";
    g.learn = Toggle::On;
    g.learn_profile = "aokana";
    g.discord = Toggle::On;
    g.discord_image = "https://example.org/aokana.jpg";
    g.last_played = 1796751295;
    g.play_seconds = 3600;
    lib.games.push_back(g);
    Game h;
    h.id = "aokana";  // a duplicate id gets a new one on load
    h.title = "Koi x Shin Ai Kanojo";
    lib.games.push_back(h);

    Library back;
    std::string err;
    CHECK(library_from_json(library_to_json(lib), back, err));
    CHECK(back.settings.model == "gpt-5.4-mini" && !back.settings.learn && back.settings.learn_port == 9000);
    CHECK(back.settings.learn_url == "http://192.168.1.20:8765");
    CHECK(back.settings.learn_requested && back.settings.learn_at_launch);
    CHECK(back.settings.engine == "libretranslate" && back.settings.libre_url == "http://192.168.1.20:5000");
    CHECK(!back.settings.discord && back.settings.discord_client_id == "1234567890");
    CHECK(back.settings.libre_key == "secret" && back.settings.libre_port == 9001 && back.settings.libre_requested);
    CHECK(back.games.size() == 2);
    if (back.games.size() == 2) {
        const Game& a = back.games[0];
        CHECK(a.id == "aokana" && a.source == Source::Steam && a.steam_app == 1044620 && a.exe == g.exe);
        CHECK(a.bits == 32 && a.start == StartMode::Launch && a.translator == Toggle::Off && a.learn == Toggle::On);
        CHECK(a.hook.at("overlay_font_size") == "0.040" && a.translate.at("model") == "m");
        CHECK(a.last_played == 1796751295 && a.play_seconds == 3600);
        CHECK(a.discord == Toggle::On && a.discord_image == g.discord_image);
        CHECK(back.games[1].discord == Toggle::Auto);
        CHECK(back.games[1].id == "koi-x-shin-ai-kanojo");
    }
    CHECK(back.unique_id("aokana") == "aokana-2");
    CHECK(slug("Senren\xEF\xBC\x8A" "Banka: Deluxe!") == "senren-banka-deluxe");
    CHECK(!library_from_json("[1,2]", back, err));

    TempDir t;
    Library empty;
    CHECK(load_library(fs::join(t.path, "missing.json"), empty, err) && empty.games.empty());
}

TEST(split_args_redact_and_wine_paths) {
    CHECK((split_args("-a \"two words\"  b\"c d\"e \"\"") ==
           std::vector<std::string>{"-a", "two words", "bc de", ""}));
    CHECK(split_args("   ").empty());
    CHECK(redact("vnhook-translate --api-key sk-123 --model m") == "vnhook-translate --api-key **** --model m");
    CHECK(redact("x --api-key \"a b\" y") == "x --api-key **** y");
    CHECK(redact("t --libretranslate-key k1 --api-key k2 --x") == "t --libretranslate-key **** --api-key **** --x");
    CHECK(to_wine_path("/home/me/.wine/drive_c/Games/anemoi/SiglusEngine.exe", "/home/me/.wine") ==
          "C:\\Games\\anemoi\\SiglusEngine.exe");
    CHECK(to_wine_path("/Users/me/vn/koikake.exe", "/home/me/.wine") == "Z:\\Users\\me\\vn\\koikake.exe");
    CHECK(to_wine_path("/home/me/.wine/drive_cx/a", "/home/me/.wine") == "Z:\\home\\me\\.wine\\drive_cx\\a");
    CHECK(to_wine_path("C:\\already", "") == "C:\\already");
    CHECK(session_config_name(4242) == "vnhook-4242.ini");
}

TEST(line_splitter_keeps_what_a_terminal_shows) {
    std::vector<std::string> lines;
    LineSplitter s([&](const std::string& l) { lines.push_back(l); });
    const std::string out = "one\r\ntwo\n  1%\r 50%\r100%\ndone\r";
    // Fed in pieces, split between \r and \n.
    s.feed(out.data(), 4);
    s.feed(out.data() + 4, out.size() - 4);
    s.feed("\nlast", 5);
    s.finish();
    CHECK((lines == std::vector<std::string>{"one", "two", "100%", "done", "last"}));
}

namespace {

// Appends to `path` in place, as the hook does (not a new file).
void append(const std::string& path, const std::string& data) {
    std::ofstream out(fs::to_path(path), std::ios::app | std::ios::binary);
    out << data;
}

} // namespace

TEST(hook_log_tail_reads_the_lines_written_after_it_starts) {
    TempDir t;
    const std::string path = t.file("vnhook.log", "2026-12-14 10:00:00  an earlier game\n");
    HookLogTail tail;
    tail.start(path);
    CHECK(tail.read().empty());
    // A line still being written waits for its end.
    append(path, "2026-12-15 15:48:05  loaded into SiglusEngine.exe\n2026-12-15 15:48:05  error: text: sig");
    CHECK((tail.read() == std::vector<std::string>{"2026-12-15 15:48:05  loaded into SiglusEngine.exe"}));
    CHECK(tail.read().empty());
    append(path, "nature not found\r\n");
    CHECK((tail.read() == std::vector<std::string>{"2026-12-15 15:48:05  error: text: signature not found"}));
    // Emptied and written again: read from its start.
    t.file("vnhook.log", "new\n");
    CHECK((tail.read() == std::vector<std::string>{"new"}));

    // A log that doesn't exist yet is read from its first line.
    HookLogTail fresh;
    const std::string later = fs::join(t.path, "later.log");
    fresh.start(later);
    CHECK(fresh.read().empty());
    append(later, "first\nsecond\n");
    CHECK((fresh.read() == std::vector<std::string>{"first", "second"}));
}

TEST(hook_log_lines_lose_the_timestamp_and_show_errors) {
    const HookLogLine loaded = parse_hook_log_line("2026-12-15 15:48:05  loaded into SiglusEngine.exe");
    CHECK(loaded.text == "loaded into SiglusEngine.exe" && !loaded.error);
    const HookLogLine err = parse_hook_log_line("2026-12-15 15:48:05  error: text: signature not found");
    CHECK(err.text == "error: text: signature not found" && err.error);
    CHECK(parse_hook_log_line("2026-12-15 15:48:05 one space").text == "2026-12-15 15:48:05 one space");
    CHECK(parse_hook_log_line("no timestamp").text == "no timestamp");
    CHECK(parse_hook_log_line("").text.empty());
}

namespace {

// An installed package: hook folders, translator, profiles, vnlearn.
struct Install {
    TempDir t;
    Components c;
    Settings s;
    Install() {
        t.file("x86/vnhook.dll", fake_pe(32));
        t.file("x86/vnhook-inject.exe", fake_pe(32));
        t.file("x64/vnhook.dll", fake_pe(64));
        t.file("x64/vnhook-inject.exe", fake_pe(64));
        t.file("x64/vnhook.ini", "port = 47100\n");
        t.file("vnhook-translate.exe", fake_pe(64));
        t.file("profiles/koikake.ini", "[game]\ntitle = koikake\n");
        t.file("learn/vnlearn/__main__.py");
        t.file("learn/requirements.txt");
        t.file("learn/vnlearn/profiles/koikake.toml", "title = \"Koi x Shin Ai Kanojo\"\nnotes = \"\"\n");
        c = locate_components(s, t.path);
        // On macOS and Linux the translator has no .exe suffix.
        c.translator = fs::join(t.path, "vnhook-translate.exe");
    }
    // LibreTranslate installed in the data folder, as the launcher installs it.
    void install_libre(bool windows) {
        const std::string own = "data/libretranslate/";
        t.file(own + "venv/" + (windows ? "Scripts/python.exe" : "bin/python"));
        t.file(own + "venv/.vnhook-packages");
        t.file(own + "share/argos-translate/packages/ja_en/metadata.json");
        t.file(own + "share/argos-translate/minisbd/ja.onnx");
    }
    // vnlearn installed in the data folder, as the launcher installs it.
    void install_learn(bool windows) {
        const std::string venv = "data/vnlearn/venv/";
        t.file(venv + (windows ? "Scripts/python.exe" : "bin/python"));
        t.file(venv + ".vnhook-packages");
        t.file("data/vnlearn/data/jmdict.db");
    }
    PlanInput input(const Game& g, bool windows = true) const {
        PlanInput in;
        in.game = &g;
        in.settings = &s;
        in.components = &c;
        in.data_dir = fs::join(t.path, "data");
        in.timestamp = "20261209-120000";
        in.windows = windows;
        in.uv = "uv";
        return in;
    }
};

} // namespace

TEST(components_found_in_a_package) {
    Install i;
    CHECK(i.c.hook32 == fs::join(i.t.path, "x86"));
    CHECK(i.c.hook64 == fs::join(i.t.path, "x64"));
    CHECK(i.c.profiles == fs::join(i.t.path, "profiles"));
    CHECK(i.c.learn == fs::join(i.t.path, "learn"));
    CHECK(!is_hook_dir(i.c.hook32, 64));
    const auto lp = learn_profiles(i.c.learn);
    CHECK(lp.size() == 1 && lp[0].id == "koikake" && lp[0].title == "Koi x Shin Ai Kanojo");
    const auto tp = translate_profiles(i.c.profiles);
    CHECK(tp.size() == 1 && tp[0].id == "koikake.ini");
}

TEST(plan_steam_game_attaches_once_its_window_shows) {
    Install i;
    Game g;
    g.id = "sprb";
    g.title = "Summer Pockets REFLECTION BLUE";
    g.preset = "sprb";
    g.source = Source::Steam;
    g.steam_app = 3418570;
    g.dir = fs::join(i.t.path, "games/SPRB");
    g.exe = i.t.file("games/SPRB/SummerPocketsRB.exe", fake_pe(64));
    g.hook["overlay_font_size"] = "0.04";
    g.learn_profile = "sprb";
    const Plan p = make_plan(i.input(g));
    CHECK(p.errors.empty());
    CHECK(p.bits == 64 && p.hook_dir == i.c.hook64);
    CHECK(p.steam_url == "steam://rungameid/3418570");
    CHECK(!p.start_game);
    const auto& a = p.inject.argv;
    CHECK(a[0] == injector_in(i.c.hook64));
    CHECK(after(a, "--name") == "SummerPocketsRB.exe");
    CHECK(has(a, "--wait") && has(a, "--wait-window") && has(a, "--watch") && !has(a, "--launch"));
    CHECK(!p.inject.stop_children);
    // The game's own hook settings go to a file the injector hands over.
    CHECK(after(a, "--config") == p.hook_settings_path);
    CHECK(p.hook_settings.find("overlay_font_size = 0.04\n") != std::string::npos);
    CHECK(!p.translator);  // official English
    // vnlearn is wanted (Settings' default) but not installed: playing never installs it.
    CHECK(!p.learn);
    CHECK(std::any_of(p.notes.begin(), p.notes.end(),
                      [](const std::string& n) { return n.find("isn't installed") != std::string::npos; }));
    // Once installed, it starts with the game's tutor profile.
    i.install_learn(true);
    const Plan q = make_plan(i.input(g));
    CHECK(q.learn && q.learn_profile == "sprb" && q.learn_port == 8765);
    CHECK(!has(q.learn_run.argv, "--open"));  // the launcher opens the page itself (LearnServer)
    // The same command without a game: vnlearn on demand, or when the launcher opens.
    sys::Command on_demand;
    std::string why;
    PlanInput no_game = i.input(g);
    no_game.game = nullptr;
    CHECK(learn_command(no_game, on_demand, why) && on_demand.argv == q.learn_run.argv);
    CHECK((std::find(q.learn_run.env.begin(), q.learn_run.env.end(),
                     std::make_pair(std::string("VNLEARN_DATA"),
                                    fs::join(fs::join(fs::join(i.t.path, "data"), "vnlearn"), "data"))) !=
           q.learn_run.env.end()));
}

TEST(plan_local_game_is_started_through_the_hook) {
    Install i;
    Game g;
    g.id = "koikake";
    g.title = "Koi x Shin Ai Kanojo";
    g.preset = "koikake";
    g.dir = fs::join(i.t.path, "games/koikake");
    g.exe = i.t.file("games/koikake/koikake.exe", fake_pe(32));
    g.args = "-window \"a b\"";
    g.translate_profile = "koikake.ini";
    g.translate["api_key"] = "sk-secret";
    i.s.model = "gpt-5.4-mini";
    i.s.learn = false;
    const Plan p = make_plan(i.input(g));
    CHECK(p.errors.empty());
    CHECK(p.bits == 32 && p.hook_dir == i.c.hook32);
    CHECK(p.steam_url.empty() && !p.start_game);
    const auto& a = p.inject.argv;
    CHECK(has(a, "--attach-if-running") && after(a, "--launch") == g.exe);
    CHECK(a[a.size() - 2] == "-window" && a.back() == "a b");  // the game's arguments last
    CHECK(!has(a, "--config"));  // nothing set differently
    CHECK(p.translator);
    const auto& t = p.translate.argv;
    CHECK(after(t, "--profile") == fs::join(i.c.profiles, "koikake.ini"));
    CHECK(after(t, "--cache") == fs::join(fs::join(fs::join(i.t.path, "data"), "cache"), "koikake.jsonl"));
    CHECK(after(t, "--out") == p.transcript);
    CHECK(after(t, "--model") == "gpt-5.4-mini");
    CHECK(after(t, "--api-key") == "sk-secret");
    CHECK(!has(t, "--port"));
    CHECK(!p.learn);  // off in Settings
}

TEST(plan_without_a_profile_uses_the_generic_prompt) {
    Install i;
    Game g;
    g.id = "other";
    g.title = "Other";
    g.exe = i.t.file("games/other/Game.exe", fake_pe(32));
    Plan p = make_plan(i.input(g));
    CHECK(p.translator);
    // Explicitly none, whatever vnhook-translate.ini says; a cache of its own.
    CHECK(has(p.translate.argv, "--profile") && after(p.translate.argv, "--profile").empty());
    CHECK(after(p.translate.argv, "--cache") == fs::join(fs::join(fs::join(i.t.path, "data"), "cache"), "other.jsonl"));
    // A source build keeps caches next to the translator.
    i.t.file("cache/relief.jsonl");
    p = make_plan(i.input(g));
    CHECK(after(p.translate.argv, "--cache") == fs::join(fs::join(i.t.path, "cache"), "other.jsonl"));
    g.translate_profile = "koikake.ini";
    p = make_plan(i.input(g));
    CHECK(!has(p.translate.argv, "--cache"));  // cache/<profile title>.jsonl, as before
    g.translate_profile = "missing.ini";
    p = make_plan(i.input(g));
    CHECK(after(p.translate.argv, "--profile").empty());
    CHECK(std::any_of(p.notes.begin(), p.notes.end(),
                      [](const std::string& n) { return n.find("profile not found") != std::string::npos; }));
}

TEST(plan_reports_what_is_missing) {
    Install i;
    Game g;
    g.id = "x";
    g.title = "X";
    g.exe = fs::join(i.t.path, "nowhere/Game.exe");
    Plan p = make_plan(i.input(g));
    CHECK(p.errors.size() == 1);  // the program isn't there
    g.exe = i.t.file("games/x/Game.exe", fake_pe(64));
    i.c.hook64.clear();
    p = make_plan(i.input(g));
    CHECK(p.errors.size() == 1 && p.errors[0].find("64-bit hook") != std::string::npos);
    g.exe.clear();
    g.bits = 64;
    p = make_plan(i.input(g));
    CHECK(p.errors.size() == 2);  // no program, no 64-bit hook
}

TEST(plan_under_wine) {
    Install i;
    Game g;
    g.id = "anemoi";
    g.title = "anemoi";
    g.preset = "anemoi";
    g.dir = fs::join(i.t.path, "prefix/drive_c/Games/anemoi");
    g.exe = i.t.file("prefix/drive_c/Games/anemoi/SiglusEngine.exe", fake_pe(32));
    g.wineprefix = fs::join(i.t.path, "prefix");
    g.start = StartMode::Attach;
    g.hook["frame_limit"] = "60";
    i.install_learn(false);
    const Plan p = make_plan(i.input(g, false));
    CHECK(p.errors.empty());
    CHECK(p.inject.argv[0] == "wine" && p.inject.argv[1] == injector_in(i.c.hook32));
    CHECK((std::find(p.inject.env.begin(), p.inject.env.end(),
                     std::make_pair(std::string("WINEPREFIX"), g.wineprefix)) != p.inject.env.end()));
    // The injector is a Windows program: it gets Windows paths.
    const std::string config = after(p.inject.argv, "--config");
    CHECK(config.compare(0, 3, "Z:\\") == 0 || config.compare(0, 3, "C:\\") == 0);
    // Attach mode starts the game itself, through Wine.
    CHECK(p.start_game && p.game.argv[0] == "wine" && p.game.argv[1] == g.exe);
    CHECK(p.learn && fs::file_name(p.learn_run.argv[0]) == "python" &&
          fs::file_name(fs::parent(p.learn_run.argv[0])) == "bin");
}

TEST(plan_steam_game_under_proton_uses_protons_wine) {
    Install i;
    Game g;
    g.id = "senren";
    g.title = "Senren";
    g.preset = "senren";
    g.source = Source::Steam;
    g.steam_app = 1144400;
    g.dir = fs::join(i.t.path, "lib/steamapps/common/SenrenBanka");
    g.exe = i.t.file("lib/steamapps/common/SenrenBanka/SenrenBanka.exe", fake_pe(32));
    const std::string pfx = fs::join(i.t.path, "lib/steamapps/compatdata/1144400/pfx");
    fs::make_dirs(pfx);
    i.s.wine = "/usr/bin/wine";  // the system's: must not touch Proton's prefix

    Plan p = make_plan(i.input(g, false));
    CHECK(p.errors.size() == 1 && p.errors[0].find("Proton") != std::string::npos);

    // config_info names Proton's files/ folder; its wine runs the injector.
    const std::string proton = fs::join(i.t.path, "Proton 9.0");
    const std::string wine = i.t.file("Proton 9.0/files/bin/wine");
    i.t.file("lib/steamapps/compatdata/1144400/config_info",
             "9.0-200\n" + fs::join(proton, "files/share/fonts/") + "\n" + fs::join(proton, "files/lib/") + "\n");
    p = make_plan(i.input(g, false));
    CHECK(p.errors.empty());
    CHECK(p.inject.argv[0] == wine);
    CHECK((std::find(p.inject.env.begin(), p.inject.env.end(), std::make_pair(std::string("WINEPREFIX"), pfx)) !=
           p.inject.env.end()));
    CHECK(!p.start_game && !p.steam_url.empty());  // Steam starts it

    g.wine = "/opt/proton-ge/files/bin/wine";  // chosen for the game: used as is
    p = make_plan(i.input(g, false));
    CHECK(p.errors.empty() && p.inject.argv[0] == g.wine);
}

TEST(learn_server_addresses) {
    Settings s;
    std::string url = "x", err;
    CHECK(learn_server(s, url, err) && url.empty());
    const std::pair<const char*, const char*> good[] = {
        {"http://192.168.1.20:8765", "http://192.168.1.20:8765/"},
        {" 192.168.1.20 ", "http://192.168.1.20:8765/"},
        {"study-pc:9000", "http://study-pc:9000/"},
        {"[::1]", "http://[::1]:8765/"},
        {"https://learn.example.org/vn", "https://learn.example.org:443/vn/"},
    };
    for (const auto& c : good) {
        s.learn_url = c.first;
        CHECK(learn_server(s, url, err) && url == c.second);
    }
    for (const char* bad : {"ftp://x", "http://", "pc:99999"}) {
        s.learn_url = bad;
        CHECK(!learn_server(s, url, err) && !err.empty());
    }
}

TEST(plan_uses_a_vnlearn_run_elsewhere) {
    Install i;  // vnlearn isn't installed here, and needn't be
    Game g;
    g.id = "g";
    g.exe = i.t.file("games/g/g.exe", fake_pe(64));
    g.learn_profile = "sprb";
    i.s.learn_url = "192.168.1.20";
    Plan p = make_plan(i.input(g));
    CHECK(p.learn && p.learn_url == "http://192.168.1.20:8765/" && p.learn_run.argv.empty());
    CHECK(p.learn_profile == "sprb" && p.hook_host == "127.0.0.1");
    g.hook["host"] = "0.0.0.0";
    CHECK(make_plan(i.input(g)).hook_host == "0.0.0.0");
    i.s.learn_url = "http://";
    p = make_plan(i.input(g));
    CHECK(!p.learn && !p.notes.empty());
    i.s.learn_url = "192.168.1.20";
    g.learn = Toggle::Off;
    CHECK(!make_plan(i.input(g)).learn);
}

namespace {

// Answers one GET/PUT per body, in turn, recording the requests.
struct FakeLearn {
    net::Socket listener = net::kInvalid;
    std::vector<std::string> requests;
    std::thread thread;

    bool start(uint16_t port, std::vector<std::string> bodies) {
        std::string err;
        net::startup();
        listener = net::listen_tcp("127.0.0.1", port, err);
        if (listener == net::kInvalid) return false;
        thread = std::thread([this, bodies] {
            for (const std::string& body : bodies) {
                std::vector<bool> ready;
                if (net::wait_readable({listener}, ready, 10000) <= 0) return;  // never came: the test says so
                net::Socket c = net::accept_client(listener);
                std::string r;
                char buf[2048];
                int n;
                while ((n = net::recv_some(c, buf, sizeof(buf))) > 0) {
                    r.append(buf, static_cast<size_t>(n));
                    const size_t end = r.find("\r\n\r\n"), cl = r.find("Content-Length: ");
                    if (end != std::string::npos &&
                        r.size() >= end + 4 + (cl == std::string::npos ? 0 : std::stoul(r.substr(cl + 16))))
                        break;
                }
                requests.push_back(r);
                net::send_all(c, "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body);
                net::close_socket(c);
            }
        });
        return true;
    }
    void stop() {
        thread.join();
        net::close_socket(listener);
    }
};

const char* const kLearnSettings = "{\"hook_host\":\"127.0.0.1\",\"hook_port\":47100,\"game_profile\":\"anemoi\"}";

bool contains(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

} // namespace

TEST(learn_server_connects_to_one_run_elsewhere) {
    TempDir t;
    FakeLearn server;
    const bool up = server.start(47391, {"{}", kLearnSettings, "{}"});
    CHECK(up);
    if (!up) return;
    const std::string url = "http://127.0.0.1:47391/";
    LearnServer learn(t.path);
    // Something else answers there.
    learn.connect(url, false);
    CHECK(!learn.wait_ready(15000) && learn.state() == LearnServer::State::Failed);
    // vnlearn does.
    learn.connect(url, false);
    CHECK(learn.wait_ready(15000) && learn.state() == LearnServer::State::External);
    CHECK(learn.url() == url && learn.remote_url() == url);
    learn.select_game("sprb", "0.0.0.0", 47101);
    server.stop();
    CHECK(server.requests.size() == 3);
    if (server.requests.size() != 3) return;
    CHECK(server.requests[1].compare(0, 22, "GET /api/settings HTTP") == 0);
    CHECK(server.requests[2].compare(0, 17, "PUT /api/settings") == 0);
    // On this computer (or through a tunnel) its own hook address is right.
    CHECK(contains(server.requests[2], "\"game_profile\":\"sprb\"") && contains(server.requests[2], "47101") &&
          !contains(server.requests[2], "hook_host"));
    // Gone: noticed without blocking the caller.
    for (int k = 0; k < 200 && learn.running(); ++k) {
        learn.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    CHECK(learn.state() == LearnServer::State::Off);
}

TEST(learn_server_tells_another_computer_where_the_hook_is) {
    CHECK(net::is_loopback("LocalHost") && net::is_loopback("127.0.0.1") && !net::is_loopback("192.168.1.20"));
    CHECK(hook_address_for("127.0.0.1", "0.0.0.0", "192.168.1.5") == "192.168.1.5");
    CHECK(hook_address_for("127.0.0.1", "10.0.0.2", "192.168.1.5") == "10.0.0.2");
    CHECK(hook_address_for("127.0.0.1", "0.0.0.0", "").empty());
    CHECK(hook_address_for("192.168.1.9", "0.0.0.0", "192.168.1.5").empty());    // set there on purpose
    CHECK(hook_address_for("127.0.0.1", "127.0.0.1", "192.168.1.5").empty());  // the hook lets nobody else in
    std::string err;
    CHECK(net::startup());
    net::Socket s = net::listen_tcp("127.0.0.1", 47392, err);
    CHECK(s != net::kInvalid && net::local_address_towards("127.0.0.1", 47392) == "127.0.0.1");
    net::close_socket(s);
}

TEST(learn_setup_lists_what_installing_vnlearn_takes) {
    Install i;
    Game g;
    PlanInput in = i.input(g);
    in.uv.clear();
    PySetup ls = learn_setup(in);
    CHECK(ls.found && !ls.dev && !ls.installed);
    CHECK(ls.venv == fs::join(fs::join(fs::join(i.t.path, "data"), "vnlearn"), "venv"));
    // Nothing to make the environment with: the step is missing, and it says so.
    CHECK(ls.needs_python && ls.steps.size() == 2);
    CHECK(ls.steps[0].kind == PyStep::Packages && ls.steps[1].kind == PyStep::Data);

    in.python = {"py", "-3"};
    ls = learn_setup(in);
    CHECK(!ls.needs_python && ls.steps.size() == 3);
    CHECK((ls.steps[0].cmd.argv == std::vector<std::string>{"py", "-3", "-m", "venv", ls.venv}));
    CHECK(ls.steps[1].cmd.argv[0] == ls.python && ls.steps[1].cmd.argv[1] == "-m");

    in.uv = "uv";
    ls = learn_setup(in);
    CHECK(ls.steps[0].cmd.argv[0] == "uv" && ls.steps[1].cmd.argv[0] == "uv");
    CHECK(after(ls.steps[0].cmd.argv, "--python") == ">=3.11");  // "py -3" means nothing to uv
    in.python = {"C:\\Python313\\python.exe"};  // found, or chosen in Settings: uv uses it
    ls = learn_setup(in);
    CHECK(after(ls.steps[0].cmd.argv, "--python") == "C:\\Python313\\python.exe");
    CHECK(after(ls.steps[1].cmd.argv, "--python") == ls.python);

    // Environment made, packages in: only the dictionaries are left.
    i.t.file("data/vnlearn/venv/Scripts/python.exe");
    i.t.file("data/vnlearn/venv/.vnhook-packages");
    ls = learn_setup(in);
    CHECK(!ls.installed && ls.steps.size() == 1 && ls.steps[0].kind == PyStep::Data);
    i.t.file("data/vnlearn/data/jmdict.db");
    ls = learn_setup(in);
    CHECK(ls.installed && ls.steps.empty());

    // A checkout's own learn/.venv is used as it is, with its learn/data.
    Install dev;
    dev.t.file("learn/.venv/Scripts/python.exe");
    PlanInput din = dev.input(g);
    ls = learn_setup(din);
    CHECK(ls.dev && !ls.needs_python && ls.marker.empty());
    CHECK(ls.steps.size() == 1 && ls.steps[0].kind == PyStep::Data);
    CHECK(std::none_of(ls.env.begin(), ls.env.end(), [](const auto& kv) { return kv.first == "VNLEARN_DATA"; }));
}

TEST(python_versions_and_candidates) {
    int a = 0, b = 0, c = 0;
    CHECK(parse_python_version("Python 3.12.1", a, b, c) && a == 3 && b == 12 && c == 1);
    CHECK(parse_python_version("3.11.0\r", a, b, c) && a == 3 && b == 11 && c == 0);
    CHECK(parse_python_version("3.9", a, b, c) && b == 9 && c == 0);
    CHECK(!parse_python_version("Python was not found; run without arguments", a, b, c));
    CHECK(!parse_python_version("3", a, b, c));
    CHECK(python_new_enough(3, 11) && python_new_enough(3, 14) && python_new_enough(4, 0));
    CHECK(!python_new_enough(3, 10) && !python_new_enough(2, 7));

    Settings s;
    const auto win = python_candidates(s, true);
    CHECK(win.size() == 3 && win[0][0] == "python" && (win[1] == std::vector<std::string>{"py", "-3"}));
    const auto posix = python_candidates(s, false);
    CHECK(posix.front()[0] == "python3.15" && posix[posix.size() - 2][0] == "python3");
    s.python = "\"C:\\Program Files\\Python313\\python.exe\"";
    const auto chosen = python_candidates(s, true);
    CHECK(chosen.size() == 1 && chosen[0].size() == 1 && chosen[0][0] == "C:\\Program Files\\Python313\\python.exe");
}

TEST(libre_setup_lists_what_installing_libretranslate_takes) {
    Install i;
    Game g;
    PlanInput in = i.input(g);
    PySetup ls = libre_setup(in);
    const std::string own = fs::join(fs::join(i.t.path, "data"), "libretranslate");
    CHECK(ls.found && !ls.installed && ls.venv == fs::join(own, "venv"));
    CHECK(ls.steps.size() == 3);
    if (ls.steps.size() != 3) return;
    CHECK(ls.steps[0].kind == PyStep::MakeEnvironment && ls.steps[0].cmd.argv[0] == "uv");
    CHECK(ls.steps[1].kind == PyStep::Packages && ls.steps[1].cmd.argv.back() == kLibrePackage);
    CHECK(ls.steps[2].kind == PyStep::Data && ls.steps[2].cmd.argv[0] == ls.python);
    // Its models and caches stay in its folder.
    auto env = [&](const char* k) {
        for (const auto& kv : ls.env)
            if (kv.first == k) return kv.second;
        return std::string();
    };
    CHECK(env("XDG_DATA_HOME") == fs::join(own, "share") && env("XDG_CACHE_HOME") == fs::join(own, "cache"));
    CHECK(ls.steps[2].cmd.env == ls.env);
    CHECK(extra_setup(Extra::Libre, in).steps.size() == 3 && std::string(extra_name(Extra::Libre)) == "LibreTranslate");

    i.install_libre(true);
    ls = libre_setup(in);
    CHECK(ls.installed && ls.steps.empty());
}

TEST(plan_translates_with_libretranslate) {
    Install i;
    Game g;
    g.id = "koikake";
    g.title = "Koi x Shin Ai Kanojo";
    g.exe = i.t.file("games/koikake/koikake.exe", fake_pe(32));
    g.translate_profile = "koikake.ini";
    i.s.model = "gpt-5.4-mini";
    i.s.api_key = "sk-1";
    CHECK(effective_engine(g, i.s) == "llm");
    Plan p = make_plan(i.input(g));
    CHECK(p.translator && !p.libre && p.translate_engine == "llm" && !has(p.translate.argv, "--engine"));

    // Chosen and not installed: no translation, and a note why.
    i.s.engine = "libretranslate";
    p = make_plan(i.input(g));
    CHECK(!p.translator && !p.libre && p.errors.empty());
    CHECK(std::any_of(p.notes.begin(), p.notes.end(),
                      [](const std::string& n) { return n.find("LibreTranslate isn't installed") != std::string::npos; }));

    // Installed: started with the game, on its port; no model settings.
    i.install_libre(true);
    i.s.libre_port = 8800;
    p = make_plan(i.input(g));
    CHECK(p.translator && p.libre && p.libre_port == 8800 && p.translate_engine == "libretranslate");
    CHECK(after(p.translate.argv, "--engine") == "libretranslate");
    CHECK(after(p.translate.argv, "--libretranslate") == "http://127.0.0.1:8800");
    CHECK(!has(p.translate.argv, "--model") && !has(p.translate.argv, "--api-key"));
    CHECK(after(p.libre_run.argv, "--port") == "8800" && after(p.libre_run.argv, "--load-only") == "ja,en");
    CHECK(p.libre_run.argv[0] == libre_setup(i.input(g)).python);
    // Through the script that sets its decoding up.
    CHECK(has(p.libre_run.argv, p.libre_script) &&
          p.libre_script == fs::join(fs::join(fs::join(i.t.path, "data"), "libretranslate"), "vnhook-serve.py"));
    CHECK(std::string(libre_serve_script()).find("length_penalty") != std::string::npos);
    // Its own cache, apart from the model's translations.
    CHECK(after(p.translate.argv, "--cache") ==
          fs::join(fs::join(fs::join(i.t.path, "data"), "cache"), "koikake.libretranslate.jsonl"));

    // A server of the user's: nothing to start, its key passed on.
    i.s.libre_url = "http://192.168.1.20:5000";
    i.s.libre_key = "lt-key";
    p = make_plan(i.input(g));
    CHECK(p.translator && !p.libre && after(p.translate.argv, "--libretranslate") == "http://192.168.1.20:5000");
    CHECK(after(p.translate.argv, "--libretranslate-key") == "lt-key");

    // A game can choose otherwise.
    g.translate["engine"] = "llm";
    CHECK(effective_engine(g, i.s) == "llm");
    p = make_plan(i.input(g));
    CHECK(p.translator && !p.libre && !has(p.translate.argv, "--engine") && after(p.translate.argv, "--model") == "gpt-5.4-mini");
    g.translate["engine"] = "nonsense";
    CHECK(effective_engine(g, i.s) == "libretranslate");
}

TEST(discord_frames_and_activity) {
    const std::string f = discord_frame(DiscordOp::Handshake, "{\"v\":1}");
    CHECK(f.size() == 8 + 7 && f[0] == 0 && f[4] == 7 && f[5] == 0 && f.substr(8) == "{\"v\":1}");

    // Frames split across reads, and two in one read.
    DiscordFrameReader r;
    const std::string two = discord_frame(DiscordOp::Frame, "{\"evt\":\"READY\"}") + discord_frame(DiscordOp::Ping, "{}");
    DiscordOp op;
    std::string json;
    r.feed(two.data(), 5);
    CHECK(!r.next(op, json));
    r.feed(two.data() + 5, two.size() - 5);
    CHECK(r.next(op, json) && op == DiscordOp::Frame && json == "{\"evt\":\"READY\"}");
    CHECK(r.next(op, json) && op == DiscordOp::Ping && json == "{}");
    CHECK(!r.next(op, json) && !r.bad());
    DiscordFrameReader junk;
    junk.feed("\x09\0\0\0\0\0\0\0", 8);
    CHECK(!junk.next(op, json) && junk.bad());

    Json hs;
    CHECK(json_parse(discord_handshake_json("42"), hs) && hs.get_number("v") == 1 && hs.get_string("client_id") == "42");

    Settings s;
    Game local;
    local.title = "\xE3\x82\xA2\xE3\x83\x8D\xE3\x83\xA2\xE3\x82\xA4";  // アネモイ
    local.exe = "C:\\Games\\anemoi\\anemoi.exe";
    Game steam;
    steam.title = "Aokana";
    steam.source = Source::Steam;
    steam.steam_app = 1044620;
    CHECK(discord_enabled(local, s) && !discord_enabled(steam, s));
    steam.discord = Toggle::On;
    local.discord = Toggle::Off;
    CHECK(!discord_enabled(local, s) && discord_enabled(steam, s));
    s.discord = false;
    CHECK(!discord_enabled(steam, s));
    CHECK(discord_client_id(s) == kDiscordClientId);
    s.discord_client_id = "99";
    CHECK(discord_client_id(s) == "99");

    const DiscordActivity a = discord_activity(steam, 1796751295);
    CHECK(a.name == "Aokana" && a.details.empty() && a.state.empty() && a.start == 1796751295 && a.large_image == steam_cover_url(1044620));
    local.title.clear();
    CHECK(discord_activity(local, 1).name == "anemoi.exe" && discord_activity(local, 1).large_image.empty());
    local.discord_image = "https://example.org/c.jpg";
    CHECK(discord_activity(local, 1).large_image == "https://example.org/c.jpg");

    Json set;
    CHECK(json_parse(discord_set_activity_json(321, &a, "7"), set));
    CHECK(set.get_string("cmd") == "SET_ACTIVITY" && set.get_string("nonce") == "7");
    const Json* args = set.get("args");
    const Json* act = args ? args->get("activity") : nullptr;
    CHECK(args && args->get_number("pid") == 321 && act);
    if (act) {
        CHECK(act->get_string("name") == "Aokana" && act->get_number("type", -1) == 0);
        CHECK(!act->get("details") && !act->get("state"));
        const Json* ts = act->get("timestamps");
        CHECK(ts && ts->get_number("start") == 1796751295000.0);
        const Json* assets = act->get("assets");
        CHECK(assets && assets->get_string("large_image") == a.large_image);
    }
    Json cleared;
    CHECK(json_parse(discord_set_activity_json(321, nullptr, "8"), cleared) && cleared.get("args") &&
          !cleared.get("args")->get("activity"));
    // Discord's limit is 128 characters.
    DiscordActivity long_title;
    for (int i = 0; i < 200; ++i) long_title.name += "\xE3\x81\x82";
    Json lt;
    CHECK(json_parse(discord_set_activity_json(1, &long_title, "9"), lt));
    CHECK(lt.get("args")->get("activity")->get_string("name").size() == 128 * 3);

    const auto win = discord_ipc_paths(true, {});
    CHECK(win.size() == 10 && win[0] == "\\\\.\\pipe\\discord-ipc-0");
    const auto unix_paths = discord_ipc_paths(false, {"/run/user/1000/", "/tmp", "/tmp"});
    CHECK(unix_paths.size() == 10 * 2 * 4 && unix_paths[0] == "/run/user/1000/discord-ipc-0");
    CHECK(std::find(unix_paths.begin(), unix_paths.end(), "/tmp/app/com.discordapp.Discord/discord-ipc-3") !=
          unix_paths.end());
}
