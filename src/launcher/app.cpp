#include "app.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <thread>

#include "../common/config.h"
#include "../common/net.h"
#include "../translate/libre.h"
#include "../translate/llm.h"
#include "fs.h"
#include "gameinfo.h"
#include "imgui.h"
#include "imgui_internal.h"  // ShadeVertsLinearColorGradientKeepAlpha
#include "misc/cpp/imgui_stdlib.h"
#include "plan.h"
#include "presets.h"
#include "system.h"
#include "widgets.h"

namespace vnhook::launcher {

namespace color = ui::color;

struct App::ServerCheck {
    std::atomic<bool> done{false};
    bool ok = false;
    std::vector<std::string> models;
    std::string message;
    std::string game;  // the game whose tab started it ("" for Settings)
    bool libre = false;  // LibreTranslate's (Settings has both)
};

namespace {

const std::vector<sys::FileFilter> kProgramFilter = {{"Programs", "*.exe"}};
const std::vector<sys::FileFilter> kImageFilter = {{"Images", "*.jpg;*.jpeg;*.png;*.bmp"}};
const std::vector<sys::FileFilter> kIniFilter = {{"Settings", "*.ini"}};

float em() {
    return ImGui::GetFontSize();
}

// The built-in vnhook.ini defaults, for when the installed file lacks a key.
std::string hook_default(const std::map<std::string, std::string>& installed, const std::string& key) {
    auto it = installed.find(key);
    if (it != installed.end() && !it->second.empty()) return it->second;
    static const std::map<std::string, std::string> builtin = {
        {"overlay", "1"},          {"overlay_font", "Segoe UI"},   {"overlay_font_ja", "Meiryo UI"},
        {"overlay_font_size", "0.034"}, {"overlay_width", "0.78"}, {"overlay_anchor", "bottom"},
        {"overlay_opacity", "0.75"}, {"overlay_toggle_key", "F9"}, {"overlay_language", "auto"},
        {"frame_limit", "0"},      {"port", "47100"}};
    auto b = builtin.find(key);
    return b == builtin.end() ? std::string() : b->second;
}

// Where each game's panel sits unless set (just above its message window).
float game_overlay_y(const Game& g) {
    static const std::map<std::string, float> ys = {
        {"anemoi", 0.70f}, {"relief", 0.65f}, {"aokana", 0.67f}, {"sprb", 0.70f}, {"spss", 0.70f}, {"koikake", 0.72f}};
    auto it = ys.find(g.preset);
    return it == ys.end() ? 0.70f : it->second;
}

bool contains_ci(const std::string& hay, const std::string& needle) {
    if (needle.empty()) return true;
    return fs::lower(hay).find(fs::lower(needle)) != std::string::npos;
}

// Image `tex` cropped to fill the box at p0..p1 (keeping its aspect ratio).
void image_fill(ImDrawList* dl, const Texture& tex, ImVec2 p0, ImVec2 p1, float rounding, float focus_y = 0.5f,
                ImDrawFlags flags = ImDrawFlags_RoundCornersAll) {
    const float bw = p1.x - p0.x, bh = p1.y - p0.y;
    if (bw <= 0 || bh <= 0 || tex.width <= 0 || tex.height <= 0) return;
    const float box = bw / bh, img = static_cast<float>(tex.width) / tex.height;
    ImVec2 uv0(0, 0), uv1(1, 1);
    if (img > box) {
        const float u = box / img;
        uv0.x = (1 - u) * 0.5f;
        uv1.x = uv0.x + u;
    } else {
        const float v = img / box;
        uv0.y = (1 - v) * focus_y;
        uv1.y = uv0.y + v;
    }
    dl->AddImageRounded(ImTextureRef(tex.id), p0, p1, uv0, uv1, IM_COL32_WHITE, rounding, flags);
}

// A placeholder cover: a gradient picked from the title, with its first letter.
void placeholder(ImDrawList* dl, const std::string& title, ImVec2 p0, ImVec2 p1, float rounding) {
    uint32_t h = 2166136261u;
    for (unsigned char c : title) h = (h ^ c) * 16777619u;
    static const uint32_t palette[][2] = {{0x3B4A6B, 0x1E2638}, {0x5A3B5E, 0x2A1D33}, {0x2F5652, 0x18302E},
                                          {0x6B4B3B, 0x33241D}, {0x3F3B6B, 0x1F1D38}, {0x4F5A30, 0x283018}};
    const auto& pc = palette[h % (sizeof(palette) / sizeof(palette[0]))];
    // The rounded box shaded corner to corner, light to dark.
    const int first = dl->VtxBuffer.Size;
    dl->AddRectFilled(p0, p1, IM_COL32_WHITE, rounding);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, first, dl->VtxBuffer.Size, p0, p1, color::rgb(pc[0]),
                                                  color::rgb(pc[1]));
    // The first character (a whole UTF-8 sequence).
    std::string initial;
    for (size_t i = 0; i < title.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(title[i]);
        if (i > 0 && (c & 0xC0) != 0x80) break;
        initial += static_cast<char>(c);
    }
    if (!initial.empty() && initial[0] >= 'a' && initial[0] <= 'z') initial[0] = static_cast<char>(initial[0] - 32);
    ImFont* f = ui::bold_font() ? ui::bold_font() : ImGui::GetFont();
    const float size = std::min(p1.x - p0.x, p1.y - p0.y) * 0.5f;
    const ImVec2 ts = f->CalcTextSizeA(size, FLT_MAX, 0, initial.c_str());
    dl->AddText(f, size, ImVec2((p0.x + p1.x - ts.x) * 0.5f, (p0.y + p1.y - ts.y) * 0.5f), color::rgb(0xFFFFFF, 200),
                initial.c_str());
}

const char* engine_label(const Game& g, std::string& storage) {
    if (const Preset* p = find_preset(g.preset)) return p->engine;
    storage = guess_engine(g.dir);
    return storage.c_str();
}

std::string short_path(const std::string& p) {
    return p.empty() ? std::string("(not found)") : p;
}

// Moves the cursor so that a row of buttons `width` wide ends at the right
// edge: dialogs end with their buttons there, the main action last.
void align_right(float width) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - width));
}

// The width of `n` buttons `each` wide, side by side.
float buttons_width(int n, float each) {
    return each * n + ImGui::GetStyle().ItemSpacing.x * (n - 1);
}

// A sidebar row as wide as the controls above it, highlighted with their
// rounding; what it shows is drawn over it in its item rect.
bool sidebar_row(const char* id, bool selected, float height, ImGuiSelectableFlags flags = 0) {
    ImGui::PushStyleColor(ImGuiCol_Header, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, IM_COL32(0, 0, 0, 0));
    const bool clicked =
        ImGui::Selectable(id, selected, flags | ImGuiSelectableFlags_NoPadWithHalfSpacing, ImVec2(0, height));
    ImGui::PopStyleColor(3);
    const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    if (hovered || selected) {
        const ImGuiCol col = held && hovered ? ImGuiCol_HeaderActive : hovered ? ImGuiCol_HeaderHovered : ImGuiCol_Header;
        ImGui::GetWindowDrawList()->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                                                  ImGui::GetColorU32(col), ImGui::GetStyle().FrameRounding);
    }
    return clicked;
}

} // namespace

// --- set-up, library, persistence ------------------------------------------------

AppOptions parse_app_options(const std::vector<std::string>& args) {
    AppOptions o;
    for (size_t i = 0; i < args.size(); ++i) {
        const bool has_value = i + 1 < args.size();
        if (args[i] == "--data" && has_value) o.data_dir = args[++i];
        else if (args[i] == "--play" && has_value) o.play = args[++i];
    }
    return o;
}

App::App(AppOptions o) : options_(std::move(o)) {
    program_dir_ = sys::program_dir();
    data_dir_ = options_.data_dir.empty() ? sys::default_data_dir() : options_.data_dir;
    library_path_ = fs::join(data_dir_, "library.json");
    net::startup();
    load();
    // A part was chosen and isn't installed: look for Python in the
    // background, so the reminder can say whether it is there now.
    for (Extra e : {Extra::Learn, Extra::Libre}) {
        if (!requested(e) || (e == Extra::Learn && !is_learn_dir(comps_.learn)) || installed(e)) continue;
        ExtraState& x = extras_[static_cast<int>(e)];
        x.install = std::make_unique<PyInstall>(e, lib_.settings, comps_, data_dir_);
        x.handled = false;
    }
    learn_ = std::make_shared<LearnServer>(data_dir_);
    if (lib_.settings.learn_at_launch) start_learn(false, true);
    if (!options_.play.empty()) {
        if (lib_.find(options_.play)) {
            selected_ = options_.play;
            play(options_.play);
        } else {
            notify("No game \"" + options_.play + "\" in the library", true);
        }
    }
}

App::~App() {
    shutdown();
}

void App::shutdown() {
    for (ExtraState& x : extras_) x.install.reset();  // stops an installation
    if (save_due_ > 0) save_now();
    session_.reset();
    discord_.clear();
    if (learn_) learn_->stop();
    images_.clear();
}

void App::load() {
    std::string err;
    if (!load_library(library_path_, lib_, err)) {
        // Keep the damaged file for the user; start with an empty library.
        std::error_code ec;
        std::filesystem::rename(fs::to_path(library_path_), fs::to_path(library_path_ + ".damaged"), ec);
        notify("The library couldn't be read (" + err + "); it was renamed to library.json.damaged", true);
        lib_ = Library();
    }
    refresh_components();
    refresh_steam();
}

void App::save_now() {
    save_due_ = 0;
    std::string err;
    if (!save_library(library_path_, lib_, err)) notify("Couldn't save the library: " + err, true);
}

void App::refresh_components() {
    comps_ = locate_components(lib_.settings, program_dir_);
}

void App::refresh_steam() {
    steam_root_ = lib_.settings.steam_root;
    if (steam_root_.empty()) steam_root_ = sys::steam_root_from_os();
    if (steam_root_.empty() || !is_steam_root(steam_root_)) {
        for (const auto& c : steam_root_candidates(sys::home_dir())) {
            if (is_steam_root(c)) {
                steam_root_ = c;
                break;
            }
        }
    }
    if (!is_steam_root(steam_root_)) steam_root_.clear();
    steam_art_.clear();
    bool moved = false;
    for (auto& g : lib_.games) {
        if (g.source != Source::Steam || steam_root_.empty()) continue;
        steam_art_[g.id] = steam_art(steam_root_, g.steam_app);
        // Steam may have moved the game to another library folder.
        if (!fs::is_file(g.exe)) {
            SteamApp app;
            if (find_steam_app(steam_root_, g.steam_app, app) && fs::is_dir(app.dir)) {
                std::string name = fs::file_name(g.exe);
                if (name.empty()) {
                    const Preset* p = find_preset(g.preset);
                    auto programs = candidate_programs(app.dir);
                    name = p ? p->exe : programs.empty() ? std::string() : programs.front();
                }
                g.dir = app.dir;
                g.exe = name.empty() ? std::string() : fs::join(app.dir, name);
                moved = true;
            }
        }
    }
    if (moved) save_soon();
}

std::string App::art_path(const Game& g, int which) {
    if (g.source == Source::Steam) {
        auto it = steam_art_.find(g.id);
        if (it != steam_art_.end()) {
            const SteamArt& a = it->second;
            if (which == 0) return a.cover.empty() ? g.cover : a.cover;
            if (which == 1) return a.hero.empty() ? a.header : a.hero;
            return a.logo;
        }
    }
    return which == 2 ? std::string() : g.cover;
}

namespace {
void apply_preset(Game& g, const Preset* p) {
    g.preset = p ? p->id : "";
    g.translate_profile = p && p->translate_profile ? p->translate_profile : "";
    g.learn_profile = p ? p->id : "";
}
} // namespace

Game App::make_steam_game(const SteamApp& app) const {
    Game g;
    const Preset* p = find_preset_by_steam(app.appid);
    g.id = lib_.unique_id(p ? p->id : slug(app.name));
    g.title = !app.name.empty() ? app.name : p ? p->title : std::to_string(app.appid);
    g.source = Source::Steam;
    g.steam_app = app.appid;
    g.dir = app.dir;
    auto programs = candidate_programs(app.dir);
    std::string exe = p ? p->exe : programs.empty() ? std::string() : programs.front();
    g.exe = exe.empty() ? std::string() : fs::join(app.dir, exe);
    apply_preset(g, p);
    g.added = sys::unix_time();
    return g;
}

Game App::make_local_game(const std::string& exe) const {
    // A program inside a Steam library is that Steam game.
    if (!steam_root_.empty()) {
        for (const auto& app : steam_apps(steam_root_)) {
            const std::string dir = fs::normalize(app.dir);
            const std::string path = fs::normalize(exe);
            if (path.size() > dir.size() && fs::iequals(path.substr(0, dir.size()), dir) &&
                (path[dir.size()] == '/' || path[dir.size()] == '\\')) {
                Game g = make_steam_game(app);
                g.exe = exe;
                return g;
            }
        }
    }
    Game g;
    const std::string dir = fs::parent(exe);
    const Preset* p = find_preset_by_program(fs::file_name(exe), dir);
    const std::string folder = fs::file_name(dir);
    g.title = p ? p->title : !folder.empty() ? folder : fs::stem(exe);
    g.id = lib_.unique_id(p ? p->id : slug(g.title));
    g.source = Source::Local;
    g.dir = dir;
    g.exe = exe;
    apply_preset(g, p);
    g.added = sys::unix_time();
    return g;
}

void App::add_game(Game g) {
    const Game* existing = g.source == Source::Steam ? lib_.find_steam(g.steam_app) : lib_.find_program(g.exe);
    if (existing) {
        selected_ = existing->id;
        notify(existing->title + " is already in the library");
        return;
    }
    selected_ = g.id;
    notify("Added " + g.title);
    lib_.games.push_back(std::move(g));
    refresh_steam();
    save_soon();
}

void App::notify(const std::string& text, bool error) {
    toasts_.push_back({text, error, ImGui::GetTime() + (error ? 7.0 : 3.5)});
}

std::shared_ptr<SessionLog> App::log_for(const std::string& id) {
    auto& log = logs_[id];
    if (!log) log = std::make_shared<SessionLog>();
    return log;
}

// --- sessions ---------------------------------------------------------------------

