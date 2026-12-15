#include "widgets.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "fs.h"
#include "misc/cpp/imgui_stdlib.h"

namespace vnhook::launcher::ui {

namespace {
ImFont* g_bold = nullptr;
bool g_in_form = false, g_reset_column = false;  // the form being drawn (forms don't nest)

ImVec4 v4(ImU32 c) {
    return ImGui::ColorConvertU32ToFloat4(c);
}

// A setting row's Reset button, and the room kept for it when it isn't shown.
float reset_width() {
    return ImGui::CalcTextSize("Reset").x + ImGui::GetStyle().FramePadding.x * 2;
}
} // namespace

void apply_theme(float scale) {
    ImGuiStyle& s = ImGui::GetStyle();
    s = ImGuiStyle();
    s.WindowPadding = ImVec2(16, 16);
    s.FramePadding = ImVec2(10, 6);
    s.ItemSpacing = ImVec2(10, 8);
    s.ItemInnerSpacing = ImVec2(8, 6);
    s.CellPadding = ImVec2(8, 6);
    s.ScrollbarSize = 12;
    s.GrabMinSize = 10;
    s.WindowRounding = 8;
    s.ChildRounding = 6;
    s.FrameRounding = 6;
    s.PopupRounding = 6;
    s.ScrollbarRounding = 6;
    s.GrabRounding = 6;
    s.TabRounding = 6;
    s.WindowBorderSize = 1;
    s.ChildBorderSize = 0;
    s.PopupBorderSize = 1;
    s.FrameBorderSize = 0;
    s.TabBarBorderSize = 1;
    s.SeparatorTextBorderSize = 1;
    s.WindowTitleAlign = ImVec2(0.5f, 0.5f);

    ImVec4* c = s.Colors;
    c[ImGuiCol_Text] = v4(color::kText);
    c[ImGuiCol_TextDisabled] = v4(color::kDim);
    c[ImGuiCol_WindowBg] = v4(color::kBackground);
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = v4(color::rgb(0x1F232A, 250));
    c[ImGuiCol_Border] = v4(color::kBorder);
    c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_FrameBg] = v4(color::rgb(0x262A32));
    c[ImGuiCol_FrameBgHovered] = v4(color::rgb(0x2E333D));
    c[ImGuiCol_FrameBgActive] = v4(color::rgb(0x353B47));
    c[ImGuiCol_TitleBg] = v4(color::kPanel);
    c[ImGuiCol_TitleBgActive] = v4(color::kPanel);
    c[ImGuiCol_TitleBgCollapsed] = v4(color::kPanel);
    c[ImGuiCol_MenuBarBg] = v4(color::kSidebar);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = v4(color::rgb(0x353A44));
    c[ImGuiCol_ScrollbarGrabHovered] = v4(color::rgb(0x434957));
    c[ImGuiCol_ScrollbarGrabActive] = v4(color::rgb(0x4E5564));
    c[ImGuiCol_CheckMark] = v4(color::kAccent);
    c[ImGuiCol_SliderGrab] = v4(color::kAccent);
    c[ImGuiCol_SliderGrabActive] = v4(color::rgb(0x8AB2FF));
    c[ImGuiCol_Button] = v4(color::rgb(0x2A2F38));
    c[ImGuiCol_ButtonHovered] = v4(color::rgb(0x353B46));
    c[ImGuiCol_ButtonActive] = v4(color::rgb(0x404756));
    c[ImGuiCol_Header] = v4(color::rgb(0x6A9CFF, 52));
    c[ImGuiCol_HeaderHovered] = v4(color::rgb(0x6A9CFF, 36));
    c[ImGuiCol_HeaderActive] = v4(color::rgb(0x6A9CFF, 70));
    c[ImGuiCol_Separator] = v4(color::kBorder);
    c[ImGuiCol_SeparatorHovered] = v4(color::kAccent);
    c[ImGuiCol_SeparatorActive] = v4(color::kAccent);
    c[ImGuiCol_ResizeGrip] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ResizeGripHovered] = v4(color::rgb(0x6A9CFF, 100));
    c[ImGuiCol_ResizeGripActive] = v4(color::kAccent);
    c[ImGuiCol_Tab] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TabHovered] = v4(color::rgb(0x2E333D));
    c[ImGuiCol_TabSelected] = v4(color::rgb(0x2A2F38));
    c[ImGuiCol_TabSelectedOverline] = v4(color::kAccent);
    c[ImGuiCol_TabDimmed] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TabDimmedSelected] = v4(color::rgb(0x2A2F38));
    c[ImGuiCol_TableHeaderBg] = v4(color::rgb(0x22262D));
    c[ImGuiCol_TableBorderStrong] = v4(color::kBorder);
    c[ImGuiCol_TableBorderLight] = v4(color::rgb(0x252A32));
    c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableRowBgAlt] = v4(color::rgb(0xFFFFFF, 6));
    c[ImGuiCol_TextSelectedBg] = v4(color::rgb(0x6A9CFF, 90));
    c[ImGuiCol_TextLink] = v4(color::kAccent);
    c[ImGuiCol_NavCursor] = v4(color::kAccent);
    c[ImGuiCol_ModalWindowDimBg] = v4(color::rgb(0x000000, 150));

    s.ScaleAllSizes(scale);
    s.FontScaleDpi = scale;
}

