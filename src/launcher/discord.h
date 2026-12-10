// Discord Rich Presence: "Playing <game>" on the user's Discord profile, with
// how long they've been at it, for games that don't report it themselves
// (games not on Steam, and any game under Wine, which Discord can't see).
//
// The launcher talks to the Discord app running on this computer through its
// local IPC socket (discord-ipc-N): frames of a little-endian opcode and
// length followed by JSON. A handshake names the Discord application whose
// art the presence uses; SET_ACTIVITY then sets or clears it. The activity
// carries its own name, so one application shows every game by its title.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "library.h"

namespace vnhook::launcher {

// What the profile shows.
struct DiscordActivity {
    std::string name;         // "Playing <name>": the game's title; "" for the Discord application's name
    std::string details;      // a line under it, or ""
    std::string state;        // and another, or ""
    int64_t start = 0;        // Unix time the game started (elapsed time), 0 for none
    std::string large_image;  // an https:// URL, or an asset key of the Discord application
    std::string large_text;   // the image's tooltip

    bool operator==(const DiscordActivity& o) const {
        return name == o.name && details == o.details && state == o.state && start == o.start && large_image == o.large_image &&
               large_text == o.large_text;
    }
    bool operator!=(const DiscordActivity& o) const { return !(*this == o); }
};

// --- the protocol (portable, tested) ----------------------------------------------

enum class DiscordOp : uint32_t { Handshake = 0, Frame = 1, Close = 2, Ping = 3, Pong = 4 };

std::string discord_frame(DiscordOp op, const std::string& json);

// Reassembles frames from the bytes read.
class DiscordFrameReader {
public:
    void feed(const char* data, size_t len) { buf_.append(data, len); }
    // The next whole frame; false if none yet, or if the stream is damaged (bad()).
    bool next(DiscordOp& op, std::string& json);
    bool bad() const { return bad_; }

private:
    std::string buf_;
    bool bad_ = false;
};

std::string discord_handshake_json(const std::string& client_id);
// SET_ACTIVITY for `pid`; `activity` null clears it.
std::string discord_set_activity_json(long pid, const DiscordActivity* activity, const std::string& nonce);

// Where the Discord app listens, in the order to try: discord-ipc-0..9 under
// \\.\pipe\ on Windows; elsewhere under $XDG_RUNTIME_DIR, $TMPDIR, $TMP,
// $TEMP or /tmp, and their Flatpak and Snap subfolders.
std::vector<std::string> discord_ipc_paths(bool windows, const std::vector<std::string>& base_dirs);

// The Discord application vnhook's presence uses (its name is replaced by the
// game's title). Settings can name another (discord_client_id).
constexpr const char* kDiscordClientId = "";
std::string discord_client_id(const Settings& s);

// The game's effective choice: its own, else on for games not on Steam.
bool discord_enabled(const Game& g, const Settings& s);
// The game as its profile shows it, started at `since` (Unix time).
DiscordActivity discord_activity(const Game& g, int64_t since);
// Steam's cover art for an app, which Discord can show.
std::string steam_cover_url(uint32_t appid);

// --- the connection ----------------------------------------------------------------

// Keeps the presence the launcher wants on Discord, on its own thread:
// connects when there is something to show, reconnects when Discord starts
// later or restarts, and clears it (by disconnecting) when there isn't.
// Safe to use from any thread.
class DiscordPresence {
public:
    enum class State {
        Off,        // nothing to show
        Waiting,    // something to show, and Discord isn't running (or not reachable)
        Connected,  // shown
        Failed,     // Discord refused (an unknown application id, say): see error()
    };

    DiscordPresence() = default;
    ~DiscordPresence();  // clears it

    // Shows `activity` with the Discord application `client_id`. Cheap when
    // nothing changed, so it can be called every frame.
    void set(const std::string& client_id, const DiscordActivity& activity);
    void clear();

    State state() const { return state_.load(); }
    std::string error() const;

private:
    void run();
    void set_error(const std::string& e);

    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::thread thread_;
    bool quit_ = false;
    bool want_ = false;
    std::string client_id_;
    DiscordActivity activity_;
    uint64_t version_ = 0;  // bumped by each change
    std::string error_;
    std::atomic<State> state_{State::Off};
};

const char* discord_state_name(DiscordPresence::State s);

} // namespace vnhook::launcher