void App::play(const std::string& id) {
    if (session_ && session_->active()) {
        if (const Game* other = lib_.find(session_->game_id())) notify("Stop " + other->title + " first", true);
        return;
    }
    Game* g = lib_.find(id);
    if (!g) return;
    refresh_components();
    auto log = log_for(id);
    session_ = std::make_unique<Session>(*g, lib_.settings, comps_, data_dir_, log, learn_);
    session_accounted_ = false;
    // A part the game would use and that isn't installed: it starts without it.
    auto missing = [&](Extra e, const char* without) {
        const ExtraState& x = extras_[static_cast<int>(e)];
        const auto st = x.install ? x.install->state() : PyInstall::State::Checking;
        const std::string name = extra_name(e);
        notify(st == PyInstall::State::Installing ? name + " is still being installed: this game starts " + without
               : st == PyInstall::State::NeedPython
                   ? name + " needs Python 3.11 or newer, which wasn't found: this game starts " + without
                   : name + " isn't installed yet: this game starts " + without);
        nag_hidden_ = false;
    };
    if (translator_enabled(*g) && effective_engine(*g, lib_.settings) == "libretranslate" &&
        lib_.settings.libre_url.empty() && !installed(Extra::Libre))
        missing(Extra::Libre, "without translation");
    if (lib_.settings.learn_requested && learn_enabled(*g, lib_.settings) && is_learn_dir(comps_.learn) &&
        !learn_available())
        missing(Extra::Learn, "without vnlearn");
    if (!session_->start()) {
        notify(session_->status(), true);
    }
    select_log_tab_ = true;
}

void App::start_learn(bool open_page, bool quiet) {
    if (learn_->running() || learn_->busy()) {
        if (open_page) learn_->open_page();
        return;
    }
    std::string url, why;
    if (!learn_server(lib_.settings, url, why)) {
        if (!quiet) notify("vnlearn's server address in Settings isn't valid: " + why, true);
        return;
    }
    if (!url.empty()) {
        learn_->connect(url, open_page);
        return;
    }
    refresh_components();
    sys::Command cmd;
    if (!learn_command(extras_input(), cmd, why)) {
        if (!quiet) notify("vnlearn can't start: " + why, true);
        return;
    }
    learn_->start(cmd, lib_.settings.learn_port, open_page);
}

bool App::learn_available() {
    return !lib_.settings.learn_url.empty() || installed(Extra::Learn);
}

void App::sync_learn() {
    // Not while the address is being typed.
    if (ImGui::IsAnyItemActive() || !(learn_->running() || learn_->busy())) return;
    std::string url, err;
    if (!learn_server(lib_.settings, url, err) || url == learn_->remote_url()) return;
    learn_->stop();
    start_learn(false, true);
}

void App::learn_controls(const char* id) {
    const bool remote = !lib_.settings.learn_url.empty();
    ImGui::PushID(id);
    switch (learn_->state()) {
    case LearnServer::State::Starting:
        ui::text_dim("Starting...");
        break;
    case LearnServer::State::Running:
    case LearnServer::State::External:
        ui::text_colored(color::kGood, "\xE2\x97\x8F");
        ImGui::SameLine(0, em() * 0.3f);
        if (ImGui::TextLink(learn_->url().c_str())) learn_->open_page();
        if (learn_->state() == LearnServer::State::Running) {
            ImGui::SameLine(0, em());
            if (ImGui::SmallButton("Stop")) learn_->stop();
            ImGui::SetItemTooltip("Closes vnlearn. Its history and deck are kept; it starts again with a game.");
        } else {
            ImGui::SameLine(0, em());
            ui::text_dim(remote ? "(the server set in Settings)" : "(started outside the launcher)");
        }
        break;
    default:
        if (remote)
            ui::text_dim(learn_->state() == LearnServer::State::Failed ? "Not reached (see the log)" : "Not connected");
        else
            ui::text_dim(learn_->state() == LearnServer::State::Failed ? "Stopped (see the log)" : "Not running");
        ImGui::SameLine(0, em());
        ImGui::BeginDisabled(!learn_available());
        if (ImGui::SmallButton(remote ? "Connect" : "Start")) start_learn(true);
        ImGui::EndDisabled();
        break;
    }
    ImGui::PopID();
}

void App::stop_playing() {
    if (session_) session_->stop();
}

void App::poll_session() {
    if (!session_) return;
    Game* g = lib_.find(session_->game_id());
    const int64_t since = session_->playing_since();
    if (g && since > 0 && g->last_played < since) {
        g->last_played = since;
        save_soon();
    }
    // Once it ends, add its time (once); the session stays for its status line.
    if (!session_accounted_ && !session_->active() && session_->ended_at() > 0) {
        session_accounted_ = true;
        if (g && since > 0) {
            g->play_seconds += std::max<int64_t>(0, session_->ended_at() - since);
            save_soon();
        }
    }
}

void App::poll_discord() {
    const Game* g = session_ && session_->active() ? lib_.find(session_->game_id()) : nullptr;
    const int64_t since = g ? session_->playing_since() : 0;
    const std::string client_id = discord_client_id(lib_.settings);
    if (g && since > 0 && discord_enabled(*g, lib_.settings) && !client_id.empty())
        discord_.set(client_id, discord_activity(*g, since));
    else
        discord_.clear();
}

// --- frame ------------------------------------------------------------------------

void App::frame() {
    images_.update();
    poll_session();
    poll_discord();
    learn_->poll();
    sync_learn();
    poll_installs();
    install_drawn_ = false;
    if (save_due_ > 0 && ImGui::GetTime() >= save_due_) save_now();

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::Begin("##root", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(3);

    const float status_h = ImGui::GetFrameHeight() + em() * 0.5f;
    const float nag_h = nag_extra() >= 0 ? ImGui::GetFrameHeight() + em() * 0.8f : 0.0f;
    nag_h_ = nag_h;
    // The body, then the strips below it, edge to edge.
    const float top = ImGui::GetCursorPosY();
    const float body_h = ImGui::GetContentRegionAvail().y - status_h - nag_h;
    const float sidebar_w = std::clamp(vp->WorkSize.x * 0.26f, em() * 15.0f, em() * 21.0f);
    draw_sidebar(sidebar_w, body_h);
    ImGui::SameLine(0, 0);
    ImGui::BeginChild("##main", ImVec2(0, body_h), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    Game* g = selected_.empty() ? nullptr : lib_.find(selected_);
    if (g) draw_game(*g);
    else draw_home();
    ImGui::EndChild();
    if (nag_h > 0) {
        ImGui::SetCursorPosY(top + body_h);
        draw_nag(nag_h);
    }
    ImGui::SetCursorPosY(top + body_h + nag_h);
    draw_status_bar(status_h);
    ImGui::End();

    draw_settings();
    draw_install_dialog();
    draw_add_steam();
    draw_add_local();
    draw_confirm_remove();
    draw_confirm_quit();
    draw_toasts();
}

bool App::request_close() {
    if ((session_ && session_->active()) || installing(Extra::Learn) || installing(Extra::Libre)) {
        open_quit_ = true;
        return false;
    }
    return true;
}

// --- sidebar ----------------------------------------------------------------------

void App::add_local_game_dialog() {
    std::string exe;
    const sys::Dialog r = sys::pick_file("Choose the game's program", sys::home_dir(), kProgramFilter, exe);
    if (r == sys::Dialog::Ok) {
        add_game(make_local_game(exe));
    } else if (r == sys::Dialog::Unavailable) {
        local_path_.clear();
        open_add_local_ = true;
    }
}

void App::draw_sidebar(float width, float height) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, color::kSidebar);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(em() * 0.75f, em() * 0.9f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::BeginChild("##sidebar", ImVec2(width, height), ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar(2);

    // Brand and the add menu: "library" on the brand's baseline, the buttons
    // centered on it.
    const float top = ImGui::GetCursorPosY();
    if (ui::bold_font()) ImGui::PushFont(ui::bold_font(), ui::kFontSize * 1.45f);
    const float brand_h = ImGui::GetTextLineHeight(), brand_ascent = ImGui::GetFontBaked()->Ascent;
    ImGui::TextUnformatted("vnhook");
    if (ui::bold_font()) ImGui::PopFont();
    ImGui::SameLine();
    ImGui::SetCursorPosY(top + brand_ascent - ImGui::GetFontBaked()->Ascent);
    ui::text_dim("library");
    const float bs = ImGui::GetFrameHeight();
    const float buttons_y = top + (brand_h - bs) * 0.5f;
    ImGui::SameLine(ImGui::GetContentRegionMax().x - bs * 2 - ImGui::GetStyle().ItemSpacing.x);
    ImGui::SetCursorPosY(buttons_y);
    if (ImGui::Button("+", ImVec2(bs, bs))) ImGui::OpenPopup("##add");
    ImGui::SetItemTooltip("Add a game");
    const ImVec2 add_at(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + em() * 0.25f);
    ImGui::SameLine();
    ImGui::SetCursorPosY(buttons_y);
    if (ImGui::Button("\xE2\x9A\x99", ImVec2(bs, bs))) open_settings_ = true;
    ImGui::SetItemTooltip("Settings");
    ImGui::SetNextWindowPos(add_at, ImGuiCond_Appearing);
    if (ImGui::BeginPopup("##add")) {
        if (ImGui::MenuItem("Add from Steam...")) open_add_steam_ = true;
        if (ImGui::MenuItem("Add a game on this computer...")) add_local_game_dialog();
        ImGui::EndPopup();
    }

    ImGui::Spacing();
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##search", "Search", &search_);

    // Home. Text in the rows starts where the search box's does.
    const float row_pad = ImGui::GetStyle().FramePadding.x;
    ImGui::Spacing();
    {
        if (sidebar_row("##all", selected_.empty(), ImGui::GetFrameHeight())) selected_.clear();
        const std::string label = "All games  (" + std::to_string(lib_.games.size()) + ")";
        const ImVec2 p0 = ImGui::GetItemRectMin(), p1 = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddText(ImVec2(p0.x + row_pad, (p0.y + p1.y - ImGui::GetTextLineHeight()) * 0.5f),
                                            color::kText, label.c_str());
    }
    ImGui::Separator();

    // The games, most recently played first (or by title).
    std::vector<Game*> list;
    for (auto& g : lib_.games) {
        if (contains_ci(g.title, search_)) list.push_back(&g);
    }
    if (lib_.settings.sort == "title") {
        std::sort(list.begin(), list.end(),
                  [](const Game* a, const Game* b) { return fs::lower(a->title) < fs::lower(b->title); });
    } else {
        std::stable_sort(list.begin(), list.end(), [](const Game* a, const Game* b) {
            return std::max(a->last_played, a->added) > std::max(b->last_played, b->added);
        });
    }

    ImGui::BeginChild("##games", ImVec2(0, -ImGui::GetFrameHeightWithSpacing()));
    const float row_h = em() * 3.3f;
    std::string play_id, remove_id;
    for (Game* g : list) {
        ImGui::PushID(g->id.c_str());
        const bool sel = selected_ == g->id;
        if (sidebar_row("##row", sel, row_h, ImGuiSelectableFlags_AllowDoubleClick)) {
            selected_ = g->id;
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) play_id = g->id;
        }
        if (ImGui::BeginPopupContextItem("##ctx")) {
            if (ImGui::MenuItem("Play", nullptr, false, !(session_ && session_->active()))) play_id = g->id;
            if (ImGui::MenuItem("Open the game's folder", nullptr, false, fs::is_dir(g->dir))) sys::open_folder(g->dir);
            ImGui::Separator();
            if (ImGui::MenuItem("Remove from the library...")) remove_id = g->id;
            ImGui::EndPopup();
        }
        const ImVec2 p0 = ImGui::GetItemRectMin(), p1 = ImGui::GetItemRectMax();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float pad = em() * 0.3f;
        const float th = row_h - pad * 2, tw = th * 2.0f / 3.0f;
        const ImVec2 c0(p0.x + row_pad, p0.y + pad), c1(c0.x + tw, c0.y + th);
        if (const Texture* t = images_.get(art_path(*g, 0))) image_fill(dl, *t, c0, c1, em() * 0.2f);
        else placeholder(dl, g->title, c0, c1, em() * 0.2f);

        const float tx = c1.x + em() * 0.65f;
        const float avail = p1.x - tx - row_pad;
        const bool playing = session_ && session_->active() && session_->game_id() == g->id;
        dl->AddText(ImVec2(tx, p0.y + row_h * 0.5f - em() * 1.05f), color::kText,
                    ui::ellipsize(g->title, avail - (playing ? em() : 0)).c_str());
        std::string engine_store;
        std::string sub = g->source == Source::Steam ? "Steam" : "Local";
        const char* engine = engine_label(*g, engine_store);
        if (engine && *engine) sub += std::string(" \xC2\xB7 ") + engine;
        dl->AddText(ImVec2(tx, p0.y + row_h * 0.5f + em() * 0.05f), playing ? color::kGood : color::kDim,
                    ui::ellipsize(playing ? "Playing" : sub, avail).c_str());
        if (playing)
            dl->AddCircleFilled(ImVec2(p1.x - row_pad - em() * 0.25f, p0.y + row_h * 0.5f - em() * 0.5f), em() * 0.25f,
                                color::kGood);
        ImGui::PopID();
    }
    if (list.empty() && !lib_.games.empty()) ui::text_dim("No game matches.");
    ImGui::EndChild();

    // Sort order.
    ImGui::SetNextItemWidth(-FLT_MIN);
    const char* sorts[] = {"Sort: recently played", "Sort: title"};
    int sort = lib_.settings.sort == "title" ? 1 : 0;
    if (ImGui::Combo("##sort", &sort, sorts, 2)) {
        lib_.settings.sort = sort ? "title" : "recent";
        save_soon();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    if (!play_id.empty()) play(play_id);
    if (!remove_id.empty()) remove_id_ = remove_id;
}

// --- home -------------------------------------------------------------------------

void App::draw_home() {
    ImGui::SetCursorPos(ImVec2(em() * 1.6f, em() * 1.3f));
    ImGui::BeginGroup();
    if (ui::bold_font()) ImGui::PushFont(ui::bold_font(), ui::kFontSize * 1.8f);
    ImGui::TextUnformatted("Library");
    if (ui::bold_font()) ImGui::PopFont();
    ImGui::EndGroup();

    const float margin = em() * 1.6f;
    if (lib_.games.empty()) {
        ImGui::SetCursorPosX(margin);
        ImGui::BeginChild("##welcome", ImVec2(-margin, 0), ImGuiChildFlags_None);
        ImGui::PushTextWrapPos(0.0f);
        ImGui::Spacing();
        ImGui::TextUnformatted("Add your visual novels to start playing them with vnhook.");
        ui::text_wrapped_dim("vnhook captures each line the game shows and, depending on the game, draws a "
                             "translation or the game's own English above its message window. vnlearn follows "
                             "along in your browser with furigana, a dictionary and an AI tutor.");
        ImGui::Spacing();
        ImGui::Spacing();
        if (ui::colored_button("  Find games in Steam  ", color::kAccent, color::rgb(0x82ADFF), ImVec2(0, em() * 2.3f)))
            open_add_steam_ = true;
        ImGui::SameLine();
        if (ImGui::Button("  Add a game on this computer  ", ImVec2(0, em() * 2.3f))) add_local_game_dialog();
        ImGui::Spacing();
        ImGui::Spacing();
        ImGui::SeparatorText("Tested games");
        if (ImGui::BeginTable("##known", 3,
                              ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_PadOuterX)) {
            ImGui::TableSetupColumn("Game", ImGuiTableColumnFlags_WidthStretch, 2.2f);
            ImGui::TableSetupColumn("Where", ImGuiTableColumnFlags_WidthStretch, 0.8f);
            ImGui::TableSetupColumn("English", ImGuiTableColumnFlags_WidthStretch, 2.0f);
            ImGui::TableHeadersRow();
            for (const auto& p : presets()) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(p.title);
                ImGui::TableNextColumn();
                ui::text_dim(p.steam_app ? "Steam" : "Download");
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(p.official_english ? (p.overlay ? "official, in the panel" : "official, in the game")
                                                          : "machine translation");
            }
            ImGui::EndTable();
        }
        ui::text_wrapped_dim("Other games on the same engines (SiglusEngine, KiriKiri, PAL, LUCA System) may work too.");
        if (lib_.settings.libre_url.empty() && !installed(Extra::Libre)) {
            ImGui::Spacing();
            ImGui::Spacing();
            ImGui::SeparatorText("Translation");
            ui::text_wrapped_dim("Games without English are translated by a language model (LLM) server: one you run, "
                                 "such as LM Studio or Ollama, or an online one (Settings > Translation). Without "
                                 "one, LibreTranslate translates on this computer, for free and without a GPU, "
                                 "though less well.");
            install_offer(Extra::Libre);
        }
        if (is_learn_dir(comps_.learn) && !learn_available()) {
            ImGui::Spacing();
            ImGui::Spacing();
            ImGui::SeparatorText("Optional: vnlearn");
            install_offer(Extra::Learn);
        }
        ImGui::Dummy(ImVec2(0, em()));
        ImGui::PopTextWrapPos();
        ImGui::EndChild();
        return;
    }

    // Cover grid.
    ImGui::SetCursorPos(ImVec2(margin, ImGui::GetCursorPosY() + em() * 0.4f));
    ImGui::BeginChild("##grid", ImVec2(-margin * 0.5f, 0), ImGuiChildFlags_None);
    const float card_w = em() * 9.5f, card_h = card_w * 1.5f;
    const float gap = em() * 1.2f;
    const float avail = ImGui::GetContentRegionAvail().x;
    const int cols = std::max(1, static_cast<int>((avail + gap) / (card_w + gap)));
    std::vector<Game*> list;
    for (auto& g : lib_.games) {
        if (contains_ci(g.title, search_)) list.push_back(&g);
    }
    std::stable_sort(list.begin(), list.end(), [&](const Game* a, const Game* b) {
        if (lib_.settings.sort == "title") return fs::lower(a->title) < fs::lower(b->title);
        return std::max(a->last_played, a->added) > std::max(b->last_played, b->added);
    });
    std::string play_id;
    for (size_t i = 0; i < list.size(); ++i) {
        Game* g = list[i];
        if (i % cols != 0) ImGui::SameLine(0, gap);
        ImGui::PushID(g->id.c_str());
        ImGui::BeginGroup();
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const bool clicked = ImGui::InvisibleButton("##card", ImVec2(card_w, card_h));
        const bool hovered = ImGui::IsItemHovered();
        if (clicked) selected_ = g->id;
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) play_id = g->id;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p1(p0.x + card_w, p0.y + card_h);
        if (const Texture* t = images_.get(art_path(*g, 0))) image_fill(dl, *t, p0, p1, em() * 0.4f);
        else placeholder(dl, g->title, p0, p1, em() * 0.4f);
        if (hovered) dl->AddRect(p0, p1, color::kAccent, em() * 0.4f, 0, 2.0f);
        const bool playing = session_ && session_->active() && session_->game_id() == g->id;
        if (playing) {
            ImGui::SetCursorScreenPos(ImVec2(p0.x + em() * 0.5f, p0.y + em() * 0.5f));
            ui::pill("Playing", color::kPlay, IM_COL32_WHITE);
            ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y));
        }
        ImGui::Dummy(ImVec2(card_w, em() * 0.2f));
        ImGui::TextUnformatted(ui::ellipsize(g->title, card_w).c_str());
        ui::text_dim(ui::ellipsize(g->last_played ? "Played " + ui::format_ago(g->last_played, sys::unix_time())
                                                  : std::string(g->source == Source::Steam ? "Steam" : "Local"),
                                   card_w)
                         .c_str());
        ImGui::EndGroup();
        ImGui::PopID();
        if (i % cols == static_cast<size_t>(cols - 1)) ImGui::Dummy(ImVec2(0, gap * 0.4f));
    }
    ImGui::Dummy(ImVec2(0, em()));
    ImGui::EndChild();
    if (!play_id.empty()) play(play_id);
}

