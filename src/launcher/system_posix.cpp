// macOS and Linux implementation of system.h.
#include <fcntl.h>
#include <poll.h>
#include <pwd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef __APPLE__
#  include <mach-o/dyld.h>
#endif

#include "fs.h"
#include "line_splitter.h"
#include "system.h"

extern char** environ;

namespace vnhook::launcher::sys {

namespace {

std::string env_var(const char* name) {
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
}

// argv/envp arrays prepared before fork(), so the child only calls
// async-signal-safe functions.
struct ExecArgs {
    std::string program;
    std::vector<std::string> args, env;
    std::vector<char*> argv, envp;

    void build(const Command& cmd, const std::string& resolved) {
        program = resolved;
        args = cmd.argv;
        argv.clear();
        for (auto& a : args) argv.push_back(&a[0]);
        argv.push_back(nullptr);
        for (char** e = environ; e && *e; ++e) {
            std::string entry = *e;
            const std::string key = entry.substr(0, entry.find('='));
            bool replaced = false;
            for (const auto& kv : cmd.env) replaced = replaced || kv.first == key;
            if (!replaced) env.push_back(entry);
        }
        for (const auto& kv : cmd.env) env.push_back(kv.first + "=" + kv.second);
        envp.clear();
        for (auto& e : env) envp.push_back(&e[0]);
        envp.push_back(nullptr);
    }
};

// Neither end of a pipe may leak into a child another thread starts meanwhile
// (an inherited write end would keep the reader waiting); dup2() in the
// child clears the flag on the copies it makes.
void set_cloexec(const int fds[2]) {
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
}

std::string resolve_program(const std::string& name) {
    if (name.find('/') != std::string::npos) return name;
    std::string found = find_program(name);
    return found.empty() ? name : found;
}

// Runs a program to the end and returns its exit status (-1 if it could not
// start), with its standard output in `out`. For the dialog helpers.
int run_capture(const std::vector<std::string>& argv, std::string& out) {
    Command cmd;
    cmd.argv = argv;
    ExecArgs ex;
    ex.build(cmd, resolve_program(argv[0]));
    int fds[2];
    if (pipe(fds) != 0) return -1;
    set_cloexec(fds);
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return -1;
    }
    if (pid == 0) {
        dup2(fds[1], 1);
        close(fds[0]);
        close(fds[1]);
        execve(ex.program.c_str(), ex.argv.data(), ex.envp.data());
        _exit(127);
    }
    close(fds[1]);
    char buf[4096];
    ssize_t n;
    while ((n = read(fds[0], buf, sizeof(buf))) > 0) out.append(buf, static_cast<size_t>(n));
    close(fds[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

} // namespace

std::string program_dir() {
    std::string path;
#ifdef __APPLE__
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buf(size, '\0');
    if (_NSGetExecutablePath(&buf[0], &size) == 0) {
        char real[PATH_MAX];
        path = realpath(buf.c_str(), real) ? std::string(real) : std::string(buf.c_str());
    }
#else
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf));
    if (n > 0) path.assign(buf, static_cast<size_t>(n));
#endif
    return fs::parent(path);
}

std::string home_dir() {
    std::string h = env_var("HOME");
    if (h.empty()) {
        if (const passwd* pw = getpwuid(getuid())) h = pw->pw_dir;
    }
    return h;
}

std::string default_data_dir() {
#ifdef __APPLE__
    return fs::join(home_dir(), "Library/Application Support/vnhook");
#else
    std::string base = env_var("XDG_DATA_HOME");
    if (base.empty()) base = fs::join(home_dir(), ".local/share");
    return fs::join(base, "vnhook");
#endif
}

std::string steam_root_from_os() {
    return {};
}

std::string find_program(const std::string& name) {
    if (name.empty()) return {};
    std::vector<std::string> dirs;
    const std::string path = env_var("PATH");
    size_t start = 0;
    while (start <= path.size()) {
        size_t end = path.find(':', start);
        if (end == std::string::npos) end = path.size();
        if (end > start) dirs.push_back(path.substr(start, end - start));
        start = end + 1;
    }
    // An app started from the Finder or a desktop menu gets a short PATH:
    // also look where Homebrew, pipx/uv and cargo install programs.
    const std::string home = home_dir();
    for (const std::string& d : {std::string("/opt/homebrew/bin"), std::string("/usr/local/bin"),
                                 fs::join(home, ".local/bin"), fs::join(home, ".cargo/bin")})
        dirs.push_back(d);
    for (const auto& dir : dirs) {
        const std::string p = fs::join(dir, name);
        if (access(p.c_str(), X_OK) == 0 && fs::is_file(p)) return p;
    }
    return {};
}

int64_t unix_time() {
    return static_cast<int64_t>(std::time(nullptr));
}

long current_pid() {
    return static_cast<long>(getpid());
}

LocalPipe::LocalPipe() : h_(-1) {}
LocalPipe::~LocalPipe() { close(); }

bool LocalPipe::connect(const std::string& path) {
    close();
    sockaddr_un addr{};
    if (path.size() >= sizeof(addr.sun_path)) return false;
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return false;
    fcntl(fd, F_SETFD, FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return false;
    }
    h_ = fd;
    return true;
}

bool LocalPipe::is_open() const { return h_ >= 0; }

bool LocalPipe::write_all(const std::string& data) {
    if (h_ < 0) return false;
#ifdef MSG_NOSIGNAL
    const int flags = MSG_NOSIGNAL;
#else
    const int flags = 0;
#endif
    size_t off = 0;
    while (off < data.size()) {
        ssize_t n = send(static_cast<int>(h_), data.data() + off, data.size() - off, flags);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            close();
            return false;
        }
        off += static_cast<size_t>(n);
    }
    return true;
}

