// What the launcher needs from the OS: child processes whose output it shows,
// file dialogs, opening URLs and folders, and where things live.
// system_win32.cpp and system_posix.cpp implement it.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace vnhook::launcher::sys {

#ifdef _WIN32
constexpr bool kWindows = true;
constexpr const char* kExeSuffix = ".exe";
#else
constexpr bool kWindows = false;
constexpr const char* kExeSuffix = "";
#endif

std::string program_dir();  // the launcher's own folder
std::string home_dir();
// %LOCALAPPDATA%\vnhook, ~/Library/Application Support/vnhook, or $XDG_DATA_HOME/vnhook.
std::string default_data_dir();
// Steam's folder from the registry (Windows); "" elsewhere or if Steam isn't installed.
std::string steam_root_from_os();
// A program on the PATH, as a full path, or "".
std::string find_program(const std::string& name);
int64_t unix_time();
long current_pid();  // the launcher's process id

bool open_url(const std::string& url);  // steam://, http(s)://
bool open_folder(const std::string& dir);

struct FileFilter {
    std::string name;      // "Programs"
    std::string patterns;  // "*.exe" (several separated by ';')
};
enum class Dialog { Ok, Cancelled, Unavailable };
// Native dialogs; Unavailable when the platform has none (a Linux desktop
// without zenity or kdialog), so the caller can ask for the path in a text field.
Dialog pick_file(const std::string& title, const std::string& start_dir, const std::vector<FileFilter>& filters,
                 std::string& out);
Dialog pick_folder(const std::string& title, const std::string& start_dir, std::string& out);

struct Command {
    std::vector<std::string> argv;  // argv[0]: a full path, or a name looked up on the PATH
    std::string cwd;                // "" for the launcher's
    std::vector<std::pair<std::string, std::string>> env;  // set in the child's environment
    // Stopping it also stops the programs it started. Off for vnhook-inject,
    // whose child is the game.
    bool stop_children = true;
};

// The command line, for logs (Windows quoting rules everywhere, for readability).
std::string describe(const Command& cmd);

// A child program whose standard output and error are passed on line by line.
class Process {
public:
    using LineHandler = std::function<void(const std::string& line)>;

    Process();
    ~Process();  // stops the program if it still runs
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;

    // `on_line` is called from a reader thread, once per line (UTF-8, no newline).
    bool start(const Command& cmd, LineHandler on_line, std::string& err);
    bool running();
    int exit_code();  // after it has exited; -1 before
    void stop();      // ends it (and its children, see Command::stop_children)
    // Waits up to `ms` for it to exit and its output to be read; true if it did.
    bool wait(int ms);
    long pid() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// A local stream to another program on this computer: a named pipe
// (\\.\pipe\name) on Windows, a Unix domain socket elsewhere. Used from one
// thread at a time.
class LocalPipe {
public:
    LocalPipe();
    ~LocalPipe();  // closes it
    LocalPipe(const LocalPipe&) = delete;
    LocalPipe& operator=(const LocalPipe&) = delete;

    bool connect(const std::string& path);  // false if nothing listens there
    bool is_open() const;
    bool write_all(const std::string& data);
    // Waits up to `timeout_ms` (0: doesn't wait) for data. >0: bytes read,
    // 0: nothing yet, <0: closed or an error (it is closed then).
    int read(char* buf, size_t len, int timeout_ms);
    void close();

private:
    intptr_t h_;
};

// Starts a program on its own (a game): no output captured, not stopped with the launcher.
bool spawn_detached(const Command& cmd, std::string& err);

} // namespace vnhook::launcher::sys