// --- game page ----------------------------------------------------------------------

void App::draw_cover(const Game& g, const ImVec2& size, float rounding) {
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + size.x, p0.y + size.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (const Texture* t = images_.get(art_path(g, 0))) image_fill(dl, *t, p0, p1, rounding);
    else placeholder(dl, g.title, p0, p1, rounding);
    ImGui::Dummy(size);
}

void App::draw_hero(Game& g, float height) {
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const ImVec2 p1(p0.x + width, p0.y + height);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Texture* hero = images_.get(art_path(g, 1));
    if (hero) {
        image_fill(dl, *hero, p0, p1, 0, 0.35f, ImDrawFlags_RoundCornersNone);
    } else if (const Texture* cover = images_.get(art_path(g, 0))) {
        image_fill(dl, *cover, p0, p1, 0, 0.3f, ImDrawFlags_RoundCornersNone);
        dl->AddRectFilled(p0, p1, color::rgb(0x14161B, 150));
    } else {
        dl->AddRectFilledMultiColor(p0, p1, color::rgb(0x27324A), color::rgb(0x2E2440), color::rgb(0x14161B),
                                    color::rgb(0x14161B));
    }
    // Fade into the page.
    const float fade = height * 0.55f;
    dl->AddRectFilledMultiColor(ImVec2(p0.x, p1.y - fade), p1, color::rgb(0x14161B, 0), color::rgb(0x14161B, 0),
                                color::kBackground, color::kBackground);

    const float margin = em() * 1.6f;
    const Texture* logo = images_.get(art_path(g, 2));
    if (logo && logo->width > 0) {
        const float max_w = width * 0.42f, max_h = height * 0.55f;
        const float scale = std::min(max_w / logo->width, max_h / logo->height);
        const ImVec2 size(logo->width * scale, logo->height * scale);
        const ImVec2 l0(p0.x + margin, p1.y - size.y - em() * 0.6f);
        dl->AddImage(ImTextureRef(logo->id), l0, ImVec2(l0.x + size.x, l0.y + size.y));
    } else {
        ImFont* f = ui::bold_font() ? ui::bold_font() : ImGui::GetFont();
        const float size = em() * 2.1f;
        const std::string title = ui::ellipsize(g.title, width - margin * 2);
        const ImVec2 pos(p0.x + margin, p1.y - size - em() * 0.8f);
        dl->AddText(f, size, ImVec2(pos.x + 2, pos.y + 2), color::rgb(0x000000, 160), title.c_str());
        dl->AddText(f, size, pos, IM_COL32_WHITE, title.c_str());
    }
    ImGui::Dummy(ImVec2(width, height));
}

void App::draw_actions(Game& g) {
    const bool mine = session_ && session_->game_id() == g.id;
    const bool active = mine && session_->active();
    const bool other_active = session_ && session_->active() && !mine;
    const ImVec2 big(em() * 8.5f, em() * 2.6f);

    if (ui::bold_font()) ImGui::PushFont(ui::bold_font(), ui::kFontSize * 1.1f);
    if (active) {
        if (ui::colored_button("\xE2\x96\xA0  STOP", color::kStop, color::kStopHover, big)) stop_playing();
        if (ui::bold_font()) ImGui::PopFont();
        ImGui::SetItemTooltip("Closes the translator; the game and vnlearn keep running");
    } else {
        ImGui::BeginDisabled(other_active);
        if (ui::colored_button("\xE2\x96\xB6  PLAY", color::kPlay, color::kPlayHover, big)) play(g.id);
        ImGui::EndDisabled();
        if (ui::bold_font()) ImGui::PopFont();
        if (other_active) {
            if (const Game* other = lib_.find(session_->game_id()))
                ImGui::SetItemTooltip("%s", ("Stop " + other->title + " first").c_str());
        }
    }

    // Two lines of status, centered on the button.
    ImGui::SameLine(0, em());
    ImGui::BeginGroup();
    const float line_y = ImGui::GetCursorPosY();
    const float line_h = ImGui::GetTextLineHeight(), line_gap = em() * 0.3f;
    const float text_y = line_y + (big.y - line_h * 2 - line_gap) * 0.5f;
    ImGui::SetCursorPosY(text_y);
    if (mine) {
        const Session::State st = session_->state();
        const ImU32 c = st == Session::State::Failed ? color::kError
                        : st == Session::State::Running ? color::kGood
                                                         : color::kText;
        ui::text_colored(c, session_->status().c_str());
        if (active && st == Session::State::Running) {
            ImGui::SameLine(0, em());
            ui::text_colored(session_->translator_running() ? color::kGood : color::kDim,
                             session_->translator_running() ? "\xE2\x97\x8F translator" : "\xE2\x97\x8B translator");
            if (session_->plan().libre) {
                ImGui::SameLine();
                ui::text_colored(session_->libre_running() ? color::kGood : color::kDim,
                                 session_->libre_running() ? "\xE2\x97\x8F LibreTranslate"
                                                           : "\xE2\x97\x8B LibreTranslate");
            }
            ImGui::SameLine();
            ui::text_colored(learn_->running() ? color::kGood : color::kDim,
                             learn_->running() ? "\xE2\x97\x8F vnlearn" : "\xE2\x97\x8B vnlearn");
            if (learn_->running()) {
                ImGui::SameLine();
                if (ImGui::TextLink("open")) learn_->open_page();
            }
        }
    } else {
        ImGui::TextUnformatted(g.last_played ? ("Last played " + ui::format_ago(g.last_played, sys::unix_time())).c_str()
                                             : "Not played yet");
    }
    ImGui::SetCursorPosY(text_y + line_h + line_gap);
    {
        // The running session counts too; it is added to the total when it ends.
        int64_t seconds = g.play_seconds;
        if (active && session_->playing_since() > 0)
            seconds += std::max<int64_t>(0, sys::unix_time() - session_->playing_since());
        ui::text_dim(("Play time: " + ui::format_duration(seconds)).c_str());
    }
    ImGui::EndGroup();

    // Right-hand buttons, centered on the big one.
    const float bw = ImGui::CalcTextSize("Folder").x + ImGui::GetStyle().FramePadding.x * 2;
    const float mw = ImGui::GetFrameHeight();
    const float buttons_y = line_y + (big.y - ImGui::GetFrameHeight()) * 0.5f;
    ImGui::SameLine(ImGui::GetContentRegionMax().x - bw - mw - ImGui::GetStyle().ItemSpacing.x);
    ImGui::SetCursorPosY(buttons_y);
    ImGui::BeginDisabled(!fs::is_dir(g.dir));
    if (ImGui::Button("Folder")) sys::open_folder(g.dir);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Open the game's folder");
    ImGui::SameLine();
    ImGui::SetCursorPosY(buttons_y);
    if (ImGui::Button("...", ImVec2(mw, 0))) ImGui::OpenPopup("##more");
    // The menu opens under the button, at its right edge.
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y + em() * 0.25f),
                            ImGuiCond_Appearing, ImVec2(1.0f, 0.0f));
    if (ImGui::BeginPopup("##more")) {
        if (g.source == Source::Steam && ImGui::MenuItem("Show in Steam")) sys::open_url(steam_store_url(g.steam_app));
        if (ImGui::MenuItem("Open the logs folder")) {
            fs::make_dirs(fs::join(data_dir_, "logs"));
            sys::open_folder(fs::join(data_dir_, "logs"));
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Remove from the library...")) remove_id_ = g.id;
        ImGui::EndPopup();
    }
}