namespace {

// The first of `paths` that exists.
const char* first_existing(std::initializer_list<const char*> paths) {
    for (const char* p : paths) {
        if (fs::is_file(p)) return p;
    }
    return nullptr;
}

// `main_face`: the font's index in a collection (.ttc).
ImFont* add_font(const char* main, const char* japanese, const char* symbols, int main_face = 0) {
    ImGuiIO& io = ImGui::GetIO();
    if (!main) return nullptr;
    ImFontConfig config;
    config.FontNo = main_face;
    ImFont* font = io.Fonts->AddFontFromFileTTF(main, kFontSize, &config);
    if (!font) return nullptr;
    ImFontConfig merge;
    merge.MergeMode = true;
    if (japanese) io.Fonts->AddFontFromFileTTF(japanese, kFontSize, &merge);
    if (symbols) io.Fonts->AddFontFromFileTTF(symbols, kFontSize, &merge);
    return font;
}

} // namespace

void load_fonts() {
#if defined(_WIN32)
    const char* regular = first_existing({"C:\\Windows\\Fonts\\segoeui.ttf", "C:\\Windows\\Fonts\\arial.ttf"});
    const char* bold = first_existing({"C:\\Windows\\Fonts\\segoeuib.ttf", "C:\\Windows\\Fonts\\arialbd.ttf"});
    const char* ja = first_existing({"C:\\Windows\\Fonts\\YuGothM.ttc", "C:\\Windows\\Fonts\\meiryo.ttc",
                                     "C:\\Windows\\Fonts\\msgothic.ttc"});
    const char* ja_bold = first_existing({"C:\\Windows\\Fonts\\YuGothB.ttc", "C:\\Windows\\Fonts\\meiryob.ttc"});
    const char* symbols = first_existing({"C:\\Windows\\Fonts\\seguisym.ttf"});
    const int bold_face = 0;
#elif defined(__APPLE__)
    const char* regular = first_existing({"/System/Library/Fonts/SFNS.ttf", "/System/Library/Fonts/Helvetica.ttc",
                                          "/Library/Fonts/Arial Unicode.ttf"});
    // SFNS.ttf is a variable font, which stb_truetype only draws at its
    // regular weight: titles take Helvetica Neue's (or Helvetica's) bold face.
    const char* bold = first_existing({"/System/Library/Fonts/HelveticaNeue.ttc", "/System/Library/Fonts/Helvetica.ttc"});
    const int bold_face = 1;  // HelveticaNeue-Bold, Helvetica-Bold
    const char* ja = first_existing({"/System/Library/Fonts/\xE3\x83\x92\xE3\x83\xA9\xE3\x82\xAE\xE3\x83\x8E\xE8\xA7\x92"
                                     "\xE3\x82\xB4\xE3\x82\xB7\xE3\x83\x83\xE3\x82\xAF W3.ttc",  // ヒラギノ角ゴシック W3
                                     "/System/Library/Fonts/Hiragino Sans GB.ttc", "/Library/Fonts/Arial Unicode.ttf"});
    const char* ja_bold = first_existing({"/System/Library/Fonts/\xE3\x83\x92\xE3\x83\xA9\xE3\x82\xAE\xE3\x83\x8E"
                                          "\xE8\xA7\x92\xE3\x82\xB4\xE3\x82\xB7\xE3\x83\x83\xE3\x82\xAF W6.ttc"});
    if (!ja_bold) ja_bold = ja;
    const char* symbols = first_existing({"/System/Library/Fonts/Apple Symbols.ttf"});
#else
    const char* regular = first_existing({"/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
                                          "/usr/share/fonts/noto/NotoSans-Regular.ttf",
                                          "/usr/share/fonts/google-noto/NotoSans-Regular.ttf",
                                          "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                                          "/usr/share/fonts/TTF/DejaVuSans.ttf", "/usr/share/fonts/dejavu/DejaVuSans.ttf"});
    const char* bold = first_existing({"/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf",
                                       "/usr/share/fonts/noto/NotoSans-Bold.ttf",
                                       "/usr/share/fonts/google-noto/NotoSans-Bold.ttf",
                                       "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
                                       "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
                                       "/usr/share/fonts/dejavu/DejaVuSans-Bold.ttf"});
    const char* ja = first_existing({"/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
                                     "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
                                     "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc",
                                     "/usr/share/fonts/opentype/noto/NotoSansCJKjp-Regular.otf",
                                     "/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf"});
    const char* ja_bold = first_existing({"/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc",
                                          "/usr/share/fonts/noto-cjk/NotoSansCJK-Bold.ttc",
                                          "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Bold.ttc"});
    if (!ja_bold) ja_bold = ja;
    const char* symbols = first_existing({"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                                          "/usr/share/fonts/TTF/DejaVuSans.ttf", "/usr/share/fonts/dejavu/DejaVuSans.ttf"});
    const int bold_face = 0;
#endif
    ImFont* ui_font = add_font(regular, ja, symbols);
    if (!ui_font) ImGui::GetIO().Fonts->AddFontDefault();
    g_bold = add_font(bold, ja_bold ? ja_bold : ja, symbols, bold_face);
}

ImFont* bold_font() {
    return g_bold;
}

void text_colored(ImU32 col, const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, col);
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
}

void text_dim(const char* text) {
    text_colored(color::kDim, text);
}

void text_wrapped_dim(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, color::kDim);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

void help_marker(const char* text) {
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::BeginItemTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

std::string ellipsize(const std::string& text, float width) {
    if (ImGui::CalcTextSize(text.c_str()).x <= width) return text;
    const char* dots = "\xE2\x80\xA6";  // …
    const float dots_w = ImGui::CalcTextSize(dots).x;
    size_t n = text.size();
    while (n > 0) {
        --n;
        // Don't cut a UTF-8 sequence in half.
        while (n > 0 && (static_cast<unsigned char>(text[n]) & 0xC0) == 0x80) --n;
        if (ImGui::CalcTextSize(text.c_str(), text.c_str() + n).x + dots_w <= width) break;
    }
    return text.substr(0, n) + dots;
}

std::string format_duration(int64_t seconds) {
    if (seconds < 60) return seconds > 0 ? "less than a minute" : "none";
    const int64_t minutes = seconds / 60;
    if (minutes < 60) return std::to_string(minutes) + " min";
    const int64_t hours = minutes / 60;
    return std::to_string(hours) + " h " + std::to_string(minutes % 60) + " min";
}

std::string format_ago(int64_t when, int64_t now) {
    if (when <= 0) return "never";
    const int64_t d = now - when;
    if (d < 60) return "just now";
    if (d < 3600) return std::to_string(d / 60) + " min ago";
    if (d < 86400) return std::to_string(d / 3600) + (d / 3600 == 1 ? " hour ago" : " hours ago");
    const int64_t days = d / 86400;
    if (days == 1) return "yesterday";
    if (days < 60) return std::to_string(days) + " days ago";
    return std::to_string(days / 30) + " months ago";
}

void pill(const char* text, ImU32 bg, ImU32 fg) {
    const ImVec2 pad(ImGui::GetFontSize() * 0.45f, ImGui::GetFontSize() * 0.12f);
    const ImVec2 ts = ImGui::CalcTextSize(text);
    const ImVec2 size(ts.x + pad.x * 2, ts.y + pad.y * 2);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), bg, size.y * 0.5f);
    dl->AddText(ImVec2(p.x + pad.x, p.y + pad.y), fg, text);
    ImGui::Dummy(size);
}

bool colored_button(const char* label, ImU32 bg, ImU32 hover, const ImVec2& size) {
    ImGui::PushStyleColor(ImGuiCol_Button, bg);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, bg);
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32_WHITE);
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    return pressed;
}

