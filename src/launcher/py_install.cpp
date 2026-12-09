#include "py_install.h"

#include <chrono>
#include <ctime>
#include <filesystem>

#include "fs.h"

namespace vnhook::launcher {

namespace {

std::string stamp_now() {
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y%m%d-%H%M%S", &tm);
    return buf;
}

bool has_separator(const std::string& s) {
    return s.find_first_of("/\\") != std::string::npos;
}

// The first line a short command prints (its version), or "".
std::string first_line_of(const sys::Command& cmd, const std::atomic<bool>& cancel) {
    auto out = std::make_shared<std::string>();
    auto mu = std::make_shared<std::mutex>();
    sys::Process p;
    std::string err;
    if (!p.start(cmd,
                 [out, mu](const std::string& l) {
                     std::lock_guard<std::mutex> lock(*mu);
                     if (out->empty() && !l.empty()) *out = l;
                 },
                 err))
        return {};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (!p.wait(100)) {
        if (cancel || std::chrono::steady_clock::now() > deadline) {
            p.stop();
            return {};
        }
    }
    std::lock_guard<std::mutex> lock(*mu);
    return p.exit_code() == 0 ? *out : std::string();
}

} // namespace

PyInstall::PyInstall(Extra extra, const Settings& settings, const Components& components, const std::string& data_dir)
    : extra_(extra), settings_(settings), components_(components), data_dir_(data_dir),
      log_(std::make_shared<SessionLog>()) {
    check(settings);
}

PyInstall::~PyInstall() {
    cancel();
    join();
}

void PyInstall::join() {
    if (worker_.joinable()) worker_.join();
}

void PyInstall::cancel() {
    cancel_ = true;
}

PlanInput PyInstall::input() const {
    PlanInput in;
    in.settings = &settings_;
    in.components = &components_;
    in.data_dir = data_dir_;
    in.windows = sys::kWindows;
    return in;
}

PythonCheck PyInstall::python() const {
    std::lock_guard<std::mutex> lock(mu_);
    return python_;
}

std::string PyInstall::status() const {
    std::lock_guard<std::mutex> lock(mu_);
    return status_;
}

void PyInstall::set_status(const std::string& s) {
    std::lock_guard<std::mutex> lock(mu_);
    status_ = s;
}

void PyInstall::check(const Settings& settings) {
    if (busy() && worker_.joinable()) return;
    join();
    settings_ = settings;
    cancel_ = false;
    state_ = State::Checking;
    worker_ = std::thread([this] { run_check(); });
}

void PyInstall::install() {
    const State st = state();
    if (st != State::Ready && st != State::Failed && st != State::Cancelled) return;
    join();
    cancel_ = false;
    const bool recheck = st != State::Ready;
    state_ = recheck ? State::Checking : State::Installing;
    worker_ = std::thread([this, recheck] {
        if (recheck) {
            run_check();
            if (state() != State::Ready) return;
        }
        run_install();
    });
}

void PyInstall::run_check() {
    set_status("Looking for Python...");
    PythonCheck pc;
    const PySetup ls = extra_setup(extra_, input());
    if (!ls.found) {
        set_status(std::string(extra_name(extra_)) + "'s folder wasn't found: set it in Settings.");
        state_ = State::Failed;
        return;
    }
    pc.needed = ls.needs_python;
    if (pc.needed) {
        pc.uv = sys::find_program("uv");
        for (std::vector<std::string> cand : python_candidates(settings_, sys::kWindows)) {
            if (cancel_) break;
            if (cand.empty()) continue;
            std::string exe = cand[0];
            if (!has_separator(exe)) exe = sys::find_program(exe);
            if (exe.empty() || !fs::is_file(exe)) continue;
            cand[0] = exe;
            sys::Command probe;
            probe.argv = cand;
            probe.argv.insert(probe.argv.end(), {"-c", "import sys; print('%d.%d.%d' % sys.version_info[:3])"});
            int major = 0, minor = 0, patch = 0;
            if (!parse_python_version(first_line_of(probe, cancel_), major, minor, patch)) continue;
            std::string who = exe;
            for (size_t i = 1; i < cand.size(); ++i) who += " " + cand[i];
            const std::string desc = "Python " + std::to_string(major) + "." + std::to_string(minor) + "." +
                                     std::to_string(patch) + " (" + who + ")";
            log_->add(LogSource::Launcher, "found " + desc);
            if (python_new_enough(major, minor)) {
                pc.python = cand;
                pc.found = desc;
                break;
            }
            if (pc.too_old.empty()) pc.too_old = desc;
        }
        if (!pc.uv.empty()) {
            log_->add(LogSource::Launcher, "found uv (" + pc.uv + ")");
            if (pc.found.empty()) pc.found = "uv (" + pc.uv + "), which downloads a Python for " + extra_name(extra_);
            else pc.found += ", with uv";
        }
        if (!pc.ok()) {
            log_->add(LogSource::Launcher,
                      "no Python 3.11 or later" + (pc.too_old.empty() ? std::string() : ", only " + pc.too_old), true);
        }
    } else {
        pc.found = std::string(extra_name(extra_)) + "'s Python environment (" + ls.venv + ")";
    }
    {
        std::lock_guard<std::mutex> lock(mu_);
        python_ = pc;
        status_.clear();
    }
    if (cancel_) state_ = State::Cancelled;
    else state_ = pc.ok() ? State::Ready : State::NeedPython;
}

bool PyInstall::run_step(const PyStep& st) {
    log_->add(LogSource::Launcher, "> " + sys::describe(st.cmd));
    proc_ = std::make_unique<sys::Process>();
    std::string err;
    auto out = log_;
    const LogSource source = extra_ == Extra::Learn ? LogSource::Learn : LogSource::Libre;
    if (!proc_->start(st.cmd, [out, source](const std::string& l) { out->add(source, l); }, err)) {
        log_->add(LogSource::Launcher, err, true);
        proc_.reset();
        return false;
    }
    while (!proc_->wait(100)) {
        if (cancel_) {
            proc_->stop();
            proc_.reset();
            return false;
        }
    }
    const int code = proc_->exit_code();
    proc_.reset();
    if (code != 0) log_->add(LogSource::Launcher, "exited with code " + std::to_string(code), true);
    return code == 0;
}

void PyInstall::run_install() {
    state_ = State::Installing;
    PlanInput in = input();
    {
        std::lock_guard<std::mutex> lock(mu_);
        in.uv = python_.uv;
        in.python = python_.python;
    }
    const PySetup ls = extra_setup(extra_, in);
    if (ls.needs_python) {
        state_ = State::NeedPython;
        return;
    }
    // Only an installation gets a log file (looking for Python doesn't).
    if (log_path().empty()) {
        const std::string log_name = extra_ == Extra::Learn ? "vnlearn" : "libretranslate";
        const std::string path = fs::join(fs::join(data_dir_, "logs"), log_name + "-install-" + stamp_now() + ".log");
        log_->open_file(path);
        std::lock_guard<std::mutex> lock(mu_);
        log_path_ = path;
    }
    const std::string name = extra_name(extra_);
    log_->add(LogSource::Launcher, "installing " + name + " into " + (ls.dev ? ls.venv : fs::parent(ls.venv)) +
                                       " with " + python().found);
    if (!ls.dev) fs::make_dirs(fs::parent(ls.venv));  // the steps run in the data folder
    steps_ = static_cast<int>(ls.steps.size());
    for (size_t i = 0; i < ls.steps.size(); ++i) {
        const PyStep& st = ls.steps[i];
        step_ = static_cast<int>(i) + 1;
        set_status(st.what);
        if (!run_step(st)) {
            // A half-made environment would pass for a made one next time.
            if (st.kind == PyStep::MakeEnvironment && !ls.dev) {
                std::error_code ec;
                std::filesystem::remove_all(fs::to_path(ls.venv), ec);
            }
            if (cancel_) {
                set_status("Cancelled");
                log_->add(LogSource::Launcher, "cancelled");
                state_ = State::Cancelled;
            } else {
                set_status(st.what + " failed: the log below says why.");
                state_ = State::Failed;
            }
            return;
        }
        if (st.kind == PyStep::Packages && !ls.marker.empty()) {
            std::string err;
            fs::write_file_atomic(ls.marker, "installed by vnhook-launcher\n", err);
        }
    }
    set_status(name + " is installed.");
    log_->add(LogSource::Launcher, name + " is installed");
    state_ = State::Done;
}

} // namespace vnhook::launcher
