// KiriKiri (TVP) games that run their scenario with KAG.
#pragma once

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "engine.h"

namespace vnhook {

class Broadcaster;

// Speakers and choices are whatever a game's own macros make of them. Each
// entry is a macro name and the attribute holding the speaker or option
// text, e.g. Re:LieF's [name src=日向子] and [choice label="賛成"].
struct KagConfig {
    std::vector<std::pair<std::string, std::string>> name_macros;    // set the speaker
    std::vector<std::pair<std::string, std::string>> noname_macros;  // clear it (attribute unused)
    std::vector<std::pair<std::string, std::string>> choice_macros;  // add an option
};

// Reads the kag_name / kag_noname / kag_choice values of vnhook.ini
// ("macro:attribute ..."). Empty values keep the defaults, which match
// Re:LieF; "none" disables an entry.
KagConfig parse_kag_config(const std::string& name, const std::string& noname, const std::string& choice);

// True when the host program is a KiriKiri core.
bool is_kirikiri();

// Hooks the game on a background thread once its KAG scripts are running,
// then calls `done` (on that thread) with the outcome. Events are published
// to `out`, which must outlive the process, and mirrored into overlay_model().
void install_kirikiri_hooks(Broadcaster& out, const KagConfig& cfg, std::function<void(const InstallReport&)> done);

} // namespace vnhook
