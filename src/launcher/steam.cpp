#include "steam.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

#include "fs.h"

namespace vnhook::launcher {

const VdfNode* VdfNode::find(const std::string& k) const {
    for (const auto& c : children) {
        if (fs::iequals(c.key, k)) return &c;
    }
    return nullptr;
}

std::string VdfNode::get(const std::string& k, const std::string& def) const {
    const VdfNode* c = find(k);
    return c && !c->block ? c->value : def;
}

namespace {

struct VdfLexer {
    const std::string& t;
    size_t i = 0;

    enum Kind { End, Open, Close, Text, Error };

    void skip_space() {
        for (;;) {
            while (i < t.size() && std::isspace(static_cast<unsigned char>(t[i]))) ++i;
            if (i + 1 < t.size() && t[i] == '/' && t[i + 1] == '/') {
                while (i < t.size() && t[i] != '\n') ++i;
                continue;
            }
            return;
        }
    }

    Kind next(std::string& text) {
        for (;;) {
            skip_space();
            if (i >= t.size()) return End;
            char c = t[i];
            if (c == '{') { ++i; return Open; }
            if (c == '}') { ++i; return Close; }
            if (c == '[') {
                // A platform conditional such as [$WIN32]: ignored.
                size_t close = t.find(']', i);
                if (close == std::string::npos) return Error;
                i = close + 1;
                continue;
            }
            text.clear();
            if (c == '"') {
                ++i;
                while (i < t.size() && t[i] != '"') {
                    if (t[i] == '\\' && i + 1 < t.size()) {
                        char e = t[++i];
                        text += e == 'n' ? '\n' : e == 't' ? '\t' : e;
                    } else {
                        text += t[i];
                    }
                    ++i;
                }
                if (i >= t.size()) return Error;
                ++i;
                return Text;
            }
            while (i < t.size() && !std::isspace(static_cast<unsigned char>(t[i])) && t[i] != '{' && t[i] != '}' &&
                   t[i] != '"') {
                text += t[i++];
            }
            return Text;
        }
    }
};

// Reads entries until the closing brace (nested) or the end (top level).
bool parse_entries(VdfLexer& lex, VdfNode& parent, bool nested, int depth) {
    if (depth > 64) return false;
    std::string key, value;
    for (;;) {
        VdfLexer::Kind k = lex.next(key);
        if (k == VdfLexer::End) return !nested;
        if (k == VdfLexer::Close) return nested;
        if (k != VdfLexer::Text) return false;
        VdfNode node;
        node.key = key;
        VdfLexer::Kind v = lex.next(value);
        if (v == VdfLexer::Text) {
            node.value = value;
        } else if (v == VdfLexer::Open) {
            node.block = true;
            if (!parse_entries(lex, node, true, depth + 1)) return false;
        } else {
            return false;
        }
        parent.children.push_back(std::move(node));
    }
}

} // namespace

bool vdf_parse(const std::string& text, VdfNode& root) {
    root = VdfNode();
    root.block = true;
    VdfLexer lex{text};
    return parse_entries(lex, root, false, 0);
}

bool is_steam_root(const std::string& dir) {
    return fs::is_dir(fs::join(dir, "steamapps"));
}

std::vector<std::string> steam_root_candidates(const std::string& home) {
    if (home.empty()) return {};
    return {
        fs::join(home, "Library/Application Support/Steam"),            // macOS
        fs::join(home, ".steam/steam"),                                  // Linux
        fs::join(home, ".local/share/Steam"),                            // Linux
        fs::join(home, ".var/app/com.valvesoftware.Steam/.local/share/Steam"),  // Flatpak
    };
}

std::vector<std::string> steam_libraries(const std::string& steam_root) {
    std::vector<std::string> out;
    auto add = [&](const std::string& p) {
        if (p.empty()) return;
        const std::string n = fs::normalize(p);
        for (const auto& o : out) {
            if (fs::iequals(fs::normalize(o), n)) return;
        }
        out.push_back(p);
    };
    add(steam_root);
    std::string text;
    if (!fs::read_file(fs::join(steam_root, "steamapps/libraryfolders.vdf"), text)) return out;
    VdfNode root;
    if (!vdf_parse(text, root)) return out;
    const VdfNode* folders = root.find("libraryfolders");
    if (!folders) folders = root.find("LibraryFolders");
    if (!folders) return out;
    for (const auto& entry : folders->children) {
        // Current format: "0" { "path" "..." }; before 2021: "1" "D:\\Library".
        if (entry.block) add(entry.get("path"));
        else if (!entry.key.empty() && std::isdigit(static_cast<unsigned char>(entry.key[0]))) add(entry.value);
    }
    return out;
}

bool parse_app_manifest(const std::string& text, const std::string& library, SteamApp& out) {
    VdfNode root;
    if (!vdf_parse(text, root)) return false;
    const VdfNode* st = root.find("AppState");
    if (!st) return false;
    const std::string id = st->get("appid");
    const std::string installdir = st->get("installdir");
    if (id.empty() || installdir.empty()) return false;
    out = SteamApp();
    out.appid = static_cast<uint32_t>(std::strtoul(id.c_str(), nullptr, 10));
    out.name = st->get("name");
    if (out.name.empty()) out.name = installdir;
    out.library = library;
    out.dir = fs::join(fs::join(library, "steamapps/common"), installdir);
    // StateFlags bit 2 (4): fully installed.
    const unsigned long flags = std::strtoul(st->get("StateFlags", "0").c_str(), nullptr, 10);
    out.installed = (flags & 4) != 0;
    return out.appid != 0;
}

std::vector<SteamApp> steam_apps(const std::string& steam_root) {
    std::vector<SteamApp> out;
    for (const auto& lib : steam_libraries(steam_root)) {
        const std::string apps = fs::join(lib, "steamapps");
        for (const auto& name : fs::list(apps, fs::Entries::Files)) {
            if (name.compare(0, 12, "appmanifest_") != 0 || fs::extension(name) != ".acf") continue;
            std::string text;
            SteamApp app;
            if (!fs::read_file(fs::join(apps, name), text) || !parse_app_manifest(text, lib, app)) continue;
            bool dup = false;
            for (const auto& o : out) dup = dup || o.appid == app.appid;
            if (!dup) out.push_back(std::move(app));
        }
    }
    std::sort(out.begin(), out.end(),
              [](const SteamApp& a, const SteamApp& b) { return fs::lower(a.name) < fs::lower(b.name); });
    return out;
}

bool find_steam_app(const std::string& steam_root, uint32_t appid, SteamApp& out) {
    const std::string file = "appmanifest_" + std::to_string(appid) + ".acf";
    for (const auto& lib : steam_libraries(steam_root)) {
        std::string text;
        if (fs::read_file(fs::join(fs::join(lib, "steamapps"), file), text) && parse_app_manifest(text, lib, out))
            return true;
    }
    return false;
}

SteamArt steam_art(const std::string& steam_root, uint32_t appid) {
    SteamArt art;
    const std::string cache = fs::join(steam_root, "appcache/librarycache");
    const std::string id = std::to_string(appid);
    // Steam since 2024: librarycache/<appid>/[<hash>/]library_600x900.jpg ...
    const std::string dir = fs::join(cache, id);
    auto look = [&](const char* name) -> std::string {
        std::string direct = fs::join(dir, name);
        if (fs::is_file(direct)) return direct;
        for (const auto& sub : fs::list(dir, fs::Entries::Dirs)) {
            std::string p = fs::join(fs::join(dir, sub), name);
            if (fs::is_file(p)) return p;
        }
        return {};
    };
    // Before: librarycache/<appid>_library_600x900.jpg ...
    auto old = [&](const char* suffix) -> std::string {
        std::string p = fs::join(cache, id + suffix);
        return fs::is_file(p) ? p : std::string();
    };
    art.cover = look("library_600x900.jpg");
    if (art.cover.empty()) art.cover = old("_library_600x900.jpg");
    art.hero = look("library_hero.jpg");
    if (art.hero.empty()) art.hero = old("_library_hero.jpg");
    art.logo = look("logo.png");
    if (art.logo.empty()) art.logo = old("_logo.png");
    art.header = look("library_header.jpg");
    if (art.header.empty()) art.header = look("header.jpg");
    if (art.header.empty()) art.header = old("_header.jpg");
    return art;
}

std::string steam_run_url(uint32_t appid) {
    return "steam://rungameid/" + std::to_string(appid);
}

std::string steam_store_url(uint32_t appid) {
    return "steam://nav/games/details/" + std::to_string(appid);
}

} // namespace vnhook::launcher
