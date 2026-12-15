// The launcher's look (colors, fonts) and the small widgets its pages share.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "imgui.h"
#include "system.h"

namespace vnhook::launcher::ui {

// Colors, as ImGui's packed ABGR.
namespace color {
constexpr ImU32 rgb(uint32_t hex, uint32_t alpha = 255) {
    return (alpha << 24) | ((hex & 0xFF) << 16) | (hex & 0xFF00) | ((hex >> 16) & 0xFF);
}
constexpr ImU32 kBackground = rgb(0x14161B);
constexpr ImU32 kSidebar = rgb(0x1A1D23);
constexpr ImU32 kPanel = rgb(0x1E2128);
constexpr ImU32 kBorder = rgb(0x2B3039);
constexpr ImU32 kText = rgb(0xE7E9EC);
constexpr ImU32 kDim = rgb(0x8C939E);
constexpr ImU32 kAccent = rgb(0x6A9CFF);
constexpr ImU32 kPlay = rgb(0x3FA25B);
constexpr ImU32 kPlayHover = rgb(0x4DB86A);
constexpr ImU32 kStop = rgb(0xB8483F);
constexpr ImU32 kStopHover = rgb(0xCC5A50);
constexpr ImU32 kWarn = rgb(0xE5B454);
constexpr ImU32 kError = rgb(0xF07167);
constexpr ImU32 kGood = rgb(0x5BC77A);
} // namespace color

// Styles ImGui for `scale` (the display's DPI scale); call again when it changes.
void apply_theme(float scale);
// The UI font, with Japanese and symbol fonts merged in; and a bold one for titles.
void load_fonts();
ImFont* bold_font();
constexpr float kFontSize = 16.0f;

// Text helpers.
void text_colored(ImU32 col, const char* text);
void text_dim(const char* text);
void text_wrapped_dim(const char* text);
void help_marker(const char* text);
// `text` cut to `width` pixels with an ellipsis.
std::string ellipsize(const std::string& text, float width);
std::string format_duration(int64_t seconds);  // "3 h 20 min"
std::string format_ago(int64_t when, int64_t now);  // "2 days ago", "never"

// A small rounded label drawn inline.
void pill(const char* text, ImU32 bg, ImU32 fg = color::kText);
// A filled button in `bg` (Play, Stop).
bool colored_button(const char* label, ImU32 bg, ImU32 hover, const ImVec2& size = ImVec2(0, 0));

bool input_text(const char* id, std::string& value, const char* hint = nullptr, ImGuiInputTextFlags flags = 0);
// A path field with a Browse button that opens the system's file (or folder) dialog.
bool path_input(const char* id, std::string& path, const char* hint, bool folder, const char* dialog_title,
                const std::vector<sys::FileFilter>& filters = {});

// Two-column forms: labels on the left, controls filling the right. A form
// with setting_*() rows passes reset_column: every row then leaves room for
// their Reset button, so that all its controls end on one line.
bool begin_form(const char* id, bool reset_column = false);
void end_form();
// Starts a row; the next control fills the value column.
void form_label(const char* label, const char* help = nullptr);
void form_section(const char* title);
// The width a control has from the cursor: the rest of the line, less the
// Reset column in a form that has one.
float value_width();

// Rows for a setting stored as text in `values` (a game's overrides of
// vnhook.ini or vnhook-translate.ini). An absent key shows `def`, the value
// it falls back to; changing the control stores a value, and Reset removes it.
using Values = std::map<std::string, std::string>;
bool setting_text(const char* label, Values& values, const char* key, const std::string& def, const char* help,
                  const char* hint = nullptr, ImGuiInputTextFlags flags = 0);
bool setting_float(const char* label, Values& values, const char* key, float def, float min, float max,
                   const char* format, const char* help);
bool setting_int(const char* label, Values& values, const char* key, int def, int min, int max, const char* help);
bool setting_bool(const char* label, Values& values, const char* key, bool def, const char* help);
// `options`: (value, label) pairs.
bool setting_choice(const char* label, Values& values, const char* key, const std::string& def,
                    const std::vector<std::pair<std::string, std::string>>& options, const char* help);

} // namespace vnhook::launcher::ui