int LocalPipe::read(char* buf, size_t len, int timeout_ms) {
    if (h_ < 0) return -1;
    pollfd p{static_cast<int>(h_), POLLIN, 0};
    int r = poll(&p, 1, timeout_ms);
    if (r == 0) return 0;
    if (r < 0) return errno == EINTR ? 0 : (close(), -1);
    ssize_t n = recv(static_cast<int>(h_), buf, len, 0);
    if (n < 0 && (errno == EINTR || errno == EAGAIN)) return 0;
    if (n <= 0) {
        close();
        return -1;
    }
    return static_cast<int>(n);
}

void LocalPipe::close() {
    if (h_ >= 0) ::close(static_cast<int>(h_));
    h_ = -1;
}

bool open_url(const std::string& url) {
    std::string err;
    Command cmd;
#ifdef __APPLE__
    cmd.argv = {"open", url};
#else
    cmd.argv = {"xdg-open", url};
#endif
    return spawn_detached(cmd, err);
}

bool open_folder(const std::string& dir) {
    return open_url(dir);
}

namespace {

// AppleScript string literal.
std::string applescript_quote(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + "\"";
}

Dialog run_dialog(bool folders, const std::string& title, const std::string& start_dir,
                  const std::vector<FileFilter>& filters, std::string& out) {
    std::string result;
    int status;
#ifdef __APPLE__
    std::string script = std::string("POSIX path of (choose ") + (folders ? "folder" : "file") +
                         " with prompt " + applescript_quote(title);
    if (!start_dir.empty() && fs::is_dir(start_dir))
        script += " default location (POSIX file " + applescript_quote(start_dir) + ")";
    script += ")";
    status = run_capture({"/usr/bin/osascript", "-e", script}, result);
    if (status < 0) return Dialog::Unavailable;
#else
    if (!find_program("zenity").empty()) {
        std::vector<std::string> argv = {"zenity", "--file-selection", "--title=" + title};
        if (folders) argv.push_back("--directory");
        // A trailing "/" opens the folder itself.
        if (!start_dir.empty()) argv.push_back("--filename=" + start_dir + (start_dir.back() == '/' ? "" : "/"));
        for (const auto& f : filters) {
            std::string patterns = f.patterns;
            for (char& c : patterns) {
                if (c == ';') c = ' ';
            }
            argv.push_back("--file-filter=" + f.name + " | " + patterns);
        }
        if (!filters.empty()) argv.push_back("--file-filter=All files | *");
        status = run_capture(argv, result);
    } else if (!find_program("kdialog").empty()) {
        std::string filter;
        for (const auto& f : filters) {
            std::string patterns = f.patterns;
            for (char& c : patterns) {
                if (c == ';') c = ' ';
            }
            filter += (filter.empty() ? "" : "\n") + f.name + " (" + patterns + ")";
        }
        std::vector<std::string> argv = {"kdialog", "--title", title,
                                         folders ? "--getexistingdirectory" : "--getopenfilename",
                                         start_dir.empty() ? home_dir() : start_dir};
        if (!folders && !filter.empty()) argv.push_back(filter);
        status = run_capture(argv, result);
    } else {
        return Dialog::Unavailable;
    }
#endif
    (void)filters;
    if (status != 0 || result.empty()) return Dialog::Cancelled;
    while (result.size() > 1 && result.back() == '/') result.pop_back();
    out = result;
    return Dialog::Ok;
}

} // namespace

Dialog pick_file(const std::string& title, const std::string& start_dir, const std::vector<FileFilter>& filters,
                 std::string& out) {
    return run_dialog(false, title, start_dir, filters, out);
}

Dialog pick_folder(const std::string& title, const std::string& start_dir, std::string& out) {
    return run_dialog(true, title, start_dir, {}, out);
}

std::string describe(const Command& cmd) {
    std::string out;
    for (size_t i = 0; i < cmd.argv.size(); ++i) {
        const std::string& a = cmd.argv[i];
        if (i) out += ' ';
        if (!a.empty() && a.find_first_of(" \t\"'") == std::string::npos) {
            out += a;
        } else {
            out += '"';
            for (char c : a) {
                if (c == '"' || c == '\\') out += '\\';
                out += c;
            }
            out += '"';
        }
    }
    return out;
}

// --- child processes ---------------------------------------------------------

