// The hook's own log, vnhook.log next to the DLL: the hook appends to it in
// every game it is loaded into, and a session follows it so that the Log tab
// shows the hook's lines too.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace vnhook::launcher {

// Follows a file that only grows: the lines written to it after start().
class HookLogTail {
public:
    // From the end the file has now; from its start if it doesn't exist yet.
    void start(const std::string& path);
    // The lines added since the last call. A line still being written waits
    // for its end; a file that got shorter is read again from its start.
    std::vector<std::string> read();

private:
    std::string path_;
    uint64_t offset_ = 0;
    std::string partial_;
};

struct HookLogLine {
    std::string text;
    bool error;
};

// A line of vnhook.log as the Log tab shows it: without the hook's timestamp
// ("2026-12-15 15:48:05  "; the Log tab has its own), and whether it reports
// an error ("error: ...").
HookLogLine parse_hook_log_line(const std::string& line);

} // namespace vnhook::launcher
