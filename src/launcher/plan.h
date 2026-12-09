// How to play a game: which programs to run, with which arguments, worked out
// from its profile before anything starts. Pure logic, so it is unit tested;
// session.cpp carries a plan out.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "components.h"
#include "library.h"
#include "system.h"

namespace vnhook::launcher {

struct PlanInput {
    const Game* game = nullptr;
    const Settings* settings = nullptr;
    const Components* components = nullptr;
    std::string data_dir;   // library.json's folder: settings files, logs, caches, vnlearn
    std::string timestamp;  // for transcript names, e.g. "20261209-153000"
    bool windows = sys::kWindows;
    // For vnlearn's first-time setup: the uv program, and a Python 3 to run
    // (its command, e.g. {"py", "-3"}); either may be missing.
    std::string uv;
    std::vector<std::string> python;
};

struct Plan {
    std::vector<std::string> errors;  // the game can't be played until these are fixed
    std::vector<std::string> notes;   // worth a line in the log

    int bits = 32;
    std::string program;  // the game's program file name
    std::string hook_dir;

    // Steam starts the game (steam_url); else start_game (attach mode) or the
    // injector itself (launch mode) does.
    std::string steam_url;
    bool start_game = false;
    sys::Command game;

    // The game's own hook settings, written to hook_settings_path before injecting.
    std::string hook_settings, hook_settings_path;
    uint16_t hook_port = 47100;

    // vnhook-inject, which stays until the game exits (--watch).
    sys::Command inject;

    bool translator = false;
    sys::Command translate;
    std::string transcript;

    bool learn = false;
    int learn_port = 8765;
    std::string learn_profile;            // vnlearn's game profile to select, or ""
    std::vector<sys::Command> learn_setup;  // first-time setup steps, in order (may be empty)
    std::string learn_installed_marker;   // written once the packages are installed
    sys::Command learn_run;
};

Plan make_plan(const PlanInput& in);

// vnhook-inject from the other build, attaching to `pid`, for when the first
// one found the game has the other bitness (exit code 3).
sys::Command inject_command_for_pid(const PlanInput& in, const Plan& plan, int bits, long pid);

// The game's effective choices, as the plan makes them (also shown in the UI).
bool translator_enabled(const Game& g);
bool learn_enabled(const Game& g, const Settings& s);
int game_bits(const Game& g);
// What Auto means for this game.
StartMode effective_start(const Game& g);

// A command line string split into arguments (double quotes group, as on Windows).
std::vector<std::string> split_args(const std::string& s);
// A path as a Windows program under Wine sees it: C:\... inside the prefix, Z:\... elsewhere.
std::string to_wine_path(const std::string& unix_path, const std::string& prefix);
// "--api-key KEY" shown as "--api-key ****", for logs.
std::string redact(const std::string& command_line);

} // namespace vnhook::launcher
