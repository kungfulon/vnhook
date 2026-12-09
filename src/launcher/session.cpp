#include "session.h"

#include <chrono>
#include <cstdio>
#include <ctime>

#include "../common/http.h"
#include "../common/json.h"
#include "../common/net.h"
#include "fs.h"

namespace vnhook::launcher {

const char* log_source_name(LogSource s) {
    switch (s) {
    case LogSource::Hook: return "hook";
    case LogSource::Translator: return "translator";
    case LogSource::Learn: return "vnlearn";
    default: return "launcher";
    }
}

// --- log ---------------------------------------------------------------------

namespace {
constexpr size_t kMaxLines = 20000;

std::string clock_text(int64_t t) {
    std::time_t tt = static_cast<std::time_t>(t);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &tt);
#else
    localtime_r(&tt, &tm);
#endif
    char buf[16];
    std::strftime(buf, sizeof(buf), "%H:%M:%S", &tm);
    return buf;
}

std::string stamp_now() {
    std::time_t tt = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &tt);
#else
    localtime_r(&tt, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y%m%d-%H%M%S", &tm);
    return buf;
}

bool port_open(int port) {
    std::string err;
    net::Socket s = net::connect_tcp("127.0.0.1", static_cast<uint16_t>(port), err);
    if (s == net::kInvalid) return false;
    net::close_socket(s);
    return true;
}

// "... pid 1234 ..." -> 1234
long parse_pid(const std::string& line) {
    size_t at = line.find("pid ");
    if (at == std::string::npos) return 0;
    return std::strtol(line.c_str() + at + 4, nullptr, 10);
}
} // namespace

void SessionLog::open_file(const std::string& path) {
    std::lock_guard<std::mutex> lock(mu_);
    // The log lives as long as the game's page: each session gets its own file.
    if (file_.is_open()) file_.close();
    file_.clear();
    fs::make_dirs(fs::parent(path));
    file_.open(fs::to_path(path), std::ios::app | std::ios::binary);
}

void SessionLog::add(LogSource source, const std::string& text, bool error) {
    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    std::lock_guard<std::mutex> lock(mu_);
    if (lines_.size() >= kMaxLines) {
        const size_t n = kMaxLines / 10;
        lines_.erase(lines_.begin(), lines_.begin() + static_cast<std::ptrdiff_t>(n));
        dropped_ += n;
    }
    lines_.push_back({now, source, text, error});
    if (file_) {
        file_ << clock_text(now) << " [" << log_source_name(source) << "] " << text << "\n";
        file_.flush();
    }
}

size_t SessionLog::copy_since(size_t from, std::vector<LogLine>& out) const {
    std::lock_guard<std::mutex> lock(mu_);
    const size_t total = dropped_ + lines_.size();
    size_t i = from < dropped_ ? 0 : from - dropped_;
    for (; i < lines_.size(); ++i) out.push_back(lines_[i]);
    return total;
}

size_t SessionLog::size() const {
    std::lock_guard<std::mutex> lock(mu_);
    return dropped_ + lines_.size();
}

void SessionLog::clear() {
    std::lock_guard<std::mutex> lock(mu_);
    dropped_ += lines_.size();
    lines_.clear();
}

// --- session -------------------------------------------------------------------

Session::Session(const Game& game, const Settings& settings, const Components& components, const std::string& data_dir,
                 std::shared_ptr<SessionLog> log)
    : game_(game), settings_(settings), components_(components), data_dir_(data_dir), log_(std::move(log)) {
    input_.game = &game_;
    input_.settings = &settings_;
    input_.components = &components_;
    input_.data_dir = data_dir_;
    input_.timestamp = stamp_now();
    input_.uv = sys::find_program("uv");
    if (!settings_.python.empty()) {
        input_.python = split_args(settings_.python);
    } else if (!sys::find_program("python3").empty()) {
        input_.python = {"python3"};
    } else if (!sys::find_program("python").empty()) {
        input_.python = {"python"};
    } else if (sys::kWindows && !sys::find_program("py").empty()) {
        input_.python = {"py", "-3"};
    }
    plan_ = make_plan(input_);
}

Session::~Session() {
    stop();
    if (worker_.joinable()) worker_.join();
}

bool Session::start() {
    log_->open_file(fs::join(fs::join(data_dir_, "logs"), "session-" + game_.id + "-" + input_.timestamp + ".log"));
    if (!plan_.errors.empty()) {
        for (const auto& e : plan_.errors) log(e, true);
        set_status(plan_.errors.front());
        state_ = State::Failed;
        ended_at_ = sys::unix_time();
        return false;
    }
    set_status("Starting...");
    worker_ = std::thread([this] { run(); });
    return true;
}

