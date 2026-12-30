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
    case LogSource::Libre: return "LibreTranslate";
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

// vnlearn's settings, from its API at `url`; false when it isn't vnlearn that answers.
bool learn_settings(const std::string& url, Json& out, std::string& err) {
    HttpRequest req;
    req.method = "GET";
    if (!parse_http_url(url + "api/settings", req.url, err)) return false;
    req.timeout_ms = 5000;
    int status = 0;
    std::string body;
    if (!http_request(req, status, [&](const char* d, size_t n) { body.append(d, n); }, nullptr, err)) return false;
    if (status == 200 && json_parse(body, out) && out.get("hook_port") && out.get("game_profile")) return true;
    err = status == 200 ? "what answers there isn't vnlearn" : "HTTP " + std::to_string(status);
    return false;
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
                 std::shared_ptr<SessionLog> log, std::shared_ptr<LearnServer> learn)
    : game_(game), settings_(settings), components_(components), data_dir_(data_dir), log_(std::move(log)),
      learn_(std::move(learn)) {
    input_.game = &game_;
    input_.settings = &settings_;
    input_.components = &components_;
    input_.data_dir = data_dir_;
    input_.timestamp = stamp_now();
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

bool Session::wait_or_stop(int ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        if (stop_) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return !stop_;
}

// The hook's lines in vnhook.log, into the Log tab. Another game playing
// with the same hook at the same time would show up here too.
void Session::follow_hook_log() {
    for (const auto& raw : hook_log_.read()) {
        const HookLogLine l = parse_hook_log_line(raw);
        log_->add(LogSource::Hook, l.text, l.error);
    }
}

void Session::start_learn() {
    if (!learn_) return;
    learn_->set_mirror(log_);
    // The page opens once per launcher run: after that it is likely open already.
    const bool open = settings_.learn_open && !learn_->page_opened();
    if (learn_->running()) {
        log("vnlearn is running at " + learn_->url() + "; it stays open when the game closes");
        if (open) learn_->open_page();
    } else if (!plan_.learn_url.empty()) {
        learn_->connect(plan_.learn_url, open);
        if (!learn_->wait_ready(25000, &stop_)) return;
    } else {
        learn_->start(plan_.learn_run, plan_.learn_port, open);
        if (!learn_->wait_ready(25000, &stop_)) return;
        log("vnlearn stays open when the game closes, until the launcher quits");
    }
    learn_->select_game(plan_.learn_profile, plan_.hook_host, plan_.hook_port);
}

void Session::start_libre() {
    const std::string url = "http://127.0.0.1:" + std::to_string(plan_.libre_port);
    if (port_open(plan_.libre_port)) {
        // Another session's, or one started by hand: the translator checks it translates Japanese.
        log("LibreTranslate is already running at " + url);
        return;
    }
    std::string err;
    if (!fs::write_file_atomic(plan_.libre_script, libre_serve_script(), err)) {
        log("LibreTranslate: " + err, true);
        return;
    }
    log("> " + sys::describe(plan_.libre_run));
    libre_ = std::make_unique<sys::Process>();
    auto out = log_;
    if (!libre_->start(plan_.libre_run, [out](const std::string& l) { out->add(LogSource::Libre, l); }, err)) {
        log("LibreTranslate: " + err, true);
        libre_.reset();
        return;
    }
    // It takes a few seconds to load its models; the translator waits for it.
    libre_on_ = true;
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

    hook_log_.start(fs::join(plan_.hook_dir, "vnhook.log"));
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
                hook_log_.start(fs::join(components_.hook(other), "vnhook.log"));
                if (!start_injector(inject_command_for_pid(input_, plan_, other, game_pid_)))
                    return fail("Could not start vnhook-inject");
                continue;
            }
            return fail("vnhook-inject failed (exit code " + std::to_string(code) + "); see the log");
        }
        if (std::chrono::steady_clock::now() - started > std::chrono::seconds(timeout_s))
            return fail("The game didn't start within " + std::to_string(timeout_s / 60) + " minutes");
        follow_hook_log();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    playing_since_ = sys::unix_time();
    state_ = State::Running;
    set_status("Playing");

    if (plan_.libre) start_libre();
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
        if (libre_ && libre_on_ && !libre_->running()) {
            libre_on_ = false;
            log("LibreTranslate stopped (exit code " + std::to_string(libre_->exit_code()) + ")", true);
        }
        follow_hook_log();
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    follow_hook_log();

    if (translate_) translate_->stop();
    if (libre_) libre_->stop();
    if (!game_closed) inject_->stop();
    if (learn_) learn_->set_mirror(nullptr);
    translator_on_ = false;
    libre_on_ = false;
    log(game_closed ? "The game closed"
                    : std::string("Stopped: the translator") + (plan_.libre ? " and LibreTranslate are" : " is") +
                          " closed, the game keeps running");
    set_status(game_closed ? "The game closed" : "Stopped");
    ended_at_ = sys::unix_time();
    state_ = State::Ended;
}

