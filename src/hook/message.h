// Rebuilds whole messages from the pieces a VN engine prints.
//
// One displayed line can take several print calls: SiglusEngine prints the
// text before a ruby (furigana) span, opens the ruby with its reading, prints
// the base text, then closes it. This class joins the pieces, attaches each
// reading as base《reading》, and hands out a message once it has stopped
// changing. Not thread-safe; the caller serialises access.
#pragma once

#include <cstdint>
#include <string>

namespace vnhook {

class MessageAssembler {
public:
    struct Message {
        std::string name;  // UTF-8, speaker set before the message ("" = narration)
        std::string text;  // UTF-8, readings inline as 速川麦《ティアーズブラッド》
        int64_t scene = -1, line = -1;
        bool update = false;  // extends a message that was already handed out
    };

    void set_name(const std::u16string& name) { name_pending_ = name; }
    // Reading for the base text printed next.
    void set_ruby(const std::u16string& reading) { ruby_pending_ = reading; }

    // `engine_before` is the engine's own copy of the message printed so far
    // (nullptr if unknown). Empty means this piece starts a new message; a
    // copy that matches ours means it continues the current one.
    void add_text(const std::u16string& piece, const std::u16string* engine_before, int64_t scene, int64_t line,
                  uint64_t now_ms);

    // The current message, once unchanged for `quiet_ms`. Each version is
    // handed out once; `quiet_ms` = 0 flushes immediately.
    bool take_ready(uint64_t now_ms, uint64_t quiet_ms, Message& out);

private:
    std::u16string name_pending_, ruby_pending_;
    std::u16string name_, text_, plain_;  // plain_ mirrors the engine's copy (no readings)
    int64_t scene_ = -1, line_ = -1;
    bool dirty_ = false, emitted_ = false;
    uint64_t changed_ms_ = 0;
};

} // namespace vnhook
