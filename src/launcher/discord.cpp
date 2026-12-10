#include "discord.h"

#include <chrono>
#include <cstdlib>

#include "../common/json.h"
#include "fs.h"
#include "system.h"

namespace vnhook::launcher {

namespace {

using Clock = std::chrono::steady_clock;

// At most `max` characters (Discord's limit is in characters, not bytes).
std::string clip(const std::string& s, size_t max) {
    size_t chars = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        if ((static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) continue;
        if (chars++ == max) return s.substr(0, i);
    }
    return s;
}

void put_u32(std::string& out, uint32_t v) {
    for (int i = 0; i < 4; ++i) out += static_cast<char>((v >> (8 * i)) & 0xFF);
}

uint32_t get_u32(const std::string& s, size_t at) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(static_cast<unsigned char>(s[at + i])) << (8 * i);
    return v;
}

// A Close frame's or an ERROR event's message.
std::string error_message(const Json& j) {
    const Json* data = j.get("data");
    const Json& src = data && data->kind == Json::Object ? *data : j;
    std::string m = src.get_string("message");
    const int code = static_cast<int>(src.get_number("code", 0));
    if (m.empty()) m = "Discord closed the connection";
    if (code) m += " (" + std::to_string(code) + ")";
    return m;
}

std::vector<std::string> ipc_base_dirs() {
    std::vector<std::string> dirs;
    for (const char* var : {"XDG_RUNTIME_DIR", "TMPDIR", "TMP", "TEMP"}) {
        if (const char* v = std::getenv(var); v && *v) dirs.emplace_back(v);
    }
    dirs.emplace_back("/tmp");
    return dirs;
}

} // namespace

// --- protocol -------------------------------------------------------------------------

std::string discord_frame(DiscordOp op, const std::string& json) {
    std::string out;
    out.reserve(8 + json.size());
    put_u32(out, static_cast<uint32_t>(op));
    put_u32(out, static_cast<uint32_t>(json.size()));
    return out + json;
}

bool DiscordFrameReader::next(DiscordOp& op, std::string& json) {
    if (bad_ || buf_.size() < 8) return false;
    const uint32_t code = get_u32(buf_, 0), len = get_u32(buf_, 4);
    if (code > static_cast<uint32_t>(DiscordOp::Pong) || len > (1u << 20)) {
        bad_ = true;
        return false;
    }
    if (buf_.size() < 8 + static_cast<size_t>(len)) return false;
    op = static_cast<DiscordOp>(code);
    json = buf_.substr(8, len);
    buf_.erase(0, 8 + static_cast<size_t>(len));
    return true;
}

std::string discord_handshake_json(const std::string& client_id) {
    Json o = Json::make_object();
    o.set("v", Json::make_number(1));
    o.set("client_id", Json::make_string(client_id));
    return json_serialize(o);
}

std::string discord_set_activity_json(long pid, const DiscordActivity* a, const std::string& nonce) {
    Json args = Json::make_object();
    args.set("pid", Json::make_number(static_cast<double>(pid)));
    if (a) {
        Json act = Json::make_object();
        act.set("type", Json::make_number(0));  // Playing
        // Discord shows this name in place of the application's.
        if (!a->name.empty()) act.set("name", Json::make_string(clip(a->name, 128)));
        if (!a->details.empty()) act.set("details", Json::make_string(clip(a->details, 128)));
        if (!a->state.empty()) act.set("state", Json::make_string(clip(a->state, 128)));
        if (a->start > 0) {
            Json ts = Json::make_object();
            ts.set("start", Json::make_number(static_cast<double>(a->start) * 1000.0));
            act.set("timestamps", ts);
        }
        if (!a->large_image.empty()) {
            Json assets = Json::make_object();
            assets.set("large_image", Json::make_string(a->large_image));
            if (!a->large_text.empty()) assets.set("large_text", Json::make_string(clip(a->large_text, 128)));
            act.set("assets", assets);
        }
        act.set("instance", Json::make_bool(false));
        args.set("activity", act);
    }
    Json o = Json::make_object();
    o.set("cmd", Json::make_string("SET_ACTIVITY"));
    o.set("args", args);
    o.set("nonce", Json::make_string(nonce));
    return json_serialize(o);
}