namespace {

struct Reader {
    std::mutex mu;
    std::condition_variable cv;
    Process::LineHandler handler;
    bool done = false;

    void line(const std::string& s) {
        std::lock_guard<std::mutex> lock(mu);
        if (handler) handler(s);
    }
};

} // namespace

struct Process::Impl {
    pid_t pid = 0;
    bool reaped = false;
    int exit = -1;
    bool stop_children = true;
    std::shared_ptr<Reader> reader;

    void poll() {
        if (pid <= 0 || reaped) return;
        int status = 0;
        if (waitpid(pid, &status, WNOHANG) == pid) {
            reaped = true;
            exit = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
        }
    }
};

Process::Process() : impl_(new Impl) {}

Process::~Process() {
    stop();
    if (impl_->reader) {
        std::lock_guard<std::mutex> lock(impl_->reader->mu);
        impl_->reader->handler = nullptr;
    }
}

bool Process::start(const Command& cmd, LineHandler on_line, std::string& err) {
    if (impl_->pid > 0) {
        err = "already started";
        return false;
    }
    if (cmd.argv.empty()) {
        err = "no program";
        return false;
    }
    ExecArgs ex;
    ex.build(cmd, resolve_program(cmd.argv[0]));
    if (access(ex.program.c_str(), X_OK) != 0) {
        err = ex.program + ": not found or not executable";
        return false;
    }
    int fds[2];
    if (pipe(fds) != 0) {
        err = std::string("pipe: ") + std::strerror(errno);
        return false;
    }
    set_cloexec(fds);
    const std::string cwd = cmd.cwd;
    pid_t pid = fork();
    if (pid < 0) {
        err = std::string("fork: ") + std::strerror(errno);
        close(fds[0]);
        close(fds[1]);
        return false;
    }
    if (pid == 0) {
        // Its own session: a terminal's Ctrl-C doesn't reach it, and stop()
        // can end the whole group.
        setsid();
        int null_in = open("/dev/null", O_RDONLY);
        if (null_in >= 0) dup2(null_in, 0);
        dup2(fds[1], 1);
        dup2(fds[1], 2);
        if (fds[1] > 2) close(fds[1]);
        if (!cwd.empty() && chdir(cwd.c_str()) != 0) _exit(126);
        execve(ex.program.c_str(), ex.argv.data(), ex.envp.data());
        _exit(127);
    }
    close(fds[1]);
    impl_->pid = pid;
    impl_->stop_children = cmd.stop_children;

    auto reader = std::make_shared<Reader>();
    reader->handler = std::move(on_line);
    impl_->reader = reader;
    const int read_end = fds[0];
    std::thread([reader, read_end] {
        LineSplitter split([&](const std::string& s) { reader->line(s); });
        char buf[4096];
        ssize_t n;
        while ((n = read(read_end, buf, sizeof(buf))) > 0 || (n < 0 && errno == EINTR)) {
            if (n > 0) split.feed(buf, static_cast<size_t>(n));
        }
        split.finish();
        close(read_end);
        std::lock_guard<std::mutex> lock(reader->mu);
        reader->done = true;
        reader->cv.notify_all();
    }).detach();
    return true;
}

bool Process::running() {
    impl_->poll();
    return impl_->pid > 0 && !impl_->reaped;
}

int Process::exit_code() {
    impl_->poll();
    return impl_->reaped ? impl_->exit : -1;
}

void Process::stop() {
    if (!running()) return;
    const pid_t target = impl_->stop_children ? -impl_->pid : impl_->pid;
    kill(target, SIGTERM);
    for (int i = 0; i < 100 && running(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    if (running()) {
        kill(target, SIGKILL);
        for (int i = 0; i < 50 && running(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

bool Process::wait(int ms) {
    if (impl_->pid <= 0) return true;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (running()) {
        if (std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    std::unique_lock<std::mutex> lock(impl_->reader->mu);
    return impl_->reader->cv.wait_until(lock, deadline + std::chrono::milliseconds(200),
                                        [&] { return impl_->reader->done; });
}

long Process::pid() const {
    return static_cast<long>(impl_->pid);
}

bool spawn_detached(const Command& cmd, std::string& err) {
    if (cmd.argv.empty()) {
        err = "no program";
        return false;
    }
    ExecArgs ex;
    ex.build(cmd, resolve_program(cmd.argv[0]));
    const std::string cwd = cmd.cwd;
    pid_t pid = fork();
    if (pid < 0) {
        err = std::string("fork: ") + std::strerror(errno);
        return false;
    }
    if (pid == 0) {
        // Double fork: the program is adopted by init and never becomes our zombie.
        setsid();
        if (fork() != 0) _exit(0);
        int null_fd = open("/dev/null", O_RDWR);
        if (null_fd >= 0) {
            dup2(null_fd, 0);
            dup2(null_fd, 1);
            dup2(null_fd, 2);
        }
        if (!cwd.empty() && chdir(cwd.c_str()) != 0) _exit(126);
        execve(ex.program.c_str(), ex.argv.data(), ex.envp.data());
        _exit(127);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return true;
}

} // namespace vnhook::launcher::sys
