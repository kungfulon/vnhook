// Splits a program's output into lines the way a terminal shows them: "\r\n"
// and "\n" end a line, and a lone "\r" starts it over (progress counters
// rewrite one line, so only its last state is kept).
#pragma once

#include <cstddef>
#include <functional>
#include <string>

namespace vnhook::launcher {

class LineSplitter {
public:
    explicit LineSplitter(std::function<void(const std::string&)> emit) : emit_(std::move(emit)) {}

    void feed(const char* data, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            const char c = data[i];
            if (pending_cr_) {
                pending_cr_ = false;
                if (c == '\n') {
                    flush();
                    continue;
                }
                line_.clear();
            }
            if (c == '\r') {
                pending_cr_ = true;
            } else if (c == '\n') {
                flush();
            } else {
                line_ += c;
            }
        }
    }

    // The end of the output: a last line without a newline is still a line.
    void finish() {
        if (!line_.empty()) flush();
        pending_cr_ = false;
    }

private:
    void flush() {
        emit_(line_);
        line_.clear();
    }

    std::function<void(const std::string&)> emit_;
    std::string line_;
    bool pending_cr_ = false;
};

} // namespace vnhook::launcher