bool input_text(const char* id, std::string& value, const char* hint, ImGuiInputTextFlags flags) {
    if (hint) return ImGui::InputTextWithHint(id, hint, &value, flags);
    return ImGui::InputText(id, &value, flags);
}

bool path_input(const char* id, std::string& path, const char* hint, bool folder, const char* dialog_title,
                const std::vector<sys::FileFilter>& filters) {
    ImGui::PushID(id);
    const float button_w = ImGui::CalcTextSize("Browse...").x + ImGui::GetStyle().FramePadding.x * 2;
    ImGui::SetNextItemWidth(value_width() - button_w - ImGui::GetStyle().ItemSpacing.x);
    bool changed = input_text("##path", path, hint);
    ImGui::SameLine();
    if (ImGui::Button("Browse...")) {
        std::string start = path.empty() ? std::string() : (fs::is_dir(path) ? path : fs::parent(path));
        std::string picked;
        const sys::Dialog r = folder ? sys::pick_folder(dialog_title, start, picked)
                                     : sys::pick_file(dialog_title, start, filters, picked);
        if (r == sys::Dialog::Ok) {
            path = picked;
            changed = true;
        } else if (r == sys::Dialog::Unavailable) {
            ImGui::OpenPopup("##nodialog");
        }
    }
    if (ImGui::BeginPopup("##nodialog")) {
        ImGui::TextUnformatted("No file dialog is available here (install zenity or kdialog).");
        ImGui::TextUnformatted("Type or paste the path into the field instead.");
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}

bool begin_form(const char* id, bool reset_column) {
    // The labels start where the text around the form does; on the right a
    // gap keeps the controls off a scrollbar.
    const ImVec2 size(-ImGui::GetStyle().CellPadding.x, 0.0f);
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingStretchProp, size)) return false;
    ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 13.0f);
    ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
    g_in_form = true;
    g_reset_column = reset_column;
    return true;
}