void App::draw_game(Game& g) {
    draw_hero(g, std::min(em() * 15.0f, ImGui::GetContentRegionAvail().y * 0.36f));
    const float margin = em() * 1.6f;
    ImGui::SetCursorPosX(margin);
    ImGui::BeginChild("##page", ImVec2(-margin, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    draw_actions(g);

    // What stands in the way of playing.
    if (!(session_ && session_->active() && session_->game_id() == g.id)) {
        PlanInput in;
        in.game = &g;
        in.settings = &lib_.settings;
        in.components = &comps_;
        in.data_dir = data_dir_;
        // The plan looks at files: once a second is enough.
        if (ImGui::GetTime() - plan_checked_ > 1.0 || plan_game_ != g.id) {
            plan_errors_ = make_plan(in).errors;
            plan_checked_ = ImGui::GetTime();
            plan_game_ = g.id;
        }
        for (const auto& e : plan_errors_) {
            ImGui::PushTextWrapPos(0);
            ui::text_colored(color::kWarn, ("\xE2\x9A\xA0 " + e).c_str());
            ImGui::PopTextWrapPos();
        }
    }
    if (const Preset* p = find_preset(g.preset)) {
        ImGui::Spacing();
        ui::text_wrapped_dim(p->note);
    }
    ImGui::Spacing();

    if (ImGui::BeginTabBar("##tabs")) {
        if (ImGui::BeginTabItem("Game")) {
            draw_tab_game(g);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Overlay")) {
            draw_tab_overlay(g);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Translation")) {
            draw_tab_translation(g);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("vnlearn")) {
            draw_tab_learn(g);
            ImGui::EndTabItem();
        }
        const bool select_log = select_log_tab_;
        select_log_tab_ = false;
        if (ImGui::BeginTabItem("Log", nullptr, select_log ? ImGuiTabItemFlags_SetSelected : 0)) {
            draw_tab_log(g);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::EndChild();
}

void App::draw_tab_game(Game& g) {
    ImGui::BeginChild("##scroll");
    bool changed = false;
    if (ui::begin_form("##game")) {
        ui::form_label("Title");
        changed |= ui::input_text("##title", g.title);

        ui::form_label("Source");
        if (g.source == Source::Steam) {
            ImGui::Text("Steam, app %u", g.steam_app);
            ImGui::SameLine();
            if (ImGui::TextLink("show in Steam")) sys::open_url(steam_store_url(g.steam_app));
        } else {
            ImGui::TextUnformatted("On this computer");
        }

        ui::form_label("Folder");
        if (g.source == Source::Steam) {
            ImGui::TextUnformatted(g.dir.c_str());
        } else {
            changed |= ui::path_input("dir", g.dir, nullptr, true, "The game's folder");
        }

        ui::form_label("Program", "The game's own program. vnhook starts it (or waits for it) and loads the hook into it.");
        if (ui::path_input("exe", g.exe, "the game's .exe", false, "Choose the game's program", kProgramFilter)) {
            changed = true;
            if (g.source == Source::Local && fs::is_file(g.exe)) g.dir = fs::parent(g.exe);
        }
        const auto programs = candidate_programs(g.dir);
        if (programs.size() > 1) {
            ImGui::SetNextItemWidth(ui::value_width());
            if (ImGui::BeginCombo("##programs", "Other programs in the folder")) {
                for (const auto& p : programs) {
                    if (ImGui::Selectable(p.c_str(), fs::iequals(p, fs::file_name(g.exe)))) {
                        g.exe = fs::join(g.dir, p);
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
        }

        if (g.source == Source::Local) {
            ui::form_label("Arguments", "Passed to the game's program, e.g. a language switch some games take.");
            changed |= ui::input_text("##args", g.args, "none");
        }

        ui::form_label("Start", "How the hook gets into the game.");
        {
            const bool steam = g.source == Source::Steam;
            const char* auto_label = steam ? "Automatic: Steam starts it, the hook attaches to its window"
                                           : "Automatic: the hook starts it";
            const char* labels[] = {auto_label, "The hook starts the program itself",
                                    steam ? "Steam starts it, the hook attaches to its window"
                                          : "Start it, then attach to its window"};
            int m = static_cast<int>(g.start);
            if (ImGui::Combo("##start", &m, labels, 3)) {
                g.start = static_cast<StartMode>(m);
                changed = true;
            }
            if (effective_start(g) == StartMode::Launch && steam)
                ui::text_wrapped_dim("Steam games with DRM restart through Steam when started directly; the "
                                     "hook then can't follow. Prefer the automatic choice.");
            if (const Preset* p = find_preset(g.preset); p && p->start_through_hook && effective_start(g) != StartMode::Launch)
                ui::text_colored(color::kWarn, "This game needs the hook before its first line: let the hook start it.");
        }

        ui::form_label("Architecture", "32-bit games use the 32-bit hook, 64-bit games the 64-bit one.");
        {
            int detected = pe_bits(g.exe);
            const std::string auto_label =
                "Automatic" + (detected ? " (" + std::to_string(detected) + "-bit)" : std::string());
            const char* labels[] = {auto_label.c_str(), "32-bit", "64-bit"};
            int b = g.bits == 32 ? 1 : g.bits == 64 ? 2 : 0;
            if (ImGui::Combo("##bits", &b, labels, 3)) {
                g.bits = b == 1 ? 32 : b == 2 ? 64 : 0;
                changed = true;
            }
        }

        ui::form_label("Known game", "A tested game's settings: its translation and vnlearn profiles.");
        {
            const Preset* current = find_preset(g.preset);
            if (ImGui::BeginCombo("##preset", current ? current->title : "None")) {
                if (ImGui::Selectable("None", !current)) {
                    apply_preset(g, nullptr);
                    changed = true;
                }
                for (const auto& p : presets()) {
                    if (ImGui::Selectable(p.title, current == &p)) {
                        apply_preset(g, &p);
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
            std::string engine_store;
            const char* engine = engine_label(g, engine_store);
            if (engine && *engine) ui::text_dim((std::string("Engine: ") + engine).c_str());
        }

        if (g.source == Source::Local || art_path(g, 0).empty() || !g.cover.empty()) {
            ui::form_label("Cover image", "Shown in the library. Steam games use Steam's.");
            changed |= ui::path_input("cover", g.cover, "none", false, "Choose a cover image", kImageFilter);
        }

        ui::form_section("Discord");
        ui::form_label("Show on Discord", "Rich Presence: your Discord profile says you're playing this game, and "
                                          "for how long. Steam games often show on their own.");
        {
            const bool steam = g.source == Source::Steam;
            const std::string auto_label = !lib_.settings.discord ? std::string("Automatic (no, from Settings)")
                                           : steam               ? std::string("Automatic (no: a Steam game)")
                                                                 : std::string("Automatic (yes)");
            const char* labels[] = {auto_label.c_str(), "Show this game", "Don't show this game"};
            int t = static_cast<int>(g.discord);
            if (ImGui::Combo("##discord", &t, labels, 3)) {
                g.discord = static_cast<Toggle>(t);
                changed = true;
            }
        }
        ImGui::BeginDisabled(!discord_enabled(g, lib_.settings));
        ui::form_label("Picture", "The image Discord shows next to the game: an https:// address (Discord crops it "
                                  "to a square), or the name of an image uploaded to the Discord application's "
                                  "Rich Presence art assets. Empty: Steam's cover for Steam games, none for others.");
        changed |= ui::input_text("##discordimg", g.discord_image,
                                  g.steam_app ? "Steam's cover" : "none (https://..., or an art asset's name)");
        ImGui::EndDisabled();

        if (!sys::kWindows) {
            ui::form_section("Wine");
            ui::form_label("Wine program", "Empty: the one in Settings.");
            changed |= ui::path_input("wine", g.wine, lib_.settings.wine.empty() ? "wine" : lib_.settings.wine.c_str(),
                                      false, "Choose the wine program");
            ui::form_label("Wine prefix", "Empty: the one in Settings (Steam games: their Proton prefix).");
            changed |= ui::path_input("prefix", g.wineprefix, "default", true, "Choose the Wine prefix");
        }
        ui::end_form();
    }
    ImGui::Dummy(ImVec2(0, em() * 0.5f));  // room under the last row when scrolled to the end
    ImGui::EndChild();
    if (changed) save_soon();
}

void App::draw_tab_overlay(Game& g) {
    ImGui::BeginChild("##scroll");
    const Preset* p = find_preset(g.preset);
    const std::string hook_dir = comps_.hook(game_bits(g));
    const auto installed = installed_hook_settings(hook_dir);
    auto def = [&](const char* key) { return hook_default(installed, key); };
    auto deff = [&](const char* key) { return static_cast<float>(std::atof(def(key).c_str())); };
    bool changed = false;

    if (p && !p->overlay) {
        ui::text_wrapped_dim("This game shows the Japanese and the English itself, so the hook draws no panel. "
                             "The frame limit below still applies.");
        ImGui::Spacing();
    } else {
        ui::text_wrapped_dim("The panel the hook draws in the game, above its message window. These settings "
                             "apply the next time the game starts.");
    }
    if (ui::begin_form("##overlay", true)) {
        if (!p || p->overlay) {
            ui::form_section("Panel");
            changed |= ui::setting_bool("Show the panel", g.hook, "overlay", def("overlay") != "0", nullptr);
            if (!p || p->official_english) {
                changed |= ui::setting_choice(
                    "Shows", g.hook, "overlay_language", def("overlay_language"),
                    {{"auto", "The other language (English while the game shows Japanese)"},
                     {"en", "Always the English"},
                     {"ja", "Always the Japanese"}},
                    "For games that ship an official English translation.");
            }
            changed |= ui::setting_text("Font", g.hook, "overlay_font", def("overlay_font"), nullptr);
            changed |= ui::setting_text("Japanese font", g.hook, "overlay_font_ja", def("overlay_font_ja"),
                                        "For Japanese text, when the panel shows the original.");
            changed |= ui::setting_float("Text size", g.hook, "overlay_font_size", deff("overlay_font_size"), 0.015f,
                                         0.08f, "%.3f of the screen height", nullptr);
            changed |= ui::setting_float("Width", g.hook, "overlay_width", deff("overlay_width"), 0.3f, 1.0f,
                                         "%.2f of the screen width", nullptr);
            changed |= ui::setting_choice("Anchor", g.hook, "overlay_anchor", def("overlay_anchor"),
                                          {{"bottom", "Its bottom edge at the position"},
                                           {"top", "Its top edge at the position"}},
                                          nullptr);
            changed |= ui::setting_float("Position", g.hook, "overlay_y", game_overlay_y(g), 0.0f, 1.0f,
                                         "%.2f of the screen height",
                                         "Unset: just above the game's message window and name plate.");
            changed |= ui::setting_float("Opacity", g.hook, "overlay_opacity", deff("overlay_opacity"), 0.2f, 1.0f,
                                         "%.2f", nullptr);
            changed |= ui::setting_text("Show/hide key", g.hook, "overlay_toggle_key", def("overlay_toggle_key"),
                                        "F1-F24, a letter or digit, 0x.. (a virtual-key code), or none.");
        }
        ui::form_section("Performance");
        changed |= ui::setting_int("Frame limit", g.hook, "frame_limit", std::atoi(def("frame_limit").c_str()), 0, 360,
                                   "Frames a second; 0 is off. Some engines draw a still picture at the display's "
                                   "full refresh rate; under Wine 60 saves a lot of CPU.");
        std::string engine_store;
        const char* engine = engine_label(g, engine_store);
        if (engine && std::string(engine) == "KiriKiri" && (!p || p->overlay)) {
            ui::form_section("KiriKiri (KAG)");
            changed |= ui::setting_text("Speaker macro", g.hook, "kag_name", "", "macro:attribute; empty: name:src",
                                        "name:src");
            changed |= ui::setting_text("No-speaker macro", g.hook, "kag_noname", "", "Empty: noname", "noname");
            changed |= ui::setting_text("Choice macros", g.hook, "kag_choice", "",
                                        "Space-separated macro:attribute; empty: choice:label choice3:label "
                                        "choice4:label",
                                        "choice:label choice3:label choice4:label");
        }
        ui::form_section("Connection");
        changed |= ui::setting_int("Port", g.hook, "port", std::atoi(def("port").c_str()), 1024, 65535,
                                   "Where the hook serves the text feed. The translator and vnlearn follow it.");
        changed |= ui::setting_choice("Reachable from", g.hook, "host", def("host").empty() ? "127.0.0.1" : def("host"),
                                      {{"127.0.0.1", "This computer only"}, {"0.0.0.0", "The whole network"}},
                                      "The whole network: for a vnlearn on another computer. Anyone on that network can "
                                      "then read the game's text and write in its panel, so only on one you trust. "
                                      "Windows may ask to let the game through its firewall.");
        ui::end_form();
    }
    ImGui::Dummy(ImVec2(0, em() * 0.5f));
    ImGui::EndChild();
    if (changed) save_soon();
}

void App::draw_tab_translation(Game& g) {
    ImGui::BeginChild("##scroll");
    const Preset* p = find_preset(g.preset);
    const auto ini_values = installed_translate_settings(comps_, lib_.settings);
    auto ini = [&](const char* k, const char* fallback) {
        auto it = ini_values.find(k);
        return it != ini_values.end() && !it->second.empty() ? it->second : std::string(fallback);
    };
    bool changed = false;
    const bool libre = effective_engine(g, lib_.settings) == "libretranslate";

    if (p && p->official_english)
        ui::text_wrapped_dim("This game ships an official English translation, so it needs no translator.");
    else if (libre)
        ui::text_wrapped_dim("vnhook-translate sends each line to LibreTranslate, which translates on this computer, "
                             "and the hook shows the English in the game.");
    else
        ui::text_wrapped_dim("vnhook-translate sends each line to a language model (LM Studio by default, or any "
                             "OpenAI-compatible API) and the hook shows the English in the game.");
    ImGui::Spacing();

    if (ui::begin_form("##translation", true)) {
        ui::form_label("Translator");
        {
            const bool auto_on = !(p && p->official_english);
            const std::string auto_label = std::string("Automatic (") + (auto_on ? "on" : "off") + ")";
            const char* labels[] = {auto_label.c_str(), "On", "Off"};
            int t = static_cast<int>(g.translator);
            if (ImGui::Combo("##translator", &t, labels, 3)) {
                g.translator = static_cast<Toggle>(t);
                changed = true;
            }
        }
        if (comps_.translator.empty()) {
            ui::form_label("");
            ui::text_colored(color::kWarn, "vnhook-translate wasn't found: set it in Settings.");
        }
        changed |= ui::setting_choice("Engine", g.translate, "engine", lib_.settings.engine,
                                      {{"llm", "Language model (LLM)"}, {"libretranslate", "LibreTranslate"}},
                                      "A language model translates best, with the profile's prompt and the lines "
                                      "before. LibreTranslate is free and runs on this computer, but is rougher. "
                                      "Empty: the one in Settings.");

        ui::form_label("Game profile", libre ? "The speaker names for this game (profiles/*.ini); LibreTranslate "
                                               "uses no prompt or examples."
                                             : "The prompt, examples and speaker names for this game (profiles/*.ini).");
        {
            const auto profiles = translate_profiles(comps_.profiles);
            std::string preview = g.translate_profile.empty() ? "Generic (no game profile)" : g.translate_profile;
            const float bw = ImGui::CalcTextSize("Browse...").x + ImGui::GetStyle().FramePadding.x * 2;
            ImGui::SetNextItemWidth(ui::value_width() - bw - ImGui::GetStyle().ItemSpacing.x);
            if (ImGui::BeginCombo("##profile", preview.c_str())) {
                if (ImGui::Selectable("Generic (no game profile)", g.translate_profile.empty())) {
                    g.translate_profile.clear();
                    changed = true;
                }
                for (const auto& pr : profiles) {
                    if (ImGui::Selectable(pr.id.c_str(), pr.id == g.translate_profile)) {
                        g.translate_profile = pr.id;
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            if (ImGui::Button("Browse...")) {
                std::string picked;
                if (sys::pick_file("Choose a translation profile", comps_.profiles, kIniFilter, picked) ==
                    sys::Dialog::Ok) {
                    // A profile in the profiles folder is kept by name, so it follows updates.
                    g.translate_profile =
                        fs::iequals(fs::normalize(fs::parent(picked)), fs::normalize(comps_.profiles)) ? fs::file_name(picked)
                                                                                                    : picked;
                    changed = true;
                }
            }
        }

        if (libre) {
            ui::form_section("LibreTranslate");
            ui::form_label("Server", "Set in Settings > Translation.");
            const bool local = lib_.settings.libre_url.empty();
            const std::string url = local ? "http://127.0.0.1:" + std::to_string(lib_.settings.libre_port)
                                          : lib_.settings.libre_url;
            if (local && !installed(Extra::Libre)) {
                ImGui::TextUnformatted("On this computer, started with the game");
                ui::form_label("");
                install_offer(Extra::Libre);
            } else {
                ImGui::TextUnformatted(local ? "On this computer, started with the game" : url.c_str());
                ui::form_label("");
                const bool running = check_ && !check_->done;
                ImGui::BeginDisabled(running);
                if (ImGui::Button(running ? "Checking..." : "Check the server")) {
                    auto c = std::make_shared<ServerCheck>();
                    c->game = g.id;
                    check_ = c;
                    LibreSettings ls;
                    ls.url = url;
                    ls.api_key = lib_.settings.libre_key;
                    std::thread([c, ls, local] {
                        bool pair = false;
                        bool reached = false;
                        std::string err;
                        c->ok = libre_check(ls, pair, err, &reached) && pair;
                        c->message = c->ok    ? "LibreTranslate answers and translates Japanese to English"
                                     : !reached && local ? "It isn't running: it starts with the game"
                                     : !err.empty()      ? err
                                                         : "It answers, but doesn't translate Japanese to English";
                        c->done = true;
                    }).detach();
                }
                ImGui::EndDisabled();
                if (check_ && check_->done && check_->game == g.id) {
                    ImGui::SameLine();
                    ui::text_colored(check_->ok ? color::kGood : color::kDim, check_->message.c_str());
                }
            }
        }

        const std::string def_api = !lib_.settings.api.empty() ? lib_.settings.api : ini("api", "http://127.0.0.1:1234/v1");
        const std::string def_model = !lib_.settings.model.empty() ? lib_.settings.model : ini("model", "");
        if (!libre) {
            ui::form_section("Model");
            changed |= ui::setting_text("Model", g.translate, "model", def_model, "The model's id on the server.");
            if (check_ && check_->done && check_->ok && check_->game == g.id && !check_->models.empty()) {
                ui::form_label("");
                if (ImGui::BeginCombo("##models", "Models on the server")) {
                    for (const auto& m : check_->models) {
                        if (ImGui::Selectable(m.c_str())) {
                            g.translate["model"] = m;
                            changed = true;
                        }
                    }
                    ImGui::EndCombo();
                }
            }
            changed |= ui::setting_text("Server", g.translate, "api", def_api,
                                        "OpenAI-compatible endpoint: LM Studio's http://127.0.0.1:1234/v1, or e.g. "
                                        "https://api.openai.com/v1, or Gemini's (free tier) "
                                        "https://generativelanguage.googleapis.com/v1beta/openai.");
            // The key: a password field.
            changed |= ui::setting_text("API key", g.translate, "api_key", "",
                                        "Empty: the one in Settings, then vnhook-translate.ini, then $GEMINI_API_KEY "
                                        "for Gemini, or else $LM_API_TOKEN or $OPENAI_API_KEY.",
                                        !lib_.settings.api_key.empty() ? "from Settings" : "none",
                                        ImGuiInputTextFlags_Password);
            changed |= ui::setting_choice("Reasoning effort", g.translate, "reasoning_effort",
                                          !lib_.settings.reasoning_effort.empty() ? lib_.settings.reasoning_effort
                                                                                  : ini("reasoning_effort", ""),
                                          {{"", "Server default"},
                                           {"none", "none"},
                                           {"minimal", "minimal"},
                                           {"low", "low"},
                                           {"medium", "medium"},
                                           {"high", "high"}},
                                          "Reasoning models (gpt-5.x, o-series, Gemini): the lowest effort is the "
                                          "fastest. One the model doesn't take is replaced by the lowest it does.");
            ui::form_label("");
            {
                const bool running = check_ && !check_->done;
                ImGui::BeginDisabled(running);
                if (ImGui::Button(running ? "Checking..." : "Check the server")) {
                    auto c = std::make_shared<ServerCheck>();
                    c->game = g.id;
                    check_ = c;
                    LlmSettings s;
                    auto get = [&](const char* k, const std::string& fallback) {
                        auto it = g.translate.find(k);
                        return it != g.translate.end() && !it->second.empty() ? it->second : fallback;
                    };
                    s.api_base = get("api", def_api);
                    s.api_key = get("api_key", !lib_.settings.api_key.empty() ? lib_.settings.api_key : ini("api_key", ""));
                    if (s.api_key.empty()) s.api_key = llm_env_api_key(s.api_base);  // as vnhook-translate does
                    s.timeout_ms = 10000;
                    const std::string model = get("model", def_model);
                    std::thread([c, s, model] {
                        std::string err;
                        c->ok = llm_list_models(s, c->models, err);
                        if (!c->ok) {
                            c->message = err;
                        } else if (!model.empty() && !c->models.empty() &&
                                   std::find(c->models.begin(), c->models.end(), model) == c->models.end()) {
                            c->message = "The server answers, but doesn't list " + model;
                        } else {
                            c->message = "The server answers (" + std::to_string(c->models.size()) + " models)";
                        }
                        c->done = true;
                    }).detach();
                }
                ImGui::EndDisabled();
                if (check_ && check_->done && check_->game == g.id) {
                    ImGui::SameLine();
                    ui::text_colored(check_->ok ? color::kGood : color::kError, check_->message.c_str());
                }
            }
        }  // the model's settings

        ui::form_section("Output");
        if (!libre)
            changed |= ui::setting_int("Context lines", g.translate, "context", std::atoi(ini("context", "8").c_str()),
                                       0, 64, "Previous lines sent to the model with each line.");
        changed |= ui::setting_bool("Show in the game", g.translate, "overlay", true,
                                    "Send translations to the hook's panel; off prints them only.");
        changed |= ui::setting_bool("Copy to the clipboard", g.translate, "clipboard", false,
                                    "Copy each translation to the clipboard (Windows).");
        ui::form_label("Transcripts");
        ui::text_dim(fs::join(data_dir_, "logs").c_str());
        ui::end_form();
    }
    ImGui::Dummy(ImVec2(0, em() * 0.5f));
    ImGui::EndChild();
    if (changed) save_soon();
}

void App::draw_tab_learn(Game& g) {
    ImGui::BeginChild("##scroll");
    bool changed = false;
    ui::text_wrapped_dim("vnlearn follows the game in your browser: each line with furigana, a dictionary and an "
                         "AI tutor that explains the grammar.");
    ImGui::Spacing();
    if (is_learn_dir(comps_.learn) && !learn_available()) {
        install_offer(Extra::Learn);
        ImGui::Spacing();
    }
    if (ui::begin_form("##learn")) {
        ui::form_label("Start vnlearn");
        {
            const std::string auto_label =
                std::string("Automatic (") + (lib_.settings.learn ? "yes" : "no") + ", from Settings)";
            const char* labels[] = {auto_label.c_str(), "With this game", "Not with this game"};
            int t = static_cast<int>(g.learn);
            if (ImGui::Combo("##learn", &t, labels, 3)) {
                g.learn = static_cast<Toggle>(t);
                changed = true;
            }
        }
        ui::form_label("Tutor profile", "Background the tutor gets about the game: its setting and cast.");
        {
            const auto profiles = learn_profiles(comps_.learn);
            std::string preview = "Keep vnlearn's choice";
            for (const auto& pr : profiles) {
                if (pr.id == g.learn_profile) preview = pr.title;
            }
            if (!g.learn_profile.empty() && preview == "Keep vnlearn's choice") preview = g.learn_profile;
            if (ImGui::BeginCombo("##lprofile", preview.c_str())) {
                if (ImGui::Selectable("Keep vnlearn's choice", g.learn_profile.empty())) {
                    g.learn_profile.clear();
                    changed = true;
                }
                for (const auto& pr : profiles) {
                    if (ImGui::Selectable(pr.title.c_str(), pr.id == g.learn_profile)) {
                        g.learn_profile = pr.id;
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
        }
        ui::form_label("Now", "vnlearn keeps running after the game closes, until the launcher quits, so its "
                              "dictionary and the lines it kept stay at hand.");
        learn_controls("##tablearn");
        ui::form_label(lib_.settings.learn_url.empty() ? "Installed" : "Server");
        if (!lib_.settings.learn_url.empty()) ui::text_dim((lib_.settings.learn_url + " (from Settings)").c_str());
        else if (!is_learn_dir(comps_.learn)) ui::text_colored(color::kWarn, "vnlearn wasn't found: set its folder in Settings.");
        else if (!installed(Extra::Learn)) ui::text_dim("No (optional)");
        else {
            const PySetup ls = learn_setup(extras_input());
            ui::text_dim((ls.dev ? ls.venv : fs::parent(ls.venv)).c_str());
        }
        ui::end_form();
    }
    ImGui::Dummy(ImVec2(0, em() * 0.5f));
    ImGui::EndChild();
    if (changed) save_soon();
}

void App::draw_tab_log(Game& g) {
    auto log = log_for(g.id);
    // The search's matches go with the lines they index.
    auto forget_matches = [this] {
        log_matches_.clear();
        log_searched_ = 0;
    };
    if (log_game_ != g.id) {
        log_game_ = g.id;
        log_lines_.clear();
        log_seen_ = 0;
        forget_matches();
    }
    std::vector<LogLine> fresh;
    const size_t total = log->copy_since(log_seen_, fresh);
    if (total < log_seen_) {  // cleared
        log_lines_.clear();
        forget_matches();
    }
    for (auto& l : fresh) log_lines_.push_back(std::move(l));
    log_seen_ = total;
    if (log_lines_.size() > 20000) {
        log_lines_.erase(log_lines_.begin(), log_lines_.begin() + 2000);
        forget_matches();
    }
    // Brings log_matches_ up to the search box and the lines that came in.
    auto search = [this] {
        const std::string needle = fs::lower(log_search_);
        if (needle != log_matches_for_) {
            log_matches_for_ = needle;
            log_matches_.clear();
            log_searched_ = 0;
        }
        if (needle.empty()) return;
        for (; log_searched_ < log_lines_.size(); ++log_searched_) {
            if (fs::lower(log_lines_[log_searched_].text).find(needle) != std::string::npos)
                log_matches_.push_back(log_searched_);
        }
    };
    search();

    if (ImGui::Button("Copy")) {
        std::string all;
        auto add = [&all](const LogLine& l) {
            all += std::string("[") + log_source_name(l.source) + "] " + l.text + "\n";
        };
        if (log_search_.empty()) {
            for (const auto& l : log_lines_) add(l);
        } else {
            for (size_t i : log_matches_) add(log_lines_[i]);
        }
        ImGui::SetClipboardText(all.c_str());
    }
    ImGui::SetItemTooltip(log_search_.empty() ? "Copy the log" : "Copy the lines that match the search");
    ImGui::SameLine();
    if (ImGui::Button("Clear")) {
        log->clear();
        log_lines_.clear();
        log_seen_ = log->size();
        forget_matches();
    }
    ImGui::SameLine();
    if (ImGui::Button("Logs folder")) {
        fs::make_dirs(fs::join(data_dir_, "logs"));
        sys::open_folder(fs::join(data_dir_, "logs"));
    }
    ImGui::SameLine();
    ImGui::Checkbox("Follow", &log_follow_);

    // Search: shows only the lines that contain the text (any case), marked.
    // Ctrl+F (Cmd+F on a Mac) goes to it; Escape empties it.
    ImGui::SameLine(0, em() * 1.5f);
    ImGui::SetNextItemWidth(em() * 16);
    ImGui::SetNextItemShortcut(ImGuiMod_Ctrl | ImGuiKey_F, ImGuiInputFlags_RouteGlobal);
    ImGui::InputTextWithHint("##logsearch", "Search", &log_search_, ImGuiInputTextFlags_EscapeClearsAll);
#ifdef __APPLE__
    ImGui::SetItemTooltip("Show only the lines that contain this (Cmd+F)");
#else
    ImGui::SetItemTooltip("Show only the lines that contain this (Ctrl+F)");
#endif
    search();
    const bool searching = !log_matches_for_.empty();
    if (searching) {
        ImGui::SameLine();
        const std::string count = log_matches_.empty() ? std::string("no lines match")
                                  : std::to_string(log_matches_.size()) + " of " + std::to_string(log_lines_.size()) +
                                        (log_lines_.size() == 1 ? " line" : " lines");
        ui::text_dim(count.c_str());
    }

    ImGui::PushStyleColor(ImGuiCol_ChildBg, color::rgb(0x101216));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(em() * 0.6f, em() * 0.5f));
    ImGui::BeginChild("##logview", ImVec2(0, -em() * 0.75f), ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PopStyleVar();
    // The lines' text in a column after the widest source's name.
    const float text_x = ImGui::GetCursorPosX() + ImGui::CalcTextSize(log_source_name(LogSource::Libre)).x + em();
    if (log_lines_.empty()) ui::text_dim("Nothing yet. Press Play: the hook, the translator and vnlearn report here.");
    else if (searching && log_matches_.empty()) ui::text_dim(("No line contains \"" + log_search_ + "\".").c_str());
    const std::string& needle = log_matches_for_;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiListClipper clip;
    clip.Begin(static_cast<int>(searching ? log_matches_.size() : log_lines_.size()));
    while (clip.Step()) {
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
            const size_t at = static_cast<size_t>(i);
            const LogLine& l = log_lines_[searching ? log_matches_[at] : at];
            ImU32 c = color::kDim;
            switch (l.source) {
            case LogSource::Hook: c = color::rgb(0xC6A0F6); break;
            case LogSource::Translator: c = color::rgb(0x7DCFFF); break;
            case LogSource::Learn: c = color::rgb(0x9ECE6A); break;
            default: c = color::rgb(0xE0AF68); break;
            }
            ImGui::PushStyleColor(ImGuiCol_Text, c);
            ImGui::TextUnformatted(log_source_name(l.source));
            ImGui::PopStyleColor();
            ImGui::SameLine(text_x);
            if (searching) {
                // Marks behind the text. Lower-casing keeps byte offsets, and a
                // match of whole UTF-8 characters starts and ends on them.
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const float h = ImGui::GetTextLineHeight();
                const char* s = l.text.c_str();
                const std::string low = fs::lower(l.text);
                for (size_t k = low.find(needle); k != std::string::npos; k = low.find(needle, k + needle.size())) {
                    const float x0 = p.x + ImGui::CalcTextSize(s, s + k).x;
                    const float x1 = x0 + ImGui::CalcTextSize(s + k, s + k + needle.size()).x;
                    dl->AddRectFilled(ImVec2(x0, p.y), ImVec2(x1, p.y + h), color::rgb(0xE5B454, 110), 2.0f);
                }
            }
            if (l.error) ui::text_colored(color::kError, l.text.c_str());
            else ImGui::TextUnformatted(l.text.c_str());
        }
    }
    if (log_follow_ && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - em()) ImGui::SetScrollHereY(1.0f);
    else if (log_follow_ && !fresh.empty()) ImGui::SetScrollHereY(1.0f);
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

// --- status bar ----------------------------------------------------------------------

void App::draw_status_bar(float height) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, color::rgb(0x111318));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(em() * 0.75f, (height - ImGui::GetFontSize()) * 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::BeginChild("##status", ImVec2(0, height), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar(2);
    auto item = [&](const char* label, bool ok, const std::string& detail) {
        ui::text_colored(ok ? color::kGood : color::kError, ok ? "\xE2\x9C\x93" : "\xE2\x9C\x97");
        ImGui::SameLine(0, em() * 0.3f);
        ui::text_dim(label);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", detail.c_str());
        if (ImGui::IsItemClicked()) open_settings_ = true;
        ImGui::SameLine(0, em() * 1.1f);
    };
    item("32-bit hook", is_hook_dir(comps_.hook32, 32), short_path(comps_.hook32));
    item("64-bit hook", is_hook_dir(comps_.hook64, 64), short_path(comps_.hook64));
    item("Translator", fs::is_file(comps_.translator), short_path(comps_.translator));
    // The optional parts: installed, being installed, or not.
    auto extra_item = [&](Extra e, const std::string& where) {
        const std::string name = extra_name(e);
        if (installing(e)) {
            ui::text_colored(color::kAccent, "\xE2\x97\x8C");
            ImGui::SameLine(0, em() * 0.3f);
            ui::text_dim((name + ": installing").c_str());
            if (ImGui::IsItemClicked()) {
                dialog_extra_ = e;
                open_install_ = true;
            }
            ImGui::SameLine(0, em() * 1.1f);
        } else if (installed(e)) {
            item(name.c_str(), true, where);
        } else {
            ui::text_dim("\xE2\x97\x8B");
            ImGui::SameLine(0, em() * 0.3f);
            ui::text_dim(name.c_str());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Not installed (optional): click to install it");
            if (ImGui::IsItemClicked()) open_installer(e);
            ImGui::SameLine(0, em() * 1.1f);
        }
    };
    // LibreTranslate only once it is of use: chosen, or installed.
    if (lib_.settings.libre_url.empty() &&
        (lib_.settings.engine == "libretranslate" || requested(Extra::Libre) || installing(Extra::Libre) ||
         installed(Extra::Libre)))
        extra_item(Extra::Libre, short_path(fs::join(data_dir_, "libretranslate")));
    const bool learn_remote = !lib_.settings.learn_url.empty();
    if (!learn_remote && !is_learn_dir(comps_.learn)) {
        item("vnlearn", false, "not found");
    } else if (learn_remote || (installed(Extra::Learn) && !installing(Extra::Learn))) {
        // Running or not; a click opens its page, starting it first if needed.
        const bool on = learn_->running();
        ui::text_colored(on ? color::kGood : color::kDim, on ? "\xE2\x97\x8F" : "\xE2\x97\x8B");
        ImGui::SameLine(0, em() * 0.3f);
        ui::text_dim(!learn_->busy() ? "vnlearn" : learn_remote ? "vnlearn: connecting" : "vnlearn: starting");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", on ? ("Running at " + learn_->url() + ": click to open it").c_str()
                                       : learn_remote ? "Not connected: click to connect to it and open its page"
                                       : "Not running: click to start it and open its page");
        if (ImGui::IsItemClicked()) start_learn(true);
        ImGui::SameLine(0, em() * 1.1f);
    } else {
        extra_item(Extra::Learn, short_path(comps_.learn));
    }
    item("Steam", !steam_root_.empty(), steam_root_.empty() ? std::string("not found") : steam_root_);

    if (session_ && session_->active()) {
        if (const Game* g = lib_.find(session_->game_id())) {
            const std::string text = g->title + " \xE2\x80\x94 " + session_->status();
            const float w = ImGui::CalcTextSize(text.c_str()).x;
            ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetContentRegionMax().x - w));
            ui::text_colored(color::kGood, text.c_str());
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

// --- dialogs -----------------------------------------------------------------------------

void App::draw_settings() {
    if (open_settings_) {
        ImGui::OpenPopup("Settings");
        open_settings_ = false;
        refresh_components();
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(std::min(em() * 48.0f, vp->WorkSize.x * 0.92f),
                                    std::min(em() * 40.0f, vp->WorkSize.y * 0.9f)),
                             ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    bool open = true;
    if (!ImGui::BeginPopupModal("Settings", &open)) return;
    Settings& s = lib_.settings;
    bool changed = false, components_changed = false;
    ImGui::BeginChild("##settings", ImVec2(0, -ImGui::GetFrameHeightWithSpacing() - em() * 0.3f));

    // Components are found automatically; a field here names one instead.
    const Components found = locate_components(Settings(), program_dir_);
    auto comp_row = [&](const char* label, std::string& value, const std::string& auto_value, bool ok, bool folder,
                        const char* help) {
        ImGui::PushID(label);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        // The labels line up whichever mark is before them.
        const float x = ImGui::GetCursorPosX();
        const float mark_w = std::max(ImGui::CalcTextSize("\xE2\x9C\x93").x, ImGui::CalcTextSize("\xE2\x9C\x97").x);
        ui::text_colored(ok ? color::kGood : color::kError, ok ? "\xE2\x9C\x93" : "\xE2\x9C\x97");
        ImGui::SameLine();
        ImGui::SetCursorPosX(x + mark_w + em() * 0.35f);
        ImGui::TextUnformatted(label);
        if (help) ui::help_marker(help);
        ImGui::TableNextColumn();
        const std::string hint = auto_value.empty() ? "not found" : "automatic: " + auto_value;
        if (ui::path_input("p", value, hint.c_str(), folder, label)) components_changed = true;
        ImGui::PopID();
    };
    if (ui::begin_form("##components")) {
        ui::form_section("Components");
        comp_row("32-bit hook", s.hook32_dir, found.hook32, is_hook_dir(comps_.hook32, 32), true,
                 "The folder with the 32-bit vnhook.dll and vnhook-inject.exe (SiglusEngine, KiriKiri, Unity, PAL games).");
        comp_row("64-bit hook", s.hook64_dir, found.hook64, is_hook_dir(comps_.hook64, 64), true,
                 "The folder with the 64-bit vnhook.dll and vnhook-inject.exe (Summer Pockets REFLECTION BLUE).");
        comp_row("Translator", s.translator, found.translator, fs::is_file(comps_.translator), false,
                 "The vnhook-translate program.");
        comp_row("Translation profiles", s.profiles_dir, found.profiles, fs::is_dir(comps_.profiles), true, nullptr);
        comp_row("vnlearn", s.learn_dir, found.learn, is_learn_dir(comps_.learn), true,
                 "The learn folder of vnhook (it holds vnlearn/ and requirements.txt).");
        {
            std::string auto_steam = sys::steam_root_from_os();
            comp_row("Steam", s.steam_root, auto_steam, !steam_root_.empty(), true, "Steam's own folder.");
        }

        ui::form_section("Translation");
        const auto ini_values = installed_translate_settings(comps_, s);
        auto ini = [&](const char* k, const char* fallback) {
            auto it = ini_values.find(k);
            return it != ini_values.end() && !it->second.empty() ? it->second : std::string(fallback);
        };
        ui::form_label("Engine", "What translates the games without English, unless a game's Translation tab says "
                                 "otherwise. A language model translates best; LibreTranslate is free and runs on "
                                 "this computer, but is rougher.");
        {
            const char* engines[] = {"Language model (LLM)", "LibreTranslate"};
            int e = s.engine == "libretranslate" ? 1 : 0;
            if (ImGui::Combo("##engine", &e, engines, 2)) {
                s.engine = e ? "libretranslate" : "llm";
                changed = true;
            }
        }
        if (s.engine == "libretranslate" && s.libre_url.empty() && !installed(Extra::Libre)) {
            ui::form_label("");
            ui::text_colored(color::kWarn, "LibreTranslate isn't installed (below): games start without translation.");
        }

        ui::form_section("Language model (LLM)");
        ui::form_label("Server", "Every game's translator uses this unless its Translation tab sets another. An "
                                 "OpenAI-compatible endpoint: LM Studio's, https://api.openai.com/v1, or Gemini's "
                                 "(free tier) https://generativelanguage.googleapis.com/v1beta/openai.");
        changed |= ui::input_text("##api", s.api, ini("api", "http://127.0.0.1:1234/v1").c_str());
        ui::form_label("Model");
        changed |= ui::input_text("##model", s.model, ini("model", "the server's").c_str());
        if (check_ && check_->done && check_->ok && check_->game.empty() && !check_->models.empty()) {
            ui::form_label("");
            if (ImGui::BeginCombo("##models", "Models on the server")) {
                for (const auto& m : check_->models) {
                    if (ImGui::Selectable(m.c_str())) {
                        s.model = m;
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
        }
        ui::form_label("API key", "Saved in the library file. Empty: vnhook-translate.ini's, then $GEMINI_API_KEY "
                                  "for Gemini, or else $LM_API_TOKEN or $OPENAI_API_KEY.");
        changed |= ImGui::InputTextWithHint("##key", "none", &s.api_key, ImGuiInputTextFlags_Password);
        ui::form_label("Reasoning effort", "Reasoning models (gpt-5.x, o-series, Gemini): the lowest effort is the "
                                           "fastest. One the model doesn't take is replaced by the lowest it does.");
        {
            const char* efforts[] = {"", "none", "minimal", "low", "medium", "high"};
            const char* preview = s.reasoning_effort.empty() ? "Server default" : s.reasoning_effort.c_str();
            if (ImGui::BeginCombo("##effort", preview)) {
                for (const char* e : efforts) {
                    if (ImGui::Selectable(*e ? e : "Server default", s.reasoning_effort == e)) {
                        s.reasoning_effort = e;
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
        }
        ui::form_label("Other settings file", "Another vnhook-translate.ini to start from (sampling, context, ...).");
        changed |= ui::path_input("tcfg", s.translate_config, "the one next to vnhook-translate", false,
                                  "Choose a vnhook-translate.ini", kIniFilter);
        ui::form_label("");
        {
            const bool running = check_ && !check_->done;
            ImGui::BeginDisabled(running);
            if (ImGui::Button(running ? "Checking..." : "Check the server")) {
                auto c = std::make_shared<ServerCheck>();
                check_ = c;
                LlmSettings ls;
                ls.api_base = !s.api.empty() ? s.api : ini("api", "http://127.0.0.1:1234/v1");
                ls.api_key = !s.api_key.empty() ? s.api_key : ini("api_key", "");
                if (ls.api_key.empty()) ls.api_key = llm_env_api_key(ls.api_base);  // as vnhook-translate does
                ls.timeout_ms = 10000;
                std::thread([c, ls] {
                    std::string err;
                    c->ok = llm_list_models(ls, c->models, err);
                    c->message = c->ok ? "The server answers (" + std::to_string(c->models.size()) + " models)" : err;
                    c->done = true;
                }).detach();
            }
            ImGui::EndDisabled();
            if (check_ && check_->done && check_->game.empty() && !check_->libre) {
                ImGui::SameLine();
                ui::text_colored(check_->ok ? color::kGood : color::kError, check_->message.c_str());
            }
        }

        ui::form_section("LibreTranslate");
        ui::form_label("Installed", "LibreTranslate is optional: free machine translation on this computer, started "
                                    "with each game. It needs Python 3.11 or newer, and about 620 MB.");
        if (installing(Extra::Libre)) {
            ui::text_dim(("Installing: " + extras_[static_cast<int>(Extra::Libre)].install->status()).c_str());
            ImGui::SameLine();
            if (ImGui::Button("Show##libreinstall")) {
                dialog_extra_ = Extra::Libre;
                open_install_ = true;
            }
        } else if (installed(Extra::Libre)) {
            const std::string where = fs::join(data_dir_, "libretranslate");
            ui::text_colored(color::kGood, "\xE2\x9C\x93");
            ImGui::SameLine(0, em() * 0.3f);
            ui::text_dim(ui::ellipsize(where, ImGui::GetContentRegionAvail().x).c_str());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", where.c_str());
        } else {
            ui::text_dim("No");
            ImGui::SameLine(0, em());
            if (ImGui::Button("Install LibreTranslate...")) open_installer(Extra::Libre);
        }
        ui::form_label("Server", "Empty: the one installed here, started with each game. Or another LibreTranslate "
                                 "server, e.g. http://192.168.1.20:5000.");
        changed |= ui::input_text("##libreurl", s.libre_url, "the one installed here");
        ui::form_label("API key", "For a server that requires one. Saved in the library file.");
        changed |= ImGui::InputTextWithHint("##librekey", "none", &s.libre_key, ImGuiInputTextFlags_Password);
        ui::form_label("Port", "The installed one's.");
        ImGui::BeginDisabled(!s.libre_url.empty());
        if (ImGui::InputInt("##libreport", &s.libre_port)) {
            s.libre_port = std::clamp(s.libre_port, 1024, 65535);
            changed = true;
        }
        ImGui::EndDisabled();
        if (!s.libre_url.empty()) {
            ui::form_label("");
            const bool running = check_ && !check_->done;
            ImGui::BeginDisabled(running);
            if (ImGui::Button(running ? "Checking...##libre" : "Check the server##libre")) {
                auto c = std::make_shared<ServerCheck>();
                c->libre = true;
                check_ = c;
                LibreSettings ls;
                ls.url = s.libre_url;
                ls.api_key = s.libre_key;
                std::thread([c, ls] {
                    bool pair = false;
                    std::string err;
                    c->ok = libre_check(ls, pair, err) && pair;
                    c->message = c->ok           ? "LibreTranslate answers and translates Japanese to English"
                                 : !err.empty() ? err
                                                : "It answers, but doesn't translate Japanese to English";
                    c->done = true;
                }).detach();
            }
            ImGui::EndDisabled();
            if (check_ && check_->done && check_->game.empty() && check_->libre) {
                ImGui::SameLine();
                ui::text_colored(check_->ok ? color::kGood : color::kError, check_->message.c_str());
            }
        }

        ui::form_section("vnlearn");
        const bool learn_ready = installed(Extra::Learn);
        ui::form_label("Server", "Empty: the one installed here, started by the launcher. Or a vnlearn running "
                                 "elsewhere, such as on another computer, e.g. http://192.168.1.20:8765; the launcher "
                                 "only connects to it. That computer must reach the hook too: see a game's Overlay "
                                 "tab > Connection > Reachable from.");
        changed |= ui::input_text("##learnurl", s.learn_url, "the one installed here");
        {
            std::string url, err;
            if (!learn_server(s, url, err)) {
                ui::form_label("");
                ui::text_colored(color::kWarn, err.c_str());
            }
        }
        ui::form_label("Installed", "vnlearn is optional: a study companion in the browser. It needs Python 3.11 or "
                                    "newer, and about 360 MB for its packages and dictionaries.");
        if (!is_learn_dir(comps_.learn)) {
            ui::text_colored(color::kWarn, "Its folder wasn't found (Components, above).");
        } else if (installing(Extra::Learn)) {
            ui::text_dim(("Installing: " + extras_[static_cast<int>(Extra::Learn)].install->status()).c_str());
            ImGui::SameLine();
            if (ImGui::Button("Show##learninstall")) {
                dialog_extra_ = Extra::Learn;
                open_install_ = true;
            }
        } else if (learn_ready) {
            const PySetup ls = learn_setup(extras_input());
            const std::string where = ls.dev ? ls.venv : fs::parent(ls.venv);
            ui::text_colored(color::kGood, "\xE2\x9C\x93");
            ImGui::SameLine(0, em() * 0.3f);
            ui::text_dim(ui::ellipsize(where, ImGui::GetContentRegionAvail().x).c_str());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", where.c_str());
        } else {
            ui::text_dim("No");
            ImGui::SameLine(0, em());
            if (ImGui::Button("Install vnlearn...")) open_installer(Extra::Learn);
        }
        ui::form_label("Now", "Once started, vnlearn runs until the launcher quits: closing or stopping a game "
                              "leaves it open, with the game's lines and its dictionary.");
        learn_controls("##setlearn");
        ImGui::BeginDisabled(!learn_available());
        ui::form_label("Start it with each game", "If it isn't running yet; a server set above is connected to. A game's vnlearn tab can say otherwise.");
        changed |= ImGui::Checkbox("##learn", &s.learn);
        ui::form_label("Start it when the launcher opens", "Without opening its page: click vnlearn in the status "
                                                           "bar for that.");
        changed |= ImGui::Checkbox("##learnlaunch", &s.learn_at_launch);
        ImGui::EndDisabled();
        ui::form_label("Open its page", "When a game starts vnlearn, once per launcher run.");
        changed |= ImGui::Checkbox("##open", &s.learn_open);
        ui::form_label("Port", "The installed one's.");
        ImGui::BeginDisabled(!s.learn_url.empty());
        if (ImGui::InputInt("##lport", &s.learn_port)) {
            s.learn_port = std::clamp(s.learn_port, 1024, 65535);
            changed = true;
        }
        ImGui::EndDisabled();
        ui::form_section("Python");
        ui::form_label("Python", "For installing vnlearn and LibreTranslate: Python 3.11 or newer. Empty: found by "
                                 "itself (uv, or python, py -3 or python3 from the PATH).");
        changed |= ui::input_text("##python", s.python, "automatic");

        if (!sys::kWindows) {
            ui::form_section("Wine");
            ui::form_label("Wine program", "Runs the hook's injector and games that aren't on Steam.");
            changed |= ui::path_input("wine", s.wine, "wine (from the PATH)", false, "Choose the wine program");
            ui::form_label("Wine prefix");
            changed |= ui::path_input("prefix", s.wineprefix, "~/.wine", true, "Choose the Wine prefix");
        }

        ui::form_section("Discord");
        ui::form_label("Show what you play", "Rich Presence: while a game plays, your Discord profile shows its "
                                             "title and for how long. Needs the Discord app running on this "
                                             "computer. On for games that aren't on Steam; a game's page can say "
                                             "otherwise.");
        changed |= ImGui::Checkbox("##discord", &s.discord);
        if (s.discord) {
            const auto st = discord_.state();
            const std::string err = discord_.error();
            ImGui::SameLine(0, em());
            if (discord_client_id(s).empty())
                ui::text_colored(color::kWarn, "Needs a Discord application id (below)");
            else if (st == DiscordPresence::State::Failed || !err.empty())
                ui::text_colored(color::kError, err.empty() ? "Failed" : err.c_str());
            else if (st != DiscordPresence::State::Off)
                ui::text_colored(st == DiscordPresence::State::Connected ? color::kGood : color::kDim,
                                 st == DiscordPresence::State::Connected ? "\xE2\x97\x8F shown on Discord"
                                                                         : "Waiting for Discord to run");
        }
        ui::form_label("Application id", "The Discord application the presence uses (from discord.com/developers). "
                                         "One is enough for every game: Discord shows the game's title instead of "
                                         "its name. Its art's names can be used as pictures. Empty: vnhook's.");
        ImGui::BeginDisabled(!s.discord);
        changed |= ui::input_text("##discordid", s.discord_client_id,
                                  *kDiscordClientId ? "vnhook's" : "none set (a number)", ImGuiInputTextFlags_CharsDecimal);
        ImGui::EndDisabled();

        ui::form_section("Data");
        ui::form_label("Library and logs",
                       "library.json, logs, translation caches, and vnlearn's and LibreTranslate's installations.");
        if (ImGui::TextLink(data_dir_.c_str())) {
            fs::make_dirs(data_dir_);
            sys::open_folder(data_dir_);
        }
        ui::end_form();
    }
    ImGui::Dummy(ImVec2(0, em() * 0.5f));
    ImGui::EndChild();

    const float bw = em() * 6.0f;
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::max(0.0f, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeight()));
    align_right(bw);
    if (ImGui::Button("Done", ImVec2(bw, 0)) || !open) ImGui::CloseCurrentPopup();
    draw_install_dialog();  // on top of Settings when opened from it
    ImGui::EndPopup();

    if (components_changed) {
        refresh_components();
        refresh_steam();
        changed = true;
    }
    if (changed) save_soon();
}

void App::draw_add_steam() {
    if (open_add_steam_) {
        open_add_steam_ = false;
        refresh_steam();
        steam_scan_ = steam_root_.empty() ? std::vector<SteamApp>() : steam_apps(steam_root_);
        steam_pick_.assign(steam_scan_.size(), false);
        for (size_t i = 0; i < steam_scan_.size(); ++i) {
            steam_pick_[i] = find_preset_by_steam(steam_scan_[i].appid) && !lib_.find_steam(steam_scan_[i].appid);
        }
        ImGui::OpenPopup("Add from Steam");
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(std::min(em() * 46.0f, vp->WorkSize.x * 0.92f),
                                    std::min(em() * 34.0f, vp->WorkSize.y * 0.9f)),
                             ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    bool open = true;
    if (!ImGui::BeginPopupModal("Add from Steam", &open)) return;

    if (steam_root_.empty()) {
        ImGui::TextUnformatted("Steam wasn't found.");
        ui::text_wrapped_dim("Name Steam's folder (the one with steamapps in it):");
        if (ui::path_input("steam", lib_.settings.steam_root, "Steam's folder", true, "Choose Steam's folder")) {
            save_soon();
            open_add_steam_ = true;  // scan again
            ImGui::CloseCurrentPopup();
        }
    } else {
        ui::text_dim(("Installed games in " + steam_root_).c_str());
        ImGui::Checkbox("Only games vnhook was tested on", &steam_only_supported_);
        ImGui::SameLine();
        ui::help_marker("Other games may work if they use the same engines; vnhook's log says what it found.");
        ImGui::BeginChild("##apps", ImVec2(0, -ImGui::GetFrameHeightWithSpacing() - em() * 0.3f), ImGuiChildFlags_Borders);
        if (ImGui::BeginTable("##applist", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, em() * 1.6f);
            ImGui::TableSetupColumn("Game", ImGuiTableColumnFlags_WidthStretch, 3.0f);
            ImGui::TableSetupColumn("vnhook", ImGuiTableColumnFlags_WidthStretch, 1.6f);
            int shown = 0;
            for (size_t i = 0; i < steam_scan_.size(); ++i) {
                const SteamApp& app = steam_scan_[i];
                const Preset* p = find_preset_by_steam(app.appid);
                if (steam_only_supported_ && !p) continue;
                // Steam's own tools and runtimes aren't games.
                if (app.name.find("Steamworks") != std::string::npos || app.name.find("Proton") == 0 ||
                    app.name.find("Steam Linux Runtime") == 0)
                    continue;
                ++shown;
                ImGui::PushID(static_cast<int>(app.appid));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                const bool in_library = lib_.find_steam(app.appid) != nullptr;
                bool pick = steam_pick_[i];
                ImGui::BeginDisabled(in_library || !app.installed);
                if (ImGui::Checkbox("##pick", &pick)) steam_pick_[i] = pick;
                ImGui::EndDisabled();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(app.name.c_str());
                ImGui::TableNextColumn();
                if (in_library) ui::text_dim("in the library");
                else if (!app.installed) ui::text_dim("not fully installed");
                else if (p) ui::text_colored(color::kGood, p->official_english ? "tested, official English" : "tested");
                else ui::text_dim("not tested");
                ImGui::PopID();
            }
            ImGui::EndTable();
            if (shown == 0) {
                ui::text_wrapped_dim(steam_only_supported_
                                         ? "None of the tested games is installed. Untick the box above to see every game."
                                         : "No installed games found.");
            }
        }
        ImGui::EndChild();
    }

    int picked = 0;
    for (size_t i = 0; i < steam_pick_.size(); ++i) {
        if (steam_pick_[i] && (!steam_only_supported_ || find_preset_by_steam(steam_scan_[i].appid))) ++picked;
    }
    const std::string add_label = picked == 1 ? "Add 1 game" : "Add " + std::to_string(picked) + " games";
    const float bw = em() * 7.5f;
    // At the bottom, also when there is no list above them.
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::max(0.0f, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeight()));
    align_right(buttons_width(2, bw));
    if (ImGui::Button("Cancel", ImVec2(bw, 0)) || !open) ImGui::CloseCurrentPopup();
    ImGui::SameLine();
    ImGui::BeginDisabled(picked == 0);
    if (ui::colored_button(add_label.c_str(), color::kAccent, color::rgb(0x82ADFF), ImVec2(bw, 0))) {
        for (size_t i = 0; i < steam_scan_.size(); ++i) {
            if (!steam_pick_[i] || (steam_only_supported_ && !find_preset_by_steam(steam_scan_[i].appid))) continue;
            if (lib_.find_steam(steam_scan_[i].appid)) continue;
            Game g = make_steam_game(steam_scan_[i]);
            selected_ = g.id;
            lib_.games.push_back(std::move(g));
        }
        notify(picked == 1 ? "Added 1 game" : "Added " + std::to_string(picked) + " games");
        refresh_steam();
        save_soon();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::EndPopup();
}

void App::draw_add_local() {
    if (open_add_local_) {
        open_add_local_ = false;
        ImGui::OpenPopup("Add a game");
    }
    ImGui::SetNextWindowSize(ImVec2(em() * 34.0f, 0), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    bool open = true;
    if (!ImGui::BeginPopupModal("Add a game", &open)) return;
    ImGui::TextUnformatted("The game's program (its .exe):");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ui::input_text("##exe", local_path_, "/path/to/Game.exe");
    const bool ok = fs::is_file(local_path_);
    if (!local_path_.empty() && !ok) ui::text_colored(color::kWarn, "No such file.");
    ImGui::Spacing();
    const float bw = em() * 6.0f;
    align_right(buttons_width(2, bw));
    if (ImGui::Button("Cancel", ImVec2(bw, 0)) || !open) ImGui::CloseCurrentPopup();
    ImGui::SameLine();
    ImGui::BeginDisabled(!ok);
    if (ui::colored_button("Add", color::kAccent, color::rgb(0x82ADFF), ImVec2(bw, 0))) {
        add_game(make_local_game(local_path_));
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::EndPopup();
}

void App::draw_confirm_remove() {
    if (!remove_id_.empty() && !ImGui::IsPopupOpen("Remove game")) ImGui::OpenPopup("Remove game");
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("Remove game", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    const Game* g = lib_.find(remove_id_);
    if (!g) {
        remove_id_.clear();
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    ImGui::Text("Remove %s from the library?", g->title.c_str());
    ui::text_dim("Its settings here are forgotten; the game itself stays installed.");
    ImGui::Spacing();
    align_right(buttons_width(2, em() * 6));
    if (ImGui::Button("Cancel", ImVec2(em() * 6, 0))) {
        remove_id_.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    const bool playing = session_ && session_->active() && session_->game_id() == g->id;
    ImGui::BeginDisabled(playing);
    if (ui::colored_button("Remove", color::kStop, color::kStopHover, ImVec2(em() * 6, 0))) {
        if (selected_ == remove_id_) selected_.clear();
        notify("Removed " + g->title);
        lib_.remove(remove_id_);
        logs_.erase(remove_id_);
        remove_id_.clear();
        save_soon();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::EndPopup();
}

void App::draw_confirm_quit() {
    if (open_quit_) {
        open_quit_ = false;
        ImGui::OpenPopup("Quit vnhook?");
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("Quit vnhook?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    if (session_ && session_->active()) {
        const Game* g = lib_.find(session_->game_id());
        ImGui::Text("%s is running with vnhook.", g ? g->title.c_str() : "A game");
        ui::text_dim("Quitting closes the translator and vnlearn; the game keeps running.");
    }
    for (Extra e : {Extra::Libre, Extra::Learn}) {
        if (!installing(e)) continue;
        ImGui::Text("%s is being installed.", extra_name(e));
        ui::text_dim("Quitting stops it; installing it again later carries on where it stopped.");
    }
    ImGui::Spacing();
    align_right(buttons_width(2, em() * 6));
    if (ImGui::Button("Cancel", ImVec2(em() * 6, 0))) ImGui::CloseCurrentPopup();
    ImGui::SameLine();
    if (ui::colored_button("Quit", color::kStop, color::kStopHover, ImVec2(em() * 6, 0))) {
        quit_ = true;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void App::draw_toasts() {
    const double now = ImGui::GetTime();
    toasts_.erase(std::remove_if(toasts_.begin(), toasts_.end(), [&](const Toast& t) { return t.until < now; }),
                  toasts_.end());
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    float y = vp->WorkPos.y + vp->WorkSize.y - em() * 3.2f - nag_h_;
    for (size_t i = toasts_.size(); i-- > 0;) {
        const Toast& t = toasts_[i];
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x - em(), y), ImGuiCond_Always, ImVec2(1, 1));
        ImGui::SetNextWindowBgAlpha(0.96f);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, t.error ? color::rgb(0x3A1F22) : color::rgb(0x232833));
        ImGui::PushStyleColor(ImGuiCol_Border, t.error ? color::kError : color::kBorder);
        const std::string id = "##toast" + std::to_string(i);
        ImGui::Begin(id.c_str(), nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove);
        ImGui::PushTextWrapPos(em() * 26.0f);
        ImGui::TextUnformatted(t.text.c_str());
        ImGui::PopTextWrapPos();
        y -= ImGui::GetWindowHeight() + em() * 0.5f;
        ImGui::End();
        ImGui::PopStyleColor(2);
    }
}

// --- Optional parts: vnlearn and LibreTranslate ----------------------------------

namespace {

void text_wrapped_colored(ImU32 col, const std::string& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, col);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

// What each part is, for the dialog and the offers.
struct ExtraText {
    const char* intro;  // what it does, and that it is optional
    const char* size;   // the installation's size
    const char* data;   // what it downloads besides its packages
    const char* done;   // what happens once it is installed
};

const ExtraText& extra_text(Extra e) {
    static const ExtraText learn{
        "vnlearn is optional. It follows the game in your browser: each line with furigana, a dictionary and an "
        "AI tutor that explains the grammar.",
        "about 360 MB", "dictionaries",
        "vnlearn is installed. It starts with each game (or from the status bar) and stays open until the launcher "
        "quits; a game's vnlearn tab can say otherwise."};
    static const ExtraText libre{
        "LibreTranslate translates on this computer: free, private, and offline once installed, with no GPU, "
        "account or key. It is rougher than a good language model (names come out literally, short spoken lines "
        "are often wrong), but it needs nothing else.",
        "about 620 MB", "Japanese and English models",
        "LibreTranslate is installed, and games now translate with it. Settings > Translation (or a game's "
        "Translation tab) can switch back to a language model."};
    return e == Extra::Learn ? learn : libre;
}

} // namespace

PlanInput App::extras_input() {
    PlanInput in;
    in.settings = &lib_.settings;
    in.components = &comps_;
    in.data_dir = data_dir_;
    return in;
}

bool App::installed(Extra e) {
    ExtraState& x = extras_[static_cast<int>(e)];
    const double now = ImGui::GetTime();
    if (now - x.checked >= 1.0) {
        x.checked = now;
        x.installed = extra_setup(e, extras_input()).installed;
    }
    return x.installed;
}

bool App::installing(Extra e) const {
    const ExtraState& x = extras_[static_cast<int>(e)];
    return x.install && x.install->state() == PyInstall::State::Installing;
}

bool& App::requested(Extra e) {
    return e == Extra::Learn ? lib_.settings.learn_requested : lib_.settings.libre_requested;
}

void App::open_installer(Extra e) {
    ExtraState& x = extras_[static_cast<int>(e)];
    if (!x.install || !x.install->busy()) {
        refresh_components();
        x.install = std::make_unique<PyInstall>(e, lib_.settings, comps_, data_dir_);
        x.handled = false;
        x.lines.clear();
        x.seen = 0;
    }
    // The user chose it: until it is done (or they change their mind), the
    // launcher reminds them, Python being what it usually waits for.
    if (!requested(e)) {
        requested(e) = true;
        save_soon();
    }
    nag_hidden_ = false;
    dialog_extra_ = e;
    open_install_ = true;
}

void App::poll_installs() {
    for (Extra e : {Extra::Learn, Extra::Libre}) {
        ExtraState& x = extras_[static_cast<int>(e)];
        if (!x.install || x.handled || x.install->state() != PyInstall::State::Done) continue;
        x.handled = true;
        x.checked = -10;
        requested(e) = false;
        // Installed by choice: it is used from now on.
        if (e == Extra::Learn) {
            lib_.settings.learn = true;
            notify("vnlearn is installed: it starts with each game");
        } else {
            lib_.settings.engine = "libretranslate";
            notify("LibreTranslate is installed: games now translate with it");
        }
        save_soon();
    }
}

int App::nag_extra() {
    const Extra order[] = {Extra::Libre, Extra::Learn};  // translation first
    for (Extra e : order) {
        if (installing(e)) return static_cast<int>(e);
    }
    if (nag_hidden_) return -1;
    for (Extra e : order) {
        if (!requested(e) || (e == Extra::Learn && (!is_learn_dir(comps_.learn) || learn_available()))) continue;
        if (!installed(e)) return static_cast<int>(e);
    }
    return -1;
}

// A strip above the status bar: an installation's progress while the dialog
// is hidden, or, once the user chose to install a part and it isn't
// installed, a reminder of what it waits for, on every page until it is done
// or declined.
void App::draw_nag(float height) {
    const int which = nag_extra();
    if (which < 0) return;
    const Extra e = static_cast<Extra>(which);
    const std::string name = extra_name(e);
    const PyInstall* li = extras_[which].install.get();
    using S = PyInstall::State;
    const S st = li ? li->state() : S::Checking;
    const bool busy = li && st == S::Installing;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, busy ? color::rgb(0x18233A) : color::rgb(0x2E2614));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(em() * 0.75f, (height - ImGui::GetFrameHeight()) * 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::BeginChild("##nag", ImVec2(0, height), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar(2);
    ImGui::AlignTextToFramePadding();
    if (busy) {
        const std::string text = "Installing " + name + ": " + li->status() + " (step " + std::to_string(li->step()) +
                                 " of " + std::to_string(li->steps()) + ")";
        ImGui::TextUnformatted(text.c_str());
        ImGui::SameLine(0, em());
        if (ImGui::Button("Show")) {
            dialog_extra_ = e;
            open_install_ = true;
        }
    } else {
        std::string text;
        if (li && st == S::Ready && !li->python().needed)
            text = "\xE2\x9A\xA0  " + name + "'s installation isn't finished: it can carry on now.";
        else if (li && st == S::Ready)
            text = "\xE2\x9A\xA0  " + name + " can be installed now: found " + li->python().found + ".";
        else if (li && st == S::NeedPython)
            text = "\xE2\x9A\xA0  " + name + " needs Python 3.11 or newer, and none was found.";
        else if (li && (st == S::Failed || st == S::Cancelled))
            text = "\xE2\x9A\xA0  " + name + "'s installation didn't finish.";
        else
            text = "\xE2\x9A\xA0  You chose to install " + name + ": it needs Python 3.11 or newer.";
        const std::string install = "Install " + name + "...";
        const float buttons = ImGui::CalcTextSize((install + "Not nowDon't install it").c_str()).x +
                              ImGui::GetStyle().FramePadding.x * 6 + ImGui::GetStyle().ItemSpacing.x * 2;
        const float room = ImGui::GetContentRegionAvail().x - buttons - em();
        ui::text_colored(color::kWarn, ui::ellipsize(text, room).c_str());
        if (ImGui::IsItemHovered() && ImGui::CalcTextSize(text.c_str()).x > room) ImGui::SetTooltip("%s", text.c_str());
        ImGui::SameLine(ImGui::GetContentRegionMax().x - buttons);
        if (ImGui::Button(install.c_str())) open_installer(e);
        ImGui::SameLine();
        if (ImGui::Button("Not now")) nag_hidden_ = true;
        ImGui::SetItemTooltip("Hide this until the launcher starts again");
        ImGui::SameLine();
        if (ImGui::Button("Don't install it")) {
            requested(e) = false;
            save_soon();
        }
        ImGui::SetItemTooltip("%s stays optional: Settings can install it later", name.c_str());
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void App::install_offer(Extra e) {
    const std::string name = extra_name(e);
    ImGui::PushID(static_cast<int>(e));
    const ExtraState& x = extras_[static_cast<int>(e)];
    if (installing(e)) {
        ui::text_dim(("Installing " + name + ": " + x.install->status()).c_str());
        ImGui::SameLine();
        if (ImGui::Button("Show")) {
            dialog_extra_ = e;
            open_install_ = true;
        }
    } else {
        const ExtraText& t = extra_text(e);
        ui::text_wrapped_dim((name + " isn't installed. It is optional: it needs Python 3.11 or newer, and " + t.size +
                              " for its packages and " + t.data + ".")
                                 .c_str());
        if (ImGui::Button(("Install " + name + "...").c_str())) open_installer(e);
    }
    ImGui::PopID();
}

void App::draw_install_dialog() {
    // Called inside Settings when that is open (a modal opened from a modal
    // stacks on it), else at the top level: once a frame either way.
    if (install_drawn_) return;
    install_drawn_ = true;
    const Extra e = dialog_extra_;
    const std::string name = extra_name(e);
    const std::string title = "Install " + name + "###install";
    if (open_install_) {
        open_install_ = false;
        ImGui::OpenPopup(title.c_str());
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float w = std::min(em() * 40.0f, vp->WorkSize.x * 0.92f);
    ImGui::SetNextWindowSizeConstraints(ImVec2(w, 0), ImVec2(w, vp->WorkSize.y * 0.92f));
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ExtraState& x = extras_[static_cast<int>(e)];
    if (!x.install) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    using S = PyInstall::State;
    PyInstall& li = *x.install;
    const S st = li.state();
    const PythonCheck pc = li.python();
    const PySetup ls = extra_setup(e, extras_input());
    const ExtraText& text = extra_text(e);
    bool close = false;
    auto decline = [&] {
        requested(e) = false;
        save_soon();
        close = true;
    };

    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextWrapped("%s", text.intro);
    const std::string where = ls.dev ? ls.venv : fs::parent(ls.venv);
    ui::text_wrapped_dim(("Installing it puts its Python packages and " + std::string(text.data) + " in " + where +
                          ": " + text.size + ", downloaded once. Nothing is installed anywhere else.")
                             .c_str());

    ImGui::SeparatorText("Python");
    if (st == S::Checking) {
        ui::text_dim("Looking for Python...");
    } else if (pc.ok()) {
        text_wrapped_colored(color::kGood, "\xE2\x9C\x93 " + pc.found);
    } else {
        text_wrapped_colored(color::kError, "\xE2\x9C\x97 " + name + " needs Python 3.11 or newer, and none was found.");
        if (!pc.too_old.empty()) ui::text_wrapped_dim(("Found " + pc.too_old + ", which is too old.").c_str());
        ImGui::Spacing();
#if defined(__APPLE__)
        ImGui::TextWrapped("Install Python from python.org, or with Homebrew: brew install python@3.13");
#elif defined(_WIN32)
        ImGui::TextWrapped("Install Python from python.org: on the installer's first page, tick \"Add python.exe "
                           "to PATH\". Or, in a terminal: winget install Python.Python.3.13");
#else
        ImGui::TextWrapped("Install Python 3.11 or newer from your distribution, with its venv module (Debian and "
                           "Ubuntu: sudo apt install python3 python3-venv).");
#endif
        ui::text_wrapped_dim(("Or install uv (docs.astral.sh/uv), which downloads a Python for " + name +
                              " by itself. Then press Check again.")
                                 .c_str());
        ImGui::Spacing();
        if (ImGui::Button("Download Python")) sys::open_url("https://www.python.org/downloads/");
        ImGui::SameLine();
        if (ImGui::Button("Check again")) li.check(lib_.settings);
        ImGui::SameLine();
        if (ImGui::Button("Choose a Python...")) {
            std::string exe;
            const std::vector<sys::FileFilter> filters =
                sys::kWindows ? std::vector<sys::FileFilter>{{"Python", "python*.exe"}} : std::vector<sys::FileFilter>{};
            if (sys::pick_file("Choose Python 3.11 or newer", sys::home_dir(), filters, exe) == sys::Dialog::Ok) {
                lib_.settings.python = exe.find(' ') == std::string::npos ? exe : "\"" + exe + "\"";
                save_soon();
                li.check(lib_.settings);
            }
        }
    }

    if (st == S::Installing || st == S::Done || st == S::Failed || st == S::Cancelled) {
        ImGui::SeparatorText("Installing");
        if (st == S::Installing) {
            ImGui::Text("Step %d of %d: %s", li.step(), li.steps(), li.status().c_str());
            ImGui::ProgressBar(-1.0f * static_cast<float>(ImGui::GetTime()), ImVec2(-FLT_MIN, em() * 0.5f), "");
        } else if (st == S::Done) {
            text_wrapped_colored(color::kGood, std::string("\xE2\x9C\x93 ") + text.done);
        } else if (st == S::Failed) {
            text_wrapped_colored(color::kError, li.status());
        } else {
            ui::text_wrapped_dim("Cancelled. Installing again carries on where it stopped.");
        }
        x.seen = li.log()->copy_since(x.seen, x.lines);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, color::rgb(0x111318));
        ImGui::BeginChild("##installlog", ImVec2(0, em() * 9.0f), ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_HorizontalScrollbar);
        const bool at_end = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0f;
        for (const auto& l : x.lines) {
            ImGui::PushStyleColor(ImGuiCol_Text, l.error                          ? color::kError
                                                 : l.source != LogSource::Launcher ? color::kText
                                                                                   : color::kDim);
            ImGui::TextUnformatted(l.text.c_str());
            ImGui::PopStyleColor();
        }
        if (at_end) ImGui::SetScrollHereY(1.0f);
        ImGui::EndChild();
        ImGui::PopStyleColor();
        const std::string log_path = li.log_path();
        if (!log_path.empty() && ImGui::TextLink("Open the log's folder")) sys::open_folder(fs::parent(log_path));
    }
    ImGui::PopTextWrapPos();

    ImGui::Spacing();
    // "Don't install" on the left, the buttons on the right.
    const float bw = em() * 7.5f;
    const std::string dont = "Don't install " + name;
    if (st == S::Failed || st == S::Cancelled || st == S::NeedPython) {
        ImGui::AlignTextToFramePadding();
        if (ImGui::TextLink(dont.c_str())) decline();
        ImGui::SameLine();
    }
    switch (st) {
    case S::Ready:
        align_right(buttons_width(2, bw));
        if (ImGui::Button("Cancel", ImVec2(bw, 0))) decline();  // changed their mind
        ImGui::SameLine();
        if (ui::colored_button("Install", color::kAccent, color::rgb(0x82ADFF), ImVec2(bw, 0))) li.install();
        break;
    case S::Installing:
        align_right(bw * 1.3f + ImGui::GetStyle().ItemSpacing.x + bw);
        if (ImGui::Button("Stop installing", ImVec2(bw * 1.3f, 0))) li.cancel();
        ImGui::SameLine();
        if (ImGui::Button("Hide", ImVec2(bw, 0))) close = true;
        ImGui::SetItemTooltip("It carries on; the strip at the bottom shows it");
        break;
    case S::Failed:
    case S::Cancelled:
        align_right(buttons_width(2, bw));
        if (ImGui::Button("Close", ImVec2(bw, 0))) close = true;
        ImGui::SameLine();
        if (ImGui::Button("Try again", ImVec2(bw, 0))) li.install();
        break;
    case S::NeedPython:
        align_right(bw);
        if (ImGui::Button("Close", ImVec2(bw, 0))) close = true;
        ImGui::SetItemTooltip("A reminder stays at the bottom of the window");
        break;
    case S::Checking:
        align_right(bw);
        if (ImGui::Button("Cancel", ImVec2(bw, 0))) decline();
        break;
    case S::Done:
        align_right(bw);
        if (ImGui::Button("Close", ImVec2(bw, 0))) close = true;
        break;
    }
    if (close) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

} // namespace vnhook::launcher
