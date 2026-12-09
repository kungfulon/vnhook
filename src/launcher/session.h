// A play session: carries out a Plan on its own thread. Starts the game
// (through Steam, on its own, or through the injector), injects the hook,
// then runs the translator and vnlearn until the game exits. Stopping it
// stops those helpers; the game keeps running.
#pragma once

#include <atomic>
#include <cstdint>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "plan.h"

namespace vnhook::launcher {

enum class LogSource { Launcher, Hook, Translator, Learn };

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

class Session {
public:
    enum class State { Starting, Running, Ended, Failed };

    Session(const Game& game, const Settings& settings, const Components& components, const std::string& data_dir,
            std::shared_ptr<SessionLog> log);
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
    bool learn_running() const { return learn_on_.load(); }
    std::string learn_url() const;
    const Plan& plan() const { return plan_; }

private:
    void run();
    void set_status(const std::string& s);
    void log(const std::string& text, bool error = false) { log_->add(LogSource::Launcher, text, error); }
    // Runs a setup step to the end; false if it failed or the session stopped.
    bool run_step(const sys::Command& cmd, LogSource source);
    void start_learn();
    void tell_learn();
    bool wait_or_stop(int ms);

    Game game_;
    Settings settings_;
    Components components_;
    std::string data_dir_;
    PlanInput input_;
    Plan plan_;
    std::shared_ptr<SessionLog> log_;

    std::thread worker_;
    std::atomic<bool> stop_{false};
    std::atomic<State> state_{State::Starting};
    std::atomic<int64_t> playing_since_{0}, ended_at_{0};
    std::atomic<bool> translator_on_{false}, learn_on_{false};
    mutable std::mutex mu_;
    std::string status_;

    // Written by output handlers on reader threads.
    std::atomic<bool> injected_{false};
    std::atomic<long> game_pid_{0};

    std::unique_ptr<sys::Process> inject_, translate_, learn_, step_;
};

const char* log_source_name(LogSource s);

} // namespace vnhook::launcher