// --- vnlearn --------------------------------------------------------------------

std::string hook_address_for(const std::string& follows, const std::string& listens, const std::string& own) {
    if (net::is_loopback(listens) || !net::is_loopback(follows)) return std::string();
    return listens == "0.0.0.0" ? own : listens;
}

// Connecting to a computer that is off can take the system 20 seconds, so
// nothing waits for the thread: it shares this with whoever asked.
struct LearnServer::Probe {
    std::string url;
    std::atomic<bool> done{false};
    bool ok = false;  // this and err: once done
    std::string err;

    static std::shared_ptr<Probe> start(const std::string& url) {
        auto p = std::make_shared<Probe>();
        p->url = url;
        std::thread([p] {
            Json settings;
            p->ok = learn_settings(p->url, settings, p->err);
            p->done = true;
        }).detach();
        return p;
    }
};

LearnServer::LearnServer(std::string data_dir) : data_dir_(std::move(data_dir)) {}

LearnServer::~LearnServer() {
    stop();
}

std::string LearnServer::remote_url() const {
    std::lock_guard<std::mutex> lock(url_mu_);
    return remote_;
}

std::string LearnServer::url() const {
    const std::string remote = remote_url();
    if (!remote.empty()) return remote;
    return "http://127.0.0.1:" + std::to_string(port_.load()) + "/";
}

void LearnServer::add(LogSource source, const std::string& text, bool error) {
    std::shared_ptr<SessionLog> mirror;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!log_open_) {
            log_open_ = true;
            log_.open_file(fs::join(fs::join(data_dir_, "logs"), "vnlearn-" + stamp_now() + ".log"));
        }
        mirror = mirror_;
    }
    log_.add(source, text, error);
    if (mirror) mirror->add(source, text, error);
}

void LearnServer::set_mirror(std::shared_ptr<SessionLog> log) {
    std::lock_guard<std::mutex> lock(mu_);
    mirror_ = std::move(log);
}

void LearnServer::open_page() {
    page_opened_ = true;
    sys::open_url(url());
}

void LearnServer::start(const sys::Command& run, int port, bool open_page) {
    begin(run, port, std::string(), open_page);
}

void LearnServer::connect(const std::string& url, bool open_page) {
    begin({}, port_.load(), url, open_page);
}

void LearnServer::begin(const sys::Command& run, int port, const std::string& remote, bool open_page) {
    std::lock_guard<std::mutex> lock(mu_);
    const State st = state_.load();
    if (st == State::Starting) {
        if (open_page) open_when_ready_ = true;
        return;
    }
    if (st == State::Running || st == State::External) {
        if (open_page) {
            page_opened_ = true;
            sys::open_url(url());
        }
        return;
    }
    if (starter_.joinable()) starter_.join();  // a start that finished (failed, or ended since)
    proc_.reset();
    state_ = State::Starting;
    port_ = port;
    {
        std::lock_guard<std::mutex> url_lock(url_mu_);
        remote_ = remote;
    }
    open_when_ready_ = open_page;
    cancel_ = false;
    starter_ = std::thread([this, run] { run_start(run); });
}

