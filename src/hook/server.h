// Fans out JSON lines to every connected TCP client, and hands lines that
// clients send back (e.g. translations) to a handler.
//
// publish() is called from the game thread and only queues; the network work
// happens on the thread that runs serve().
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>

namespace vnhook {

class Broadcaster {
public:
    using MessageHandler = std::function<void(const std::string& line)>;

    // `line` is one JSON object terminated by '\n'. Lines published with
    // `sticky` are replayed to clients that connect later (the current text).
    void publish(std::string line, bool sticky = false);
    // First line every new client receives.
    void set_hello(std::string line);
    // Called on the server thread for each line a client sends. Set before serve().
    void set_message_handler(MessageHandler h) { handler_ = std::move(h); }
    // Called on the server thread at least every 20 ms. Set before serve().
    void set_tick(std::function<void()> f) { tick_ = std::move(f); }
    // Blocks forever, returning only if the listen socket cannot be opened.
    bool serve(const std::string& host, uint16_t port, std::string& err);

private:
    std::mutex mu_;
    std::deque<std::string> queue_;
    std::string hello_;
    std::string sticky_;
    MessageHandler handler_;
    std::function<void()> tick_;
};

} // namespace vnhook
