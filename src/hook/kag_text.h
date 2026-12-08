// Rebuilds the messages of a KiriKiri KAG game from its message-layer events.
//
// KAG draws a message one character at a time (`ch` tags) and ends it with a
// click wait ([l] or [p]). The first character arrives together with the rest
// of its scenario line, which predicts the whole message, so the message can
// be handed out before the characters are drawn. The click wait confirms it,
// or hands out what was actually drawn as an update. Not thread-safe; the
// caller serialises access.
#pragma once

#include <cstdint>
#include <string>

namespace vnhook {

// The text a KAG scenario line still holds: characters and ruby readings (as
// base《reading》), with other tags dropped, up to the first tag that waits
// for a click or clears the page.
std::u16string kag_line_text(const std::u16string& rest);

class KagText {
public:
    struct Message {
        std::string name;     // UTF-8, speaker ("" = narration)
        std::string text;     // UTF-8, readings inline as 審《トライ》判《メント》
        std::string storage;  // UTF-8, scenario file the message starts in
        int64_t line = -1;    // line in that file
        bool update = false;  // replaces the message handed out before
    };

    // Speaker of the messages that start from now on.
    void set_name(const std::u16string& name) { name_ = name; }
    // Reading for the next character. Emphasis dots (傍点) are dropped.
    void set_ruby(const std::u16string& reading);
    // A piece drawn to the message layer. `rest` is the scenario line after
    // it, or null if unknown. True with `out` when a message can be handed
    // out early.
    bool add_text(const std::u16string& piece, const std::u16string* rest, const std::string& storage, int64_t line,
                  Message& out);
    void line_break();
    // [l] or [p]: true with `out` unless the message was already handed out
    // exactly as drawn.
    bool click_wait(Message& out);
    // The message layer was cleared.
    void clear();

private:
    void append(const std::u16string& piece);
    bool hand_out(const std::u16string& text, Message& out);

    std::u16string name_, ruby_;
    std::u16string msg_name_, text_, shown_;
    std::string storage_;
    int64_t line_ = -1;
    bool open_ = false;    // a message is being drawn
    bool waited_ = false;  // it reached a click wait
};

} // namespace vnhook