void Session::stop() {
    stop_ = true;
}

std::string Session::status() const {
    std::lock_guard<std::mutex> lock(mu_);
    return status_;
}

void Session::set_status(const std::string& s) {
    std::lock_guard<std::mutex> lock(mu_);
    status_ = s;
}

std::string Session::learn_url() const {
    return "http://127.0.0.1:" + std::to_string(plan_.learn_port) + "/";
}

bool Session::wait_or_stop(int ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        if (stop_) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return !stop_;
}

bool Session::run_step(const sys::Command& cmd, LogSource source) {
    log("> " + redact(sys::describe(cmd)));
    step_ = std::make_unique<sys::Process>();
    std::string err;
    auto out = log_;
    if (!step_->start(cmd, [out, source](const std::string& l) { out->add(source, l); }, err)) {
        log(err, true);
        return false;
    }
    while (!step_->wait(100)) {
        if (stop_) {
            step_->stop();
            return false;
        }
    }
    const int code = step_->exit_code();
    step_.reset();
    if (code != 0) log("exited with code " + std::to_string(code), true);
    return code == 0;
}

void Session::tell_learn() {
    // vnlearn's own settings API: select the game's tutor profile and the hook's port.
    JsonObjectWriter body;
    if (!plan_.learn_profile.empty()) body.str("game_profile", plan_.learn_profile);
    body.num("hook_port", plan_.hook_port);
    HttpRequest req;
    req.method = "PUT";
    std::string err;
    if (!parse_http_url(learn_url() + "api/settings", req.url, err)) return;
    req.headers.emplace_back("Content-Type", "application/json");
    req.body = body.text();
    req.timeout_ms = 5000;
    int status = 0;
    std::string response;
    bool ok = http_request(
        req, status, [&](const char* d, size_t n) { response.append(d, n); }, [] { return false; }, err);
    if (!ok || status != 200) {
        log("could not select vnlearn's game profile: " + (ok ? "HTTP " + std::to_string(status) : err), true);
    } else if (!plan_.learn_profile.empty()) {
        log("vnlearn's tutor profile: " + plan_.learn_profile);
    }
}

