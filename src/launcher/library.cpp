#include "library.h"

#include <cctype>

#include "../common/json.h"
#include "fs.h"

namespace vnhook::launcher {

Game* Library::find(const std::string& id) {
    for (auto& g : games) {
        if (g.id == id) return &g;
    }
    return nullptr;
}

const Game* Library::find(const std::string& id) const {
    for (const auto& g : games) {
        if (g.id == id) return &g;
    }
    return nullptr;
}

const Game* Library::find_steam(uint32_t appid) const {
    for (const auto& g : games) {
        if (g.source == Source::Steam && g.steam_app == appid) return &g;
    }
    return nullptr;
}

const Game* Library::find_program(const std::string& exe) const {
    const std::string want = fs::normalize(exe);
    for (const auto& g : games) {
        if (!g.exe.empty() && fs::iequals(fs::normalize(g.exe), want)) return &g;
    }
    return nullptr;
}

std::string Library::unique_id(const std::string& base) const {
    const std::string b = base.empty() ? "game" : base;
    if (!find(b)) return b;
    for (int n = 2;; ++n) {
        std::string id = b + "-" + std::to_string(n);
        if (!find(id)) return id;
    }
}

void Library::remove(const std::string& id) {
    for (auto it = games.begin(); it != games.end(); ++it) {
        if (it->id == id) {
            games.erase(it);
            return;
        }
    }
}

std::string slug(const std::string& title) {
    std::string out;
    for (unsigned char c : title) {
        if (std::isalnum(c)) {
            out += static_cast<char>(std::tolower(c));
        } else if (!out.empty() && out.back() != '-') {
            out += '-';
        }
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    return out.empty() ? "game" : out;
}

const char* source_name(Source s) {
    return s == Source::Steam ? "steam" : "local";
}

const char* start_mode_name(StartMode m) {
    switch (m) {
    case StartMode::Launch: return "launch";
    case StartMode::Attach: return "attach";
    default: return "auto";
    }
}

const char* toggle_name(Toggle t) {
    switch (t) {
    case Toggle::On: return "on";
    case Toggle::Off: return "off";
    default: return "auto";
    }
}

namespace {

Toggle parse_toggle(const std::string& s) {
    return s == "on" ? Toggle::On : s == "off" ? Toggle::Off : Toggle::Auto;
}

StartMode parse_start(const std::string& s) {
    return s == "launch" ? StartMode::Launch : s == "attach" ? StartMode::Attach : StartMode::Auto;
}

Json str(const std::string& s) { return Json::make_string(s); }
Json num(double v) { return Json::make_number(v); }

Json string_map(const std::map<std::string, std::string>& m) {
    Json o = Json::make_object();
    for (const auto& kv : m) o.set(kv.first, str(kv.second));
    return o;
}

void read_map(const Json* j, std::map<std::string, std::string>& m) {
    m.clear();
    if (!j || j->kind != Json::Object) return;
    for (const auto& kv : j->members) {
        if (kv.second.kind == Json::String) m[kv.first] = kv.second.s;
        else if (kv.second.kind == Json::Number) m[kv.first] = json_serialize(kv.second);
    }
}

Json game_json(const Game& g) {
    Json o = Json::make_object();
    o.set("id", str(g.id));
    o.set("title", str(g.title));
    if (!g.preset.empty()) o.set("preset", str(g.preset));
    o.set("source", str(source_name(g.source)));
    if (g.steam_app) o.set("steam_app", num(g.steam_app));
    o.set("dir", str(g.dir));
    o.set("exe", str(g.exe));
    if (!g.args.empty()) o.set("args", str(g.args));
    if (g.bits) o.set("bits", num(g.bits));
    o.set("start", str(start_mode_name(g.start)));
    if (!g.cover.empty()) o.set("cover", str(g.cover));
    o.set("hook", string_map(g.hook));
    o.set("translator", str(toggle_name(g.translator)));
    o.set("translate_profile", str(g.translate_profile));
    o.set("translate", string_map(g.translate));
    o.set("learn", str(toggle_name(g.learn)));
    o.set("learn_profile", str(g.learn_profile));
    if (!g.wine.empty()) o.set("wine", str(g.wine));
    if (!g.wineprefix.empty()) o.set("wineprefix", str(g.wineprefix));
    o.set("discord", str(toggle_name(g.discord)));
    if (!g.discord_image.empty()) o.set("discord_image", str(g.discord_image));
    o.set("added", num(static_cast<double>(g.added)));
    o.set("last_played", num(static_cast<double>(g.last_played)));
    o.set("play_seconds", num(static_cast<double>(g.play_seconds)));
    return o;
}

Game game_from(const Json& o) {
    Game g;
    g.id = o.get_string("id");
    g.title = o.get_string("title");
    g.preset = o.get_string("preset");
    g.source = o.get_string("source") == "steam" ? Source::Steam : Source::Local;
    g.steam_app = static_cast<uint32_t>(o.get_number("steam_app", 0));
    g.dir = o.get_string("dir");
    g.exe = o.get_string("exe");
    g.args = o.get_string("args");
    g.bits = static_cast<int>(o.get_number("bits", 0));
    if (g.bits != 32 && g.bits != 64) g.bits = 0;
    g.start = parse_start(o.get_string("start"));
    g.cover = o.get_string("cover");
    read_map(o.get("hook"), g.hook);
    g.translator = parse_toggle(o.get_string("translator"));
    g.translate_profile = o.get_string("translate_profile");
    read_map(o.get("translate"), g.translate);
    g.learn = parse_toggle(o.get_string("learn"));
    g.learn_profile = o.get_string("learn_profile");
    g.wine = o.get_string("wine");
    g.wineprefix = o.get_string("wineprefix");
    g.discord = parse_toggle(o.get_string("discord"));
    g.discord_image = o.get_string("discord_image");
    g.added = static_cast<int64_t>(o.get_number("added", 0));
    g.last_played = static_cast<int64_t>(o.get_number("last_played", 0));
    g.play_seconds = static_cast<int64_t>(o.get_number("play_seconds", 0));
    return g;
}

Json settings_json(const Settings& s) {
    Json o = Json::make_object();
    o.set("hook32_dir", str(s.hook32_dir));
    o.set("hook64_dir", str(s.hook64_dir));
    o.set("translator", str(s.translator));
    o.set("profiles_dir", str(s.profiles_dir));
    o.set("learn_dir", str(s.learn_dir));
    o.set("steam_root", str(s.steam_root));
    o.set("api", str(s.api));
    o.set("model", str(s.model));
    o.set("api_key", str(s.api_key));
    o.set("reasoning_effort", str(s.reasoning_effort));
    o.set("translate_config", str(s.translate_config));
    o.set("engine", str(s.engine));
    o.set("libretranslate_url", str(s.libre_url));
    o.set("libretranslate_key", str(s.libre_key));
    o.set("libretranslate_port", num(s.libre_port));
    o.set("libretranslate_requested", Json::make_bool(s.libre_requested));
    o.set("learn", Json::make_bool(s.learn));
    o.set("learn_requested", Json::make_bool(s.learn_requested));
    o.set("learn_at_launch", Json::make_bool(s.learn_at_launch));
    o.set("learn_url", str(s.learn_url));
    o.set("learn_port", num(s.learn_port));
    o.set("learn_open", Json::make_bool(s.learn_open));
    o.set("python", str(s.python));
    o.set("wine", str(s.wine));
    o.set("wineprefix", str(s.wineprefix));
    o.set("discord", Json::make_bool(s.discord));
    o.set("discord_client_id", str(s.discord_client_id));
    o.set("sort", str(s.sort));
    return o;
}

Settings settings_from(const Json& o) {
    Settings s;
    s.hook32_dir = o.get_string("hook32_dir");
    s.hook64_dir = o.get_string("hook64_dir");
    s.translator = o.get_string("translator");
    s.profiles_dir = o.get_string("profiles_dir");
    s.learn_dir = o.get_string("learn_dir");
    s.steam_root = o.get_string("steam_root");
    s.api = o.get_string("api");
    s.model = o.get_string("model");
    s.api_key = o.get_string("api_key");
    s.reasoning_effort = o.get_string("reasoning_effort");
    s.translate_config = o.get_string("translate_config");
    s.engine = o.get_string("engine", "llm") == "libretranslate" ? "libretranslate" : "llm";
    s.libre_url = o.get_string("libretranslate_url");
    s.libre_key = o.get_string("libretranslate_key");
    s.libre_port = static_cast<int>(o.get_number("libretranslate_port", 8766));
    if (s.libre_port <= 0 || s.libre_port > 65535) s.libre_port = 8766;
    s.libre_requested = o.get_bool("libretranslate_requested", false);
    s.learn = o.get_bool("learn", true);
    s.learn_requested = o.get_bool("learn_requested", false);
    s.learn_at_launch = o.get_bool("learn_at_launch", false);
    s.learn_url = o.get_string("learn_url");
    s.learn_port = static_cast<int>(o.get_number("learn_port", 8765));
    if (s.learn_port <= 0 || s.learn_port > 65535) s.learn_port = 8765;
    s.learn_open = o.get_bool("learn_open", true);
    s.python = o.get_string("python");
    s.wine = o.get_string("wine");
    s.wineprefix = o.get_string("wineprefix");
    s.discord = o.get_bool("discord", true);
    s.discord_client_id = o.get_string("discord_client_id");
    s.sort = o.get_string("sort", "recent");
    return s;
}

} // namespace

std::string library_to_json(const Library& lib) {
    Json root = Json::make_object();
    root.set("version", num(1));
    root.set("settings", settings_json(lib.settings));
    Json games = Json::make_array();
    for (const auto& g : lib.games) games.items.push_back(game_json(g));
    root.set("games", std::move(games));
    return json_serialize(root, 2) + "\n";
}

bool library_from_json(const std::string& text, Library& lib, std::string& err) {
    Json root;
    if (!json_parse(text, root) || root.kind != Json::Object) {
        err = "not a JSON object";
        return false;
    }
    Library out;
    if (const Json* s = root.get("settings"); s && s->kind == Json::Object) out.settings = settings_from(*s);
    if (const Json* games = root.get("games"); games && games->kind == Json::Array) {
        for (const auto& j : games->items) {
            if (j.kind != Json::Object) continue;
            Game g = game_from(j);
            if (g.id.empty() || out.find(g.id)) g.id = out.unique_id(slug(g.title));
            out.games.push_back(std::move(g));
        }
    }
    lib = std::move(out);
    return true;
}

bool load_library(const std::string& path, Library& lib, std::string& err) {
    std::string text;
    if (!fs::read_file(path, text)) {
        lib = Library();
        if (!fs::exists(path)) return true;
        err = "cannot read " + path;
        return false;
    }
    if (!library_from_json(text, lib, err)) {
        err = path + ": " + err;
        return false;
    }
    return true;
}

bool save_library(const std::string& path, const Library& lib, std::string& err) {
    return fs::write_file_atomic(path, library_to_json(lib), err);
}

} // namespace vnhook::launcher