bool LearnServer::reach_remote(const std::string& url) {
    const auto probe = Probe::start(url);
    for (int i = 0; i < 200 && !probe->done && !cancel_; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    if (cancel_) return false;
    if (probe->done && probe->ok) {
        add(LogSource::Launcher, "Using the vnlearn at " + url);
        return true;
    }
    add(LogSource::Launcher,
        "can't use the vnlearn at " + url + ": " + (probe->done ? probe->err : "no answer within 10 seconds"), true);
    return false;
}

void LearnServer::run_start(sys::Command run) {
    const int port = port_.load();
    const std::string remote = remote_url();
    if (!remote.empty()) {
        const bool ok = reach_remote(remote);
        if (cancel_) return;  // stop() takes it from here
        state_ = ok ? State::External : State::Failed;
        if (!ok) return;
    } else if (port_open(port)) {
        add(LogSource::Launcher, "vnlearn is already running at " + url() + " (started elsewhere)");
        state_ = State::External;
    } else {
        add(LogSource::Launcher, "> " + sys::describe(run));
        auto proc = std::make_unique<sys::Process>();
        std::string err;
        if (!proc->start(run, [this](const std::string& l) { add(LogSource::Learn, l); }, err)) {
            add(LogSource::Launcher, "vnlearn: " + err, true);
            state_ = State::Failed;
            return;
        }
        sys::Process* p = proc.get();
        {
            std::lock_guard<std::mutex> lock(mu_);
            proc_ = std::move(proc);
        }
        bool up = false;
        for (int i = 0; i < 125 && p->running() && !cancel_; ++i) {
            if ((up = port_open(port))) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        if (cancel_) return;  // stop() takes it from here
        if (!up) {
            if (p->running()) {
                add(LogSource::Launcher, "vnlearn didn't answer at " + url() + " within 25 seconds", true);
                p->stop();
            } else {
                add(LogSource::Launcher, "vnlearn stopped right away (exit code " + std::to_string(p->exit_code()) + ")",
                    true);
            }
            state_ = State::Failed;
            return;
        }
        add(LogSource::Launcher, "vnlearn at " + url());
        state_ = State::Running;
    }
    if (open_when_ready_) {
        page_opened_ = true;
        sys::open_url(url());
    }
}

bool LearnServer::wait_ready(int ms, const std::atomic<bool>* cancel) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (busy() && std::chrono::steady_clock::now() < end && !(cancel && cancel->load()))
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    return running();
}

void LearnServer::stop() {
    cancel_ = true;
    std::thread starter;
    std::unique_ptr<sys::Process> proc;
    {
        std::lock_guard<std::mutex> lock(mu_);
        starter = std::move(starter_);
    }
    if (starter.joinable()) starter.join();
    {
        std::lock_guard<std::mutex> lock(mu_);
        proc = std::move(proc_);
    }
    const bool was = state_.load() == State::Running || state_.load() == State::Starting;
    if (proc) proc->stop();
    if (was && proc) add(LogSource::Launcher, "vnlearn closed");
    state_ = State::Off;
    cancel_ = false;
}

void LearnServer::poll() {
    const State st = state_.load();
    if (st != State::External) probe_.reset();
    if (st == State::External && !remote_url().empty()) {
        // Asked in the background: a computer that went away answers slowly.
        const auto now = std::chrono::steady_clock::now();
        if (!probe_) {
            if (now < next_check_) return;
            probe_ = Probe::start(remote_url());
        }
        if (!probe_->done) return;
        const bool gone = !probe_->ok && probe_->url == remote_url();
        const std::string err = probe_->err;
        probe_.reset();
        next_check_ = now + std::chrono::seconds(10);
        State expected = State::External;
        if (gone && state_.compare_exchange_strong(expected, State::Off))
            add(LogSource::Launcher, "vnlearn at " + url() + " is gone: " + err, true);
        return;
    }
    if (st == State::External) {
        // Someone else's vnlearn: gone once its port stops answering.
        const auto now = std::chrono::steady_clock::now();
        if (now < next_check_) return;
        next_check_ = now + std::chrono::seconds(2);
        if (!port_open(port_.load())) {
            state_ = State::Off;
            add(LogSource::Launcher, "vnlearn at " + url() + " is gone");
        }
        return;
    }
    if (st != State::Running) return;
    int code = 0;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!proc_ || proc_->running()) return;
        code = proc_->exit_code();
    }
    state_ = State::Failed;
    add(LogSource::Launcher, "vnlearn stopped (exit code " + std::to_string(code) + ")", true);
}

void LearnServer::select_game(const std::string& profile, const std::string& hook_host, int hook_port) {
    // vnlearn's own settings API: select the game's tutor profile and the hook's port.
    JsonObjectWriter body;
    if (!profile.empty()) body.str("game_profile", profile);
    body.num("hook_port", hook_port);
    HttpRequest req;
    req.method = "PUT";
    std::string err;
    HttpUrl server;
    Json settings;
    if (!remote_url().empty() && parse_http_url(remote_url(), server, err) && !net::is_loopback(server.host) &&
        learn_settings(remote_url(), settings, err)) {
        // On another computer, "127.0.0.1" isn't where the game is. An address
        // set there on purpose is kept.
        std::string follows = settings.get_string("hook_host");
        if (net::is_loopback(hook_host)) {
            add(LogSource::Launcher,
                "the hook only accepts programs on this computer, so a vnlearn on another one gets no lines: set the "
                "game's Overlay tab > Connection > Reachable from (unless a tunnel brings it the hook's port)");
        } else {
            const std::string address =
                hook_address_for(follows, hook_host, net::local_address_towards(server.host, server.port));
            if (!address.empty()) {
                body.str("hook_host", address);
                follows = address;
            }
        }
        add(LogSource::Launcher, "vnlearn follows the hook at " + follows + ":" + std::to_string(hook_port));
    }
    if (!parse_http_url(url() + "api/settings", req.url, err)) return;
    req.headers.emplace_back("Content-Type", "application/json");
    req.body = body.text();
    req.timeout_ms = 5000;
    int status = 0;
    std::string response;
    bool ok = http_request(
        req, status, [&](const char* d, size_t n) { response.append(d, n); }, [] { return false; }, err);
    if (!ok || status != 200) {
        add(LogSource::Launcher,
            "could not select vnlearn's game profile: " + (ok ? "HTTP " + std::to_string(status) : err), true);
    } else if (!profile.empty()) {
        add(LogSource::Launcher, "vnlearn's tutor profile: " + profile);
    }
}

} // namespace vnhook::launcher
