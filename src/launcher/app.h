// The launcher's window: a game library on the left, the selected game's page
// (Play, and its profile in tabs) on the right. Platform-neutral: main_win32.cpp
// and main_glfw.cpp own the window and renderer and call frame() every frame.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "components.h"
#include "discord.h"
#include "images.h"
#include "library.h"
#include "py_install.h"
#include "session.h"
#include "steam.h"

namespace vnhook::launcher {

struct AppOptions {
    std::string data_dir;  // "" for the default (--data DIR)
    std::string play;      // a game id to start right away (--play ID)
};

// The launcher's command line, without the program name.
AppOptions parse_app_options(const std::vector<std::string>& args);

class App {
public:
    explicit App(AppOptions options);
    ~App();

    void frame();
    // The window's close button: true to close now, false while asking first
    // (a game is being played, or vnlearn or LibreTranslate is being installed).
    bool request_close();
    bool should_quit() const { return quit_; }
    // Before the renderer goes away.
    void shutdown();

private:
    // Library and settings.
    void load();
    void save_soon() { save_due_ = ImGui::GetTime() + 0.6; }
    void save_now();
    void refresh_components();
    void refresh_steam();
    std::string art_path(const Game& g, int which);  // 0 cover, 1 hero, 2 logo
    Game make_steam_game(const SteamApp& app) const;
    Game make_local_game(const std::string& exe) const;
    void add_game(Game g);
    void notify(const std::string& text, bool error = false);

    // vnlearn, which runs for as long as the launcher does once something
    // starts it (a game, the launcher opening, or the user).
    void start_learn(bool open_page, bool quiet = false);
    void sync_learn();       // moves to the server Settings name, when that changed
    bool learn_available();  // installed, or a server run elsewhere is set
    void learn_controls(const char* id);  // its state, with Start / Open / Stop

    // Sessions.
    void play(const std::string& id);
    void stop_playing();
    void poll_session();
    std::shared_ptr<SessionLog> log_for(const std::string& id);
    void poll_discord();  // shows the playing game on Discord, or nothing

    // vnlearn and LibreTranslate, which are optional: installed only when the
    // user chooses to.
    PlanInput extras_input();
    bool installed(Extra e);  // checked once a second
    bool installing(Extra e) const;
    bool& requested(Extra e);  // the user chose to install it and it isn't done yet
    void open_installer(Extra e);  // the user chose to install it
    void poll_installs();
    int nag_extra();  // the part the reminder strip is about, or -1
    void draw_nag(float height);
    void draw_install_dialog();
    void install_offer(Extra e);  // "isn't installed" and an Install button

    // Views.
    void draw_sidebar(float width, float height);
    void draw_home();
    void draw_game(Game& g);
    void draw_hero(Game& g, float height);
    void draw_actions(Game& g);
    void draw_tab_game(Game& g);
    void draw_tab_overlay(Game& g);
    void draw_tab_translation(Game& g);
    void draw_tab_learn(Game& g);
    void draw_tab_log(Game& g);
    void draw_status_bar(float height);
    void draw_settings();
    void draw_add_steam();
    void draw_add_local();
    void draw_confirm_remove();
    void draw_confirm_quit();
    void draw_toasts();
    void draw_cover(const Game& g, const ImVec2& size, float rounding);
    void add_local_game_dialog();

    AppOptions options_;
    std::string data_dir_, library_path_, program_dir_;
    Library lib_;
    Components comps_;
    std::string steam_root_;
    std::map<std::string, SteamArt> steam_art_;  // by game id
    ImageCache images_;

    std::string selected_;  // game id; "" shows the library's home
    std::string search_;
    double save_due_ = 0;
    bool quit_ = false;

    std::shared_ptr<LearnServer> learn_;
    std::unique_ptr<Session> session_;
    DiscordPresence discord_;
    bool session_accounted_ = true;  // its play time is in the library
    std::map<std::string, std::shared_ptr<SessionLog>> logs_;
    bool select_log_tab_ = false;
    // Why the selected game can't be played, checked once a second.
    double plan_checked_ = -10;
    std::string plan_game_;
    std::vector<std::string> plan_errors_;

    // Dialogs.
    bool open_settings_ = false, open_add_steam_ = false, open_add_local_ = false, open_quit_ = false;
    std::string remove_id_;
    std::vector<SteamApp> steam_scan_;
    std::vector<bool> steam_pick_;
    bool steam_only_supported_ = true;
    std::string local_path_;

    // Installing vnlearn and LibreTranslate (by Extra).
    struct ExtraState {
        bool installed = false;
        double checked = -10;
        std::unique_ptr<PyInstall> install;
        bool handled = true;  // its end was taken into the settings
        std::vector<LogLine> lines;  // its log, as the dialog shows it
        size_t seen = 0;
    };
    ExtraState extras_[kExtras];
    Extra dialog_extra_ = Extra::Learn;  // the one the install dialog shows
    bool open_install_ = false;
    bool install_drawn_ = false;  // this frame (inside Settings or not)
    bool nag_hidden_ = false;     // "Not now", for this run
    float nag_h_ = 0.0f;          // the reminder strip's height this frame: notices sit above it

    // Translation server check (Settings and the Translation tab).
    struct ServerCheck;
    std::shared_ptr<ServerCheck> check_;

    struct Toast {
        std::string text;
        bool error;
        double until;
    };
    std::vector<Toast> toasts_;

    // The game page's log view.
    std::vector<LogLine> log_lines_;
    size_t log_seen_ = 0;
    std::string log_game_;
    bool log_follow_ = true;
    std::string log_search_;          // the search box
    std::string log_matches_for_;     // what log_matches_ holds the matches of, lower-case
    std::vector<size_t> log_matches_; // the lines of log_lines_ that contain it, by index
    size_t log_searched_ = 0;         // how many of log_lines_ have been searched
};

} // namespace vnhook::launcher
