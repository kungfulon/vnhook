// Where the launcher finds the rest of vnhook. In a package:
//
//   vnhook-launcher(.exe)   vnhook-translate(.exe)   vnhook-translate.ini
//   x86/  vnhook.dll vnhook-inject.exe vnhook.ini      (32-bit games)
//   x64/  vnhook.dll vnhook-inject.exe vnhook.ini      (64-bit games)
//   profiles/  learn/
//
// Run from a build tree, it also looks in the source tree's build/ (32-bit)
// and build64/ (64-bit) outputs. Settings can name any of them.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "library.h"

namespace vnhook::launcher {

struct Components {
    std::string hook32, hook64;  // folders with vnhook.dll and vnhook-inject.exe
    std::string translator;      // the vnhook-translate program
    std::string profiles;        // translation profiles
    std::string learn;           // vnlearn (holds vnlearn/ and requirements.txt)
    std::string repo;            // the source tree, when running from a build in one

    const std::string& hook(int bits) const { return bits == 64 ? hook64 : hook32; }
};

Components locate_components(const Settings& s, const std::string& program_dir);

// `dir` holds vnhook.dll and vnhook-inject.exe built for `bits`.
bool is_hook_dir(const std::string& dir, int bits);
bool is_learn_dir(const std::string& dir);
std::string injector_in(const std::string& hook_dir);

struct ProfileChoice {
    std::string id;     // translation: the file name; vnlearn: the profile id
    std::string title;  // for display
};
// Translation profiles (*.ini) in `dir`.
std::vector<ProfileChoice> translate_profiles(const std::string& dir);
// vnlearn's built-in game profiles (learn/vnlearn/profiles/*.toml), with their titles.
std::vector<ProfileChoice> learn_profiles(const std::string& learn_dir);

// The hook's settings as installed (vnhook.ini next to the DLL), for showing
// what a game's profile falls back to.
std::map<std::string, std::string> installed_hook_settings(const std::string& hook_dir);
// vnhook-translate.ini next to the translator, or the one Settings names.
std::map<std::string, std::string> installed_translate_settings(const Components& c, const Settings& s);

} // namespace vnhook::launcher