std::vector<std::string> discord_ipc_paths(bool windows, const std::vector<std::string>& base_dirs) {
    std::vector<std::string> out;
    if (windows) {
        for (int i = 0; i < 10; ++i) out.push_back("\\\\.\\pipe\\discord-ipc-" + std::to_string(i));
        return out;
    }
    std::vector<std::string> bases;
    for (std::string b : base_dirs) {
        while (b.size() > 1 && b.back() == '/') b.pop_back();
        if (b.empty()) continue;
        bool seen = false;
        for (const auto& x : bases) seen |= x == b;
        if (!seen) bases.push_back(b);
    }
    // The Discord app, then its Flatpak and Snap packages, and Vesktop's Flatpak.
    const char* subdirs[] = {"", "app/com.discordapp.Discord/", "snap.discord/", ".flatpak/dev.vencord.Vesktop/xdg-run/"};
    for (int i = 0; i < 10; ++i) {
        for (const auto& b : bases) {
            for (const char* sub : subdirs) out.push_back(b + "/" + sub + "discord-ipc-" + std::to_string(i));
        }
    }
    return out;
}

std::string discord_client_id(const Settings& s) {
    return s.discord_client_id.empty() ? std::string(kDiscordClientId) : s.discord_client_id;
}

bool discord_enabled(const Game& g, const Settings& s) {
    if (!s.discord) return false;
    if (g.discord != Toggle::Auto) return g.discord == Toggle::On;
    return g.source != Source::Steam;
}

std::string steam_cover_url(uint32_t appid) {
    return "https://cdn.cloudflare.steamstatic.com/steam/apps/" + std::to_string(appid) + "/library_600x900.jpg";
}

DiscordActivity discord_activity(const Game& g, int64_t since) {
    DiscordActivity a;
    a.name = g.title.empty() ? fs::file_name(g.exe) : g.title;
    a.start = since;
    if (!g.discord_image.empty()) a.large_image = g.discord_image;
    else if (g.steam_app) a.large_image = steam_cover_url(g.steam_app);
    if (!a.large_image.empty()) a.large_text = a.name;
    return a;
}

const char* discord_state_name(DiscordPresence::State s) {
    switch (s) {
    case DiscordPresence::State::Off: return "off";
    case DiscordPresence::State::Waiting: return "waiting for Discord";
    case DiscordPresence::State::Connected: return "shown";
    case DiscordPresence::State::Failed: return "failed";
    }
    return "";
}

// --- the connection -------------------------------------------------------------------

