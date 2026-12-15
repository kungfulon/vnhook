#include "hook_log.h"

#include <algorithm>
#include <fstream>

#include "fs.h"

namespace vnhook::launcher {

namespace {

constexpr uint64_t kMaxRead = 1 << 20;  // per read(): a burst of lines comes in over a few calls

bool digits(const std::string& s, size_t at, size_t n) {
    for (size_t i = at; i < at + n; ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
    }
    return true;
}

} // namespace

void HookLogTail::start(const std::string& path) {
    path_ = path;
    offset_ = fs::file_size(path);  // 0 when it doesn't exist
    partial_.clear();
}

std::vector<std::string> HookLogTail::read() {
    std::vector<std::string> lines;
    if (path_.empty()) return lines;
    const uint64_t size = fs::file_size(path_);
    if (size < offset_) {  // emptied or replaced
        offset_ = 0;
        partial_.clear();
    }
    if (size == offset_) return lines;
    std::ifstream in(fs::to_path(path_), std::ios::binary);
    if (!in) return lines;
    const uint64_t n = std::min(size - offset_, kMaxRead);
    std::string chunk(static_cast<size_t>(n), '\0');
    in.seekg(static_cast<std::streamoff>(offset_));
    in.read(&chunk[0], static_cast<std::streamsize>(n));
    chunk.resize(static_cast<size_t>(in.gcount()));
    offset_ += chunk.size();
    partial_ += chunk;
    size_t from = 0;
    for (size_t nl = partial_.find('\n'); nl != std::string::npos; nl = partial_.find('\n', from)) {
        size_t end = nl;
        if (end > from && partial_[end - 1] == '\r') --end;
        lines.push_back(partial_.substr(from, end - from));
        from = nl + 1;
    }
    partial_.erase(0, from);
    return lines;
}

HookLogLine parse_hook_log_line(const std::string& line) {
    // "YYYY-MM-DD HH:MM:SS  " (the hook's log_line())
    std::string text = line;
    if (line.size() >= 21 && digits(line, 0, 4) && line[4] == '-' && digits(line, 5, 2) && line[7] == '-' &&
        digits(line, 8, 2) && line[10] == ' ' && digits(line, 11, 2) && line[13] == ':' && digits(line, 14, 2) &&
        line[16] == ':' && digits(line, 17, 2) && line[19] == ' ' && line[20] == ' ') {
        text = line.substr(21);
    }
    const bool error = text.compare(0, 7, "error: ") == 0;
    return {std::move(text), error};
}

} // namespace vnhook::launcher