void end_form() {
    ImGui::EndTable();
    g_in_form = g_reset_column = false;
}

float value_width() {
    float w = ImGui::GetContentRegionAvail().x;
    if (g_in_form && g_reset_column) w -= reset_width() + ImGui::GetStyle().ItemSpacing.x;
    return w;
}

void form_label(const char* label, const char* help) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    if (help) help_marker(help);
    ImGui::TableNextColumn();
    ImGui::SetNextItemWidth(value_width());
}

void form_section(const char* title) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::Dummy(ImVec2(0, ImGui::GetFontSize() * 0.4f));
    if (bold_font()) ImGui::PushFont(bold_font(), 0.0f);
    text_colored(color::kText, title);
    if (bold_font()) ImGui::PopFont();
    ImGui::TableNextColumn();
}

namespace {

// Label column, then the value column narrowed to leave room for Reset.
// Returns whether the value is set.
bool setting_row(const char* label, Values& values, const char* key, const char* help) {
    const bool set = values.count(key) > 0;
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    if (set) {
        // A dot marks what this game sets differently.
        ImGui::PushStyleColor(ImGuiCol_Text, color::kAccent);
        ImGui::TextUnformatted("\xE2\x97\x8F");  // ●
        ImGui::PopStyleColor();
        ImGui::SameLine(0, ImGui::GetFontSize() * 0.3f);
    }
    ImGui::TextUnformatted(label);
    if (help) help_marker(help);
    ImGui::TableNextColumn();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - reset_width() - ImGui::GetStyle().ItemSpacing.x);
    return set;
}

