// The games vnhook was tested on, so the library can recognize them (by Steam
// app id or program name) and fill in what each needs.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace vnhook::launcher {

struct Preset {
    const char* id;          // also the vnlearn profile's id
    const char* title;
    const char* exe;         // the game's program
    const char* folder_hint; // for a generic program name (SiglusEngine.exe): part of the folder name, or nullptr
    uint32_t steam_app;      // 0: not on Steam
    const char* engine;
    int bits;
    // Ships the official English with the Japanese script: no translator.
    bool official_english;
    // The hook shows a panel (false where the game shows both languages itself).
    bool overlay;
    // The hook must be in place before the first line (start the game through it).
    bool start_through_hook;
    const char* translate_profile;  // file in profiles/, or nullptr
    const char* note;               // one or two sentences for the game page
};

const std::vector<Preset>& presets();
const Preset* find_preset(const std::string& id);
const Preset* find_preset_by_steam(uint32_t appid);
// By program name; `folder` (the game's folder) settles generic names.
const Preset* find_preset_by_program(const std::string& exe_name, const std::string& folder);

} // namespace vnhook::launcher
