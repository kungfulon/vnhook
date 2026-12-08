// "Aokana - Four Rhythms Across the Blue" (Steam): a Unity game whose own
// script engine (ScriptAokana) runs on Mono. Its script carries the original
// Japanese and the official English for every line, so the hook hands out
// both, and the overlay can show the official translation without a
// translator.
#pragma once

#include <functional>
#include <string>

#include "engine.h"

namespace vnhook {

class Broadcaster;

// What the overlay shows. Auto: English while the game shows Japanese, and
// the Japanese original while it shows another language.
enum class OfficialOverlay { Auto, English, Japanese };

// The overlay_language value of vnhook.ini: auto (or empty), en, ja.
OfficialOverlay parse_official_overlay(const std::string& value);

// Hooks the game on a background thread once its scripts are loaded, then
// calls `done` (on that thread) with the outcome. Events are published to
// `out`, which must outlive the process, and mirrored into overlay_model().
void install_aokana_hooks(Broadcaster& out, OfficialOverlay overlay, std::function<void(const InstallReport&)> done);

} // namespace vnhook