void Session::start_learn() {
    if (port_open(plan_.learn_port)) {
        log("vnlearn is already running at " + learn_url());
        tell_learn();
        if (settings_.learn_open) sys::open_url(learn_url());
        return;
    }
    if (!plan_.learn_setup.empty()) {
        log("setting up vnlearn (first run: Python packages and about 13 MB of dictionaries)");
        set_status("Setting up vnlearn...");
        for (const auto& step : plan_.learn_setup) {
            if (!run_step(step, LogSource::Learn)) {
                if (!stop_) log("vnlearn's setup failed; the game runs without it", true);
                return;
            }
        }
        if (!plan_.learn_installed_marker.empty()) {
            std::string err;
            fs::write_file_atomic(plan_.learn_installed_marker, "installed by vnhook-launcher\n", err);
        }
    }
    log("> " + sys::describe(plan_.learn_run));
    learn_ = std::make_unique<sys::Process>();
    std::string err;
    auto out = log_;
    if (!learn_->start(plan_.learn_run, [out](const std::string& l) { out->add(LogSource::Learn, l); }, err)) {
        log("vnlearn: " + err, true);
        learn_.reset();
        return;
    }
    for (int i = 0; i < 100 && learn_->running() && !stop_; ++i) {
        if (port_open(plan_.learn_port)) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    if (!learn_->running()) {
        log("vnlearn stopped right away (exit code " + std::to_string(learn_->exit_code()) + ")", true);
        learn_.reset();
        return;
    }
    learn_on_ = true;
    log("vnlearn at " + learn_url());
    tell_learn();
}

void Session::run() {
    log("Starting " + game_.title + " with the " + std::to_string(plan_.bits) + "-bit hook from " + plan_.hook_dir);
    for (const auto& n : plan_.notes) log(n);

    std::string err;
    if (!plan_.hook_settings_path.empty() &&
        !fs::write_file_atomic(plan_.hook_settings_path, plan_.hook_settings, err)) {
        log(err, true);
        set_status("Could not write the hook's settings");
        state_ = State::Failed;
        ended_at_ = sys::unix_time();
        return;
    }

    if (!plan_.steam_url.empty()) {
        log("Steam starts the game (" + plan_.steam_url + ")");
        set_status("Waiting for Steam to start the game...");
        if (!sys::open_url(plan_.steam_url)) log("could not open " + plan_.steam_url + ": is Steam installed?", true);
    } else if (plan_.start_game) {
        log("> " + sys::describe(plan_.game));
        set_status("Starting the game...");
        if (!sys::spawn_detached(plan_.game, err)) {
            log(err, true);
            set_status("Could not start the game");
            state_ = State::Failed;
            ended_at_ = sys::unix_time();
            return;
        }
    } else {
        set_status("Starting the game...");
    }

    // The injector: reports the game's pid, injects, then stays until the game exits.
    auto start_injector = [&](const sys::Command& cmd) -> bool {
        log("> " + sys::describe(cmd));
        inject_ = std::make_unique<sys::Process>();
        auto out = log_;
        auto* injected = &injected_;
        auto* pid = &game_pid_;
        std::string e;
        if (!inject_->start(cmd,
                            [out, injected, pid](const std::string& l) {
                                out->add(LogSource::Hook, l);
                                if (long p = parse_pid(l)) *pid = p;
                                if (l.compare(0, 9, "injected ") == 0 || l.find("already loaded") != std::string::npos)
                                    *injected = true;
                            },
                            e)) {
            log(e, true);
            return false;
        }
        return true;
    };
    auto fail = [&](const std::string& why) {
        log(why, true);
        set_status(why);
        if (inject_) inject_->stop();
        state_ = State::Failed;
        ended_at_ = sys::unix_time();
    };

    if (!start_injector(plan_.inject)) return fail("Could not start vnhook-inject");
    // Steam may update the game first; a game started directly shows up quickly.
    const int timeout_s = plan_.steam_url.empty() ? 120 : 600;
    bool retried = false;
    const auto started = std::chrono::steady_clock::now();
    while (!injected_) {
        if (stop_) {
            inject_->stop();
            log("Cancelled");
            set_status("Cancelled");
            state_ = State::Ended;
            ended_at_ = sys::unix_time();
            return;
        }
        if (!inject_->running()) {
            inject_->wait(1000);
            if (injected_) break;
            const int code = inject_->exit_code();
            if (code == 3 && !retried && game_pid_ > 0) {
                // The game has the other bitness: the other build's injector takes over.
                retried = true;
                const int other = plan_.bits == 64 ? 32 : 64;
                if (!is_hook_dir(components_.hook(other), other))
                    return fail(std::string("The game is ") + std::to_string(other) + "-bit, and the " +
                                std::to_string(other) + "-bit hook wasn't found");
                plan_.bits = other;
                if (!start_injector(inject_command_for_pid(input_, plan_, other, game_pid_)))
                    return fail("Could not start vnhook-inject");
                continue;
            }
            return fail("vnhook-inject failed (exit code " + std::to_string(code) + "); see the log");
        }
        if (std::chrono::steady_clock::now() - started > std::chrono::seconds(timeout_s))
            return fail("The game didn't start within " + std::to_string(timeout_s / 60) + " minutes");
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    playing_since_ = sys::unix_time();
    state_ = State::Running;
    set_status("Playing");

    if (plan_.translator) {
        log("> " + redact(sys::describe(plan_.translate)));
        translate_ = std::make_unique<sys::Process>();
        auto out = log_;
        if (translate_->start(plan_.translate, [out](const std::string& l) { out->add(LogSource::Translator, l); },
                              err)) {
            translator_on_ = true;
        } else {
            log("translator: " + err, true);
            translate_.reset();
        }
    }
    if (plan_.learn) start_learn();
    set_status("Playing");

    bool game_closed = false;
    while (!stop_) {
        if (!inject_->running()) {
            game_closed = true;
            break;
        }
        if (translate_ && translator_on_ && !translate_->running()) {
            translator_on_ = false;
            log("the translator stopped (exit code " + std::to_string(translate_->exit_code()) + ")", true);
        }
        if (learn_ && learn_on_ && !learn_->running()) {
            learn_on_ = false;
            log("vnlearn stopped (exit code " + std::to_string(learn_->exit_code()) + ")", true);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }

    if (translate_) translate_->stop();
    if (learn_) learn_->stop();
    if (!game_closed) inject_->stop();
    translator_on_ = false;
    learn_on_ = false;
    log(game_closed ? "The game closed" : "Stopped: the translator and vnlearn are closed, the game keeps running");
    set_status(game_closed ? "The game closed" : "Stopped");
    ended_at_ = sys::unix_time();
    state_ = State::Ended;
}

} // namespace vnhook::launcher
