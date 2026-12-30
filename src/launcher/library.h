// The game library: every game the user added, each with its own profile
// (how to start it, the hook's panel settings, the translator, vnlearn), and
// the launcher's global settings. Saved as library.json in the data folder.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace vnhook::launcher {

enum class Source { Steam, Local };

// How the hook gets into the game.
enum class StartMode {
    Auto,    // Steam games: Steam starts them, the hook attaches once the window shows;
             // others: started through the hook (vnhook-inject --launch)
    Launch,  // the hook starts the program and injects right away
    Attach,  // the program is started on its own; the hook attaches once its window shows
};

// A per-game choice that can defer to a default.
enum class Toggle { Auto, On, Off };

struct Game {
    std::string id;     // stable, unique in the library
    std::string title;
    std::string preset;  // a presets() id, or ""
    Source source = Source::Local;
    uint32_t steam_app = 0;
    std::string dir;   // install folder
    std::string exe;   // the game's program, a full path
    std::string args;  // extra arguments (games started through the hook)
    int bits = 0;      // 0: from the program's header
    StartMode start = StartMode::Auto;
    std::string cover;  // custom cover image; Steam games use Steam's

    // vnhook.ini keys this game sets differently (overlay_font_size = 0.04, ...).
    std::map<std::string, std::string> hook;

    Toggle translator = Toggle::Auto;   // Auto: on unless the game ships an official English
    std::string translate_profile;      // a file in profiles/ or a full path; "" for the generic prompt
    // vnhook-translate options this game sets (model, api, api_key, reasoning_effort, context, ...).
    std::map<std::string, std::string> translate;

    Toggle learn = Toggle::Auto;  // Auto: the global setting
    std::string learn_profile;    // vnlearn's game profile id; "" leaves vnlearn's choice

    // Wine (macOS, Linux): the wine program and prefix; "" for the global ones.
    std::string wine, wineprefix;

    Toggle discord = Toggle::Auto;  // Discord Rich Presence; Auto: on unless it is a Steam game
    std::string discord_image;      // the picture Discord shows (an https:// URL or an art asset's name); "" for Steam's cover

    int64_t added = 0;        // Unix time
    int64_t last_played = 0;  // Unix time, 0 = never
    int64_t play_seconds = 0;
};

struct Settings {
    // Components; "" means found automatically (see components.h).
    std::string hook32_dir, hook64_dir, translator, profiles_dir, learn_dir, steam_root;

    // Translator defaults; "" keeps what vnhook-translate.ini says.
    std::string api, model, api_key, reasoning_effort;
    std::string translate_config;  // another vnhook-translate.ini, or ""
    std::string engine = "llm";    // the translator's engine: llm | libretranslate (a game may say otherwise)
    std::string libre_url;         // LibreTranslate's server; "" for the one vnhook installs, started with each game
    std::string libre_key;         // for a LibreTranslate server that requires one
    int libre_port = 8766;         // the installed one's port
    bool libre_requested = false;  // the user chose to install LibreTranslate and it isn't done yet

    bool learn = true;       // start vnlearn with each game (once it is installed)
    bool learn_at_launch = false;  // start vnlearn when the launcher opens
    bool learn_requested = false;  // the user chose to install vnlearn and it isn't done yet
    std::string learn_url;   // a vnlearn server run elsewhere; "" for the installed one (see learn_server())
    int learn_port = 8765;   // the installed one's port
    bool learn_open = true;  // open its page when a game starts it (once per launcher run)
    std::string python;      // for installing vnlearn and LibreTranslate; "" finds one

    std::string wine, wineprefix;  // macOS, Linux

    bool discord = true;            // show the game being played on Discord (a game may say otherwise)
    std::string discord_client_id;  // the Discord application it shows as; "" for vnhook's

    std::string sort = "recent";  // recent | title
};

struct Library {
    Settings settings;
    std::vector<Game> games;

    Game* find(const std::string& id);
    const Game* find(const std::string& id) const;
    const Game* find_steam(uint32_t appid) const;
    const Game* find_program(const std::string& exe) const;
    // `base` made unique among the games' ids (base, base-2, base-3, ...).
    std::string unique_id(const std::string& base) const;
    void remove(const std::string& id);
};

// A missing file is an empty library (true); a damaged one is an error.
bool load_library(const std::string& path, Library& lib, std::string& err);
bool save_library(const std::string& path, const Library& lib, std::string& err);

std::string library_to_json(const Library& lib);
bool library_from_json(const std::string& text, Library& lib, std::string& err);

// A lower-case id made from a title ("Riddle Joker" -> "riddle-joker").
std::string slug(const std::string& title);

const char* source_name(Source s);
const char* start_mode_name(StartMode m);
const char* toggle_name(Toggle t);

} // namespace vnhook::launcher
