// A play session: carries out a Plan on its own thread. Starts the game
// (through Steam, on its own, or through the injector), injects the hook,
// then runs the translator until the game exits. Stopping it stops the
// translator; the game keeps running. vnlearn is the launcher's (LearnServer):
// a session starts it if needed, and it stays when the session ends.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "hook_log.h"
#include "plan.h"

namespace vnhook::launcher {

enum class LogSource { Launcher, Hook, Translator, Learn, Libre };

struct LogLine {
    int64_t time;  // Unix time
    LogSource source;
    std::string text;
    bool error;
};

// Lines from every program a session runs; safe to add from any thread.
class SessionLog {
public:
    void open_file(const std::string& path);
    void add(LogSource source, const std::string& text, bool error = false);
    // Lines from index `from` on, and the total count (for incremental reads).
    size_t copy_since(size_t from, std::vector<LogLine>& out) const;
    size_t size() const;
    void clear();

private:
    mutable std::mutex mu_;
    std::vector<LogLine> lines_;
    size_t dropped_ = 0;  // lines removed from the front when the log grew too long
    std::ofstream file_;
};

// vnlearn as the launcher runs it: one server for as long as the launcher
// runs, started on demand, when the launcher opens, or by a game, and left
// running when the game closes, so its dictionary and the lines it kept stay
// at hand. Its output goes to logs/vnlearn-<time>.log, and also to the
// playing game's log. Instead of running one it can use a server run elsewhere,
// such as another computer's (connect). Safe to use from any thread.
class LearnServer {
public:
    enum class State { Off, Starting, Running, External, Failed };

    LearnServer(std::string data_dir);
    ~LearnServer();  // stops it, as stop() does

    // Starts `run` serving on `port` unless it runs or is starting already
    // (then only the page opens, if asked). Returns at once. `open_page`
    // opens the page in the browser once it answers.
    void start(const sys::Command& run, int port, bool open_page);
    // Uses the vnlearn at `url` (see learn_server()) instead of running one:
    // External once it answers. Otherwise as start().
    void connect(const std::string& url, bool open_page);
    // Waits up to `ms` for a start to finish (or `cancel`); true if it runs.
    bool wait_ready(int ms, const std::atomic<bool>* cancel = nullptr);
    void stop();  // a vnlearn that was running before (External) is left alone
    // Notices that it exited on its own; call now and then, from one thread.
    void poll();

    State state() const { return state_.load(); }
    bool running() const { return state() == State::Running || state() == State::External; }
    bool busy() const { return state() == State::Starting; }
    int port() const { return port_.load(); }
    std::string url() const;
    // The url given to connect(); "" when it runs, or would run, its own.
    std::string remote_url() const;
    // Whether this run of the launcher opened the page already.
    bool page_opened() const { return page_opened_.load(); }
    void open_page();

    // vnlearn's own settings API: selects the game's tutor profile ("" keeps
    // vnlearn's choice) and the port of the hook it follows. One on another
    // computer that still looks for the hook on its own is given this
    // computer's address, if `hook_host` lets it connect.
    void select_game(const std::string& profile, const std::string& hook_host, int hook_port);
    // The playing game's log, which gets vnlearn's lines too; null for none.
    void set_mirror(std::shared_ptr<SessionLog> log);

private:
    struct Probe;  // asks a server whether it is vnlearn, on a thread of its own

    void begin(const sys::Command& run, int port, const std::string& remote, bool open_page);
    void run_start(sys::Command run);
    bool reach_remote(const std::string& url);
    void add(LogSource source, const std::string& text, bool error = false);

    std::string data_dir_;
    SessionLog log_;
    bool log_open_ = false;
    std::mutex mu_;  // proc_, starter_, mirror_, log_open_
    std::shared_ptr<SessionLog> mirror_;
    std::unique_ptr<sys::Process> proc_;
    std::thread starter_;
    std::atomic<State> state_{State::Off};
    std::atomic<int> port_{8765};
    mutable std::mutex url_mu_;  // remote_
    std::string remote_;
    std::atomic<bool> open_when_ready_{false}, page_opened_{false}, cancel_{false};
    std::chrono::steady_clock::time_point next_check_{};  // poll()'s, for an External one
    std::shared_ptr<Probe> probe_;                        // poll()'s, for a remote one
};

class Session {
public:
    enum class State { Starting, Running, Ended, Failed };

    Session(const Game& game, const Settings& settings, const Components& components, const std::string& data_dir,
            std::shared_ptr<SessionLog> log, std::shared_ptr<LearnServer> learn);
    ~Session();  // stops the helpers, as stop() does

    // False (and nothing started) when the plan has errors; they are logged.
    bool start();
    void stop();

    State state() const { return state_.load(); }
    bool active() const { return state() == State::Starting || state() == State::Running; }
    std::string status() const;
    const std::string& game_id() const { return game_.id; }
    // When the game had the hook (0 before) and when the session ended (0 before).
    int64_t playing_since() const { return playing_since_.load(); }
    int64_t ended_at() const { return ended_at_.load(); }
    bool translator_running() const { return translator_on_.load(); }
    bool libre_running() const { return libre_on_.load(); }
    const Plan& plan() const { return plan_; }

private:
    void run();
    void set_status(const std::string& s);
    void log(const std::string& text, bool error = false) { log_->add(LogSource::Launcher, text, error); }
    void start_learn();
    void start_libre();
    bool wait_or_stop(int ms);
    void follow_hook_log();

    Game game_;
    Settings settings_;
    Components components_;
    std::string data_dir_;
    PlanInput input_;
    Plan plan_;
    std::shared_ptr<SessionLog> log_;
    std::shared_ptr<LearnServer> learn_;

    std::thread worker_;
    std::atomic<bool> stop_{false};
    std::atomic<State> state_{State::Starting};
    std::atomic<int64_t> playing_since_{0}, ended_at_{0};
    std::atomic<bool> translator_on_{false}, libre_on_{false};
    mutable std::mutex mu_;
    std::string status_;

    // Written by output handlers on reader threads.
    std::atomic<bool> injected_{false};
    std::atomic<long> game_pid_{0};

    std::unique_ptr<sys::Process> inject_, translate_, libre_;
    HookLogTail hook_log_;  // the worker thread's
};

const char* log_source_name(LogSource s);

// The hook address to give a vnlearn on another computer, which looks for the
// hook at `follows` now; "" to leave that. `listens` is what the hook listens
// on, `own` this computer's address as the other one sees it ("" if unknown).
std::string hook_address_for(const std::string& follows, const std::string& listens, const std::string& own);

} // namespace vnhook::launcher
