// Steam's installed games, read from its own files: libraryfolders.vdf lists
// the library folders, each steamapps/appmanifest_<id>.acf one game, and
// appcache/librarycache holds the cover art the Steam client shows.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace vnhook::launcher {

// Valve's KeyValues text format: "key" "value" pairs and "key" { ... } blocks.
struct VdfNode {
    std::string key, value;
    bool block = false;
    std::vector<VdfNode> children;

    // Child by key, ignoring ASCII case (Valve's files are inconsistent), or nullptr.
    const VdfNode* find(const std::string& key) const;
    std::string get(const std::string& key, const std::string& def = std::string()) const;
};

// Parses a whole file; the top-level entries become root.children.
bool vdf_parse(const std::string& text, VdfNode& root);

struct SteamApp {
    uint32_t appid = 0;
    std::string name;
    std::string library;  // the library folder (holds steamapps/)
    std::string dir;      // steamapps/common/<installdir>
    bool installed = false;  // fully installed, not mid-download
};

// A Steam installation: has steamapps/ (and usually steam.exe or the client).
bool is_steam_root(const std::string& dir);
// Where Steam usually lives on macOS and Linux, given the home directory.
std::vector<std::string> steam_root_candidates(const std::string& home);

// Library folders, the Steam folder itself first.
std::vector<std::string> steam_libraries(const std::string& steam_root);
// Every game with a manifest in any library, sorted by name.
std::vector<SteamApp> steam_apps(const std::string& steam_root);
bool find_steam_app(const std::string& steam_root, uint32_t appid, SteamApp& out);
// Parses one appmanifest_<id>.acf.
bool parse_app_manifest(const std::string& text, const std::string& library, SteamApp& out);

struct SteamArt {
    std::string cover;   // portrait, library_600x900
    std::string hero;    // wide banner, library_hero
    std::string logo;    // transparent title logo
    std::string header;  // landscape capsule
};
// Cover art in Steam's cache; any of the paths may be empty.
SteamArt steam_art(const std::string& steam_root, uint32_t appid);

std::string steam_run_url(uint32_t appid);    // starts the game through Steam
std::string steam_store_url(uint32_t appid);  // the game's page in the Steam client

} // namespace vnhook::launcher