// The Reset button after the control; true when pressed.
bool reset_button(Values& values, const char* key) {
    ImGui::SameLine();
    if (!values.count(key)) {
        ImGui::Dummy(ImVec2(reset_width(), 1));
        return false;
    }
    ImGui::PushID(key);
    const bool pressed = ImGui::SmallButton("Reset");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Back to the default");
    ImGui::PopID();
    if (pressed) values.erase(key);
    return pressed;
}

std::string format_float(float v, const char* format) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), format, v);
    // Strip a printf-style suffix such as " of the screen" from slider formats.
    std::string s = buf;
    size_t space = s.find(' ');
    return space == std::string::npos ? s : s.substr(0, space);
}

} // namespace

bool setting_text(const char* label, Values& values, const char* key, const std::string& def, const char* help,
                  const char* hint, ImGuiInputTextFlags flags) {
    ImGui::PushID(key);
    const bool set = setting_row(label, values, key, help);
    std::string v = set ? values[key] : std::string();
    const std::string shown_hint = hint ? std::string(hint) : def.empty() ? std::string() : def;
    bool changed = ImGui::InputTextWithHint("##v", shown_hint.c_str(), &v, flags);
    if (changed) {
        if (v.empty()) values.erase(key);
        else values[key] = v;
    }
    changed |= reset_button(values, key);
    ImGui::PopID();
    return changed;
}

bool setting_float(const char* label, Values& values, const char* key, float def, float min, float max,
                   const char* format, const char* help) {
    ImGui::PushID(key);
    const bool set = setting_row(label, values, key, help);
    float v = set ? static_cast<float>(std::atof(values[key].c_str())) : def;
    if (!set) ImGui::PushStyleColor(ImGuiCol_Text, color::kDim);
    bool changed = ImGui::SliderFloat("##v", &v, min, max, format, ImGuiSliderFlags_AlwaysClamp);
    if (!set) ImGui::PopStyleColor();
    if (changed) values[key] = format_float(v, "%.3f");
    changed |= reset_button(values, key);
    ImGui::PopID();
    return changed;
}

bool setting_int(const char* label, Values& values, const char* key, int def, int min, int max, const char* help) {
    ImGui::PushID(key);
    const bool set = setting_row(label, values, key, help);
    int v = set ? std::atoi(values[key].c_str()) : def;
    if (!set) ImGui::PushStyleColor(ImGuiCol_Text, color::kDim);
    bool changed = ImGui::InputInt("##v", &v);
    if (!set) ImGui::PopStyleColor();
    if (changed) {
        if (v < min) v = min;
        if (v > max) v = max;
        values[key] = std::to_string(v);
    }
    changed |= reset_button(values, key);
    ImGui::PopID();
    return changed;
}

bool setting_bool(const char* label, Values& values, const char* key, bool def, const char* help) {
    ImGui::PushID(key);
    const bool set = setting_row(label, values, key, help);
    bool v = set ? (values[key] == "1" || values[key] == "true" || values[key] == "yes" || values[key] == "on") : def;
    bool changed = ImGui::Checkbox("##v", &v);
    if (changed) values[key] = v ? "1" : "0";
    changed |= reset_button(values, key);
    ImGui::PopID();
    return changed;
}

bool setting_choice(const char* label, Values& values, const char* key, const std::string& def,
                    const std::vector<std::pair<std::string, std::string>>& options, const char* help) {
    ImGui::PushID(key);
    const bool set = setting_row(label, values, key, help);
    const std::string current = set ? values[key] : def;
    std::string preview = current;
    for (const auto& o : options) {
        if (o.first == current) preview = o.second;
    }
    bool changed = false;
    if (!set) ImGui::PushStyleColor(ImGuiCol_Text, color::kDim);
    const bool open = ImGui::BeginCombo("##v", preview.c_str());
    if (!set) ImGui::PopStyleColor();
    if (open) {
        for (const auto& o : options) {
            if (ImGui::Selectable(o.second.c_str(), o.first == current)) {
                values[key] = o.first;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    changed |= reset_button(values, key);
    ImGui::PopID();
    return changed;
}

} // namespace vnhook::launcher::ui
