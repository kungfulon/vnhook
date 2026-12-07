#include "server.h"

#include <vector>

#include "../common/net.h"
#include "log.h"

namespace vnhook {

namespace {
constexpr size_t kMaxQueued = 2000;
constexpr size_t kMaxInbound = 1 << 20;  // per-client line buffer limit
constexpr int kPollMs = 20;

struct Client {
    net::Socket sock;
    std::string inbound;
};
} // namespace

void Broadcaster::publish(std::string line, bool sticky) {
    std::lock_guard<std::mutex> lock(mu_);
    if (sticky) sticky_ = line;
    if (queue_.size() >= kMaxQueued) queue_.pop_front();
    queue_.push_back(std::move(line));
}

void Broadcaster::set_hello(std::string line) {
    std::lock_guard<std::mutex> lock(mu_);
    hello_ = std::move(line);
}

bool Broadcaster::serve(const std::string& host, uint16_t port, std::string& err) {
    if (!net::startup()) {
        err = "socket library initialisation failed";
        return false;
    }
    net::Socket listener = net::listen_tcp(host, port, err);
    if (listener == net::kInvalid) return false;
    log_line("listening on " + host + ":" + std::to_string(port));

    std::vector<Client> clients;
    std::vector<net::Socket> watch;
    std::vector<bool> ready;
    std::deque<std::string> batch;
    char buf[4096];

    for (;;) {
        watch.assign(1, listener);
        for (const auto& c : clients) watch.push_back(c.sock);
        net::wait_readable(watch, ready, kPollMs);

        std::vector<bool> dead(clients.size(), false);
        for (size_t i = 0; i < clients.size(); ++i) {
            if (!ready[i + 1]) continue;
            int n = net::recv_some(clients[i].sock, buf, sizeof(buf));
            if (n <= 0) {
                dead[i] = true;
                continue;
            }
            std::string& in = clients[i].inbound;
            in.append(buf, static_cast<size_t>(n));
            size_t nl;
            while ((nl = in.find('\n')) != std::string::npos) {
                std::string line = in.substr(0, nl);
                in.erase(0, nl + 1);
                if (handler_ && !line.empty()) handler_(line);
            }
            if (in.size() > kMaxInbound) dead[i] = true;
        }

        if (tick_) tick_();  // may publish(); must run without mu_ held
        {
            std::lock_guard<std::mutex> lock(mu_);
            batch.swap(queue_);
        }
        if (!batch.empty()) {
            std::string payload;
            for (auto& l : batch) payload += l;
            batch.clear();
            for (size_t i = 0; i < clients.size(); ++i) {
                if (!dead[i] && !net::send_all(clients[i].sock, payload)) dead[i] = true;
            }
        }

        for (size_t i = clients.size(); i-- > 0;) {
            if (!dead[i]) continue;
            net::close_socket(clients[i].sock);
            clients.erase(clients.begin() + static_cast<std::ptrdiff_t>(i));
            log_line("client disconnected (" + std::to_string(clients.size()) + " left)");
        }

        // Accept after the broadcast so a new client is not sent lines that
        // its greeting (hello + current text) already covers.
        if (ready[0]) {
            net::Socket c = net::accept_client(listener);
            if (c != net::kInvalid) {
                std::string greeting;
                {
                    std::lock_guard<std::mutex> lock(mu_);
                    greeting = hello_ + sticky_;
                }
                if (net::send_all(c, greeting)) {
                    clients.push_back({c, std::string()});
                    log_line("client connected (" + std::to_string(clients.size()) + " total)");
                } else {
                    net::close_socket(c);
                }
            }
        }
    }
}

} // namespace vnhook
