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
    // For installing vnlearn or LibreTranslate (extra_setup): the uv program,
    // and a Python 3.11+ to run (its command, e.g. {"py", "-3"}); either may
    // be missing.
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
    std::string hook_host = "127.0.0.1";  // what the hook listens on
    uint16_t hook_port = 47100;

    // vnhook-inject, which stays until the game exits (--watch).
    sys::Command inject;

    bool translator = false;
    std::string translate_engine = "llm";  // what the translator uses: llm | libretranslate
    sys::Command translate;
    std::string transcript;

    // LibreTranslate on this computer, started with the game when the
    // translator uses the one vnhook installs (see libre_setup()).
    bool libre = false;
    int libre_port = 8766;
    sys::Command libre_run;
    std::string libre_script;  // libre_serve_script(), written here before it starts

    // vnlearn, when it is wanted and installed (it is optional: see learn_setup()).
    // The launcher's LearnServer runs it (or keeps the one already running):
    // it outlives the session.
    bool learn = false;
    std::string learn_url;  // the vnlearn server run elsewhere to use; then nothing is started
    int learn_port = 8765;
    std::string learn_profile;  // vnlearn's game profile to select, or ""
    sys::Command learn_run;
};

Plan make_plan(const PlanInput& in);

// The vnlearn server run elsewhere that Settings name, as a full address
// ending in '/'; "" when they name none. "host" and "host:port" will do for
// http, the port being vnlearn's own by default. False when it isn't an address.
bool learn_server(const Settings& s, std::string& url, std::string& err);

// The command that serves vnlearn on Settings' port, from its installation;
// needs only in.settings, in.components and in.data_dir. False, with the
// reason, when it isn't found or isn't installed.
bool learn_command(const PlanInput& in, sys::Command& cmd, std::string& why);

// --- Optional parts, installed only when the user chooses to ------------------
// vnlearn (the study companion) and LibreTranslate (free machine translation)
// are Python programs, each with its own environment in the data folder.

enum class Extra { Learn, Libre };
constexpr int kExtras = 2;
const char* extra_name(Extra e);  // "vnlearn", "LibreTranslate"

// Both need Python 3.11 or later.
constexpr int kPythonMajor = 3, kPythonMinor = 11;

// The LibreTranslate release installed (later ones are tried when it changes).
constexpr const char* kLibrePackage = "libretranslate==1.10.0";

struct PyStep {
    enum Kind { MakeEnvironment, Packages, Data };
    Kind kind;
    std::string what;  // for the user: "Installing its Python packages"
    sys::Command cmd;
};

// Where an optional part lives and what installing it still takes.
struct PySetup {
    bool found = false;       // it can be installed (vnlearn: its sources are there)
    bool dev = false;         // a checkout's learn/.venv, used as it is
    std::string venv, data;   // its Python environment and data folder
    std::string python;       // the environment's Python
    std::vector<std::pair<std::string, std::string>> env;  // for running it
    std::string marker;       // written once the packages are in ("" in a checkout)
    bool installed = false;   // ready to run
    // The environment must be made, and PlanInput names neither uv nor a
    // Python to make it with: `steps` lack that first step.
    bool needs_python = false;
    std::vector<PyStep> steps;  // what installing it still takes, in order
};
PySetup learn_setup(const PlanInput& in);
// LibreTranslate with its Japanese and English models; everything it keeps
// (models, caches) stays in <data>/libretranslate.
PySetup libre_setup(const PlanInput& in);
PySetup extra_setup(Extra e, const PlanInput& in);
// The Python script that starts the installed LibreTranslate (Plan::libre_script).
const char* libre_serve_script();

// "Python 3.12.1" or "3.12.1" -> 3, 12, 1. False if it isn't a version.
bool parse_python_version(const std::string& text, int& major, int& minor, int& patch);
bool python_new_enough(int major, int minor);
// Pythons to try for an environment, in order: the one named in Settings,
// else the usual commands of the system.
std::vector<std::vector<std::string>> python_candidates(const Settings& s, bool windows);

// vnhook-inject from the other build, attaching to `pid`, for when the first
// one found the game has the other bitness (exit code 3).
sys::Command inject_command_for_pid(const PlanInput& in, const Plan& plan, int bits, long pid);

// The game's effective choices, as the plan makes them (also shown in the UI).
bool translator_enabled(const Game& g);
// The translator's engine for the game: its Translation tab's, else Settings'.
std::string effective_engine(const Game& g, const Settings& s);
bool learn_enabled(const Game& g, const Settings& s);
int game_bits(const Game& g);
// What Auto means for this game.
StartMode effective_start(const Game& g);

// A command line string split into arguments (double quotes group, as on Windows).
std::vector<std::string> split_args(const std::string& s);
// A path as a Windows program under Wine sees it: C:\... inside the prefix, Z:\... elsewhere.
std::string to_wine_path(const std::string& unix_path, const std::string& prefix);
// "--api-key KEY" (and --libretranslate-key) shown as "--api-key ****", for logs.
std::string redact(const std::string& command_line);

} // namespace vnhook::launcher