DiscordPresence::~DiscordPresence() {
    {
        std::lock_guard<std::mutex> l(mu_);
        quit_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void DiscordPresence::set(const std::string& client_id, const DiscordActivity& activity) {
    {
        std::lock_guard<std::mutex> l(mu_);
        if (want_ && client_id_ == client_id && activity_ == activity) return;
        want_ = true;
        client_id_ = client_id;
        activity_ = activity;
        ++version_;
        if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
    }
    cv_.notify_all();
}

void DiscordPresence::clear() {
    {
        std::lock_guard<std::mutex> l(mu_);
        if (!want_) return;
        want_ = false;
        ++version_;
    }
    cv_.notify_all();
}

std::string DiscordPresence::error() const {
    std::lock_guard<std::mutex> l(mu_);
    return error_;
}

void DiscordPresence::set_error(const std::string& e) {
    std::lock_guard<std::mutex> l(mu_);
    error_ = e;
}

void DiscordPresence::run() {
    sys::LocalPipe pipe;
    DiscordFrameReader reader;
    bool connected = false;
    std::string conn_id;
    uint64_t seen = 0, shown = 0;  // the last version looked at, and the one Discord has
    unsigned nonce = 0;
    Clock::time_point next_try{};

    auto disconnect = [&] {
        pipe.close();
        reader = DiscordFrameReader();
        connected = false;
    };
    // Handles what Discord sent; false if it closed the connection.
    auto drain = [&](bool* ready, std::string* refused) {
        DiscordOp op;
        std::string text;
        while (reader.next(op, text)) {
            Json j;
            const bool parsed = json_parse(text, j);
            if (op == DiscordOp::Ping) {
                pipe.write_all(discord_frame(DiscordOp::Pong, text));
            } else if (op == DiscordOp::Close) {
                if (refused) *refused = parsed ? error_message(j) : "Discord closed the connection";
                return false;
            } else if (op == DiscordOp::Frame && parsed) {
                const std::string evt = j.get_string("evt");
                if (evt == "READY" && ready) *ready = true;
                else if (evt == "ERROR") set_error("Discord: " + error_message(j));
            }
        }
        return !reader.bad() && pipe.is_open();
    };
    // 1: connected; 0: Discord isn't running or didn't answer; -1: it refused.
    auto connect = [&](const std::string& id, std::string& err) {
        bool found = false;
        for (const auto& path : discord_ipc_paths(sys::kWindows, ipc_base_dirs())) {
            if ((found = pipe.connect(path))) break;
        }
        if (!found || !pipe.write_all(discord_frame(DiscordOp::Handshake, discord_handshake_json(id)))) return 0;
        const auto deadline = Clock::now() + std::chrono::seconds(5);
        char buf[4096];
        while (Clock::now() < deadline) {
            const int n = pipe.read(buf, sizeof(buf), 200);
            if (n < 0) return 0;
            reader.feed(buf, static_cast<size_t>(n));
            bool ready = false;
            std::string refused;
            if (!drain(&ready, &refused)) {
                err = refused;
                return refused.empty() ? 0 : -1;
            }
            if (ready) return 1;
        }
        return 0;
    };

    for (;;) {
        bool want;
        std::string id;
        DiscordActivity act;
        uint64_t ver;
        {
            std::unique_lock<std::mutex> l(mu_);
            cv_.wait_for(l, std::chrono::milliseconds(connected ? 250 : 1000),
                         [&] { return quit_ || version_ != seen; });
            if (quit_) break;
            want = want_;
            id = client_id_;
            act = activity_;
            ver = seen = version_;
        }
        if (!want) {
            // Closing the connection takes the presence off the profile.
            if (connected) disconnect();
            next_try = {};
            state_ = State::Off;
            continue;
        }
        if (connected && id != conn_id) disconnect();
        if (!connected) {
            if (Clock::now() < next_try) continue;
            std::string err;
            const int r = connect(id, err);
            if (r <= 0) {
                disconnect();
                // Discord starting later is noticed within seconds; a refusal
                // (a wrong application id) isn't retried as eagerly.
                next_try = Clock::now() + std::chrono::seconds(r < 0 ? 60 : 5);
                if (r < 0) set_error("Discord refused: " + err);
                state_ = r < 0 ? State::Failed : State::Waiting;
                continue;
            }
            connected = true;
            conn_id = id;
            shown = 0;
            set_error("");
            state_ = State::Connected;
        }
        if (shown != ver) {
            if (!pipe.write_all(discord_frame(DiscordOp::Frame,
                                              discord_set_activity_json(sys::current_pid(), &act,
                                                                        std::to_string(++nonce))))) {
                disconnect();
                state_ = State::Waiting;
                continue;
            }
            shown = ver;
        }
        char buf[4096];
        int n;
        while ((n = pipe.read(buf, sizeof(buf), 0)) > 0) reader.feed(buf, static_cast<size_t>(n));
        std::string refused;
        if (n < 0 || !drain(nullptr, &refused)) {
            disconnect();
            if (!refused.empty()) set_error("Discord: " + refused);
            next_try = Clock::now() + std::chrono::seconds(2);
            state_ = State::Waiting;
        }
    }
    disconnect();
}

} // namespace vnhook::launcher
