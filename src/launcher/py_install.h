// Installing an optional part (vnlearn, LibreTranslate), which only the user
// starts (Settings, a game's tab, the welcome page). It looks for a Python
// 3.11+ (or uv), then makes the part's environment, installs its packages and
// downloads its data (dictionaries, models), in the background, with what it
// prints in a log.
#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "components.h"
#include "library.h"
#include "plan.h"
#include "session.h"

namespace vnhook::launcher {

// What could make the environment.
struct PythonCheck {
    bool needed = true;               // false: the environment is already there
    std::string uv;                   // uv: it uses a Python 3.11+ or downloads one
    std::vector<std::string> python;  // a Python 3.11 or later (command and arguments)
    std::string found;                // for the user: "Python 3.12.1 (C:\...\python.exe)"
    std::string too_old;              // the newest older Python found, likewise
    bool ok() const { return !needed || !uv.empty() || !python.empty(); }
};

class PyInstall {
public:
    enum class State { Checking, NeedPython, Ready, Installing, Done, Failed, Cancelled };

    PyInstall(Extra extra, const Settings& settings, const Components& components, const std::string& data_dir);
    ~PyInstall();  // cancels what runs

    Extra extra() const { return extra_; }

    // Looks for uv and Python again (after the user installed one).
    void check(const Settings& settings);
    // Runs the steps; only in state Ready (or after Failed/Cancelled, which check again first).
    void install();
    void cancel();

    State state() const { return state_.load(); }
    bool busy() const { return state() == State::Checking || state() == State::Installing; }
    PythonCheck python() const;
    std::string status() const;  // the step being run, or why it failed
    int step() const { return step_.load(); }  // 1-based, while installing
    int steps() const { return steps_.load(); }
    const std::shared_ptr<SessionLog>& log() const { return log_; }
    // Its log file, once an installation started ("" before); set by the worker.
    std::string log_path() const {
        std::lock_guard<std::mutex> lock(mu_);
        return log_path_;
    }

private:
    void join();
    void run_check();
    void run_install();
    bool run_step(const PyStep& st);
    void set_status(const std::string& s);
    PlanInput input() const;

    Extra extra_;
    Settings settings_;
    Components components_;
    std::string data_dir_, log_path_;
    std::shared_ptr<SessionLog> log_;

    std::thread worker_;
    std::atomic<State> state_{State::Checking};
    std::atomic<bool> cancel_{false};
    std::atomic<int> step_{0}, steps_{0};
    mutable std::mutex mu_;
    PythonCheck python_;
    std::string status_;
    std::unique_ptr<sys::Process> proc_;
};

} // namespace vnhook::launcher
