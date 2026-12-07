// vnhook-client: connects to the hook's TCP feed and prints each line.
// Builds natively on Windows and POSIX, so under Wine it can run on the host.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

#include "../common/config.h"
#include "../common/console.h"
#include "../common/json.h"
#include "../common/net.h"

using namespace vnhook;

namespace {

struct Options {
    std::string host = kDefaultHost;
    uint16_t port = kDefaultPort;
    bool json = false;
    bool names = true;
    bool clipboard = false;
    std::string out_path;
};

std::string join(const Json* arr) {
    std::string s;
    if (!arr || arr->kind != Json::Array) return s;
    for (const Json& item : arr->items) s += (s.empty() ? "" : ", ") + item.s;
    return s;
}

// Turns one protocol line into display text; empty means "show nothing".
std::string render(const Json& ev, const Options& opt) {
    const std::string type = ev.get_string("type");
    if (type == "text") {
        const std::string name = ev.get_string("name");
        const std::string text = ev.get_string("text");
        return (opt.names && !name.empty() ? "\xE3\x80\x90" + name + "\xE3\x80\x91" : std::string()) + text + "\n";
    }
    if (type == "choice") {
        return "  > [" + std::to_string(static_cast<long long>(ev.get_number("index", 0))) + "] " +
               ev.get_string("text") + "\n";
    }
    if (type == "hello") {
        std::string s = "# connected to " + ev.get_string("module") + ", hooks: " + join(ev.get("hooks")) + "\n";
        std::string errors = join(ev.get("errors"));
        if (!errors.empty()) s += "# hook errors (see vnhook.log): " + errors + "\n";
        return s;
    }
    return std::string();
}

void usage() {
    std::printf(
        "usage: vnhook-client [--host ADDR] [--port N] [--json] [--no-names] [--out FILE] [--clipboard]\n"
        "\n"
        "  --host ADDR   hook address (default %s)\n"
        "  --port N      hook port (default %u)\n"
        "  --json        print the raw JSON lines instead of formatted text\n"
        "  --no-names    do not prefix lines with the speaker name\n"
        "  --out FILE    also append the output to FILE (UTF-8)\n"
        "  --clipboard   copy each new line of text to the clipboard (Windows only)\n",
        kDefaultHost, static_cast<unsigned>(kDefaultPort));
}

bool parse_args(int argc, char** argv, Options& opt) {
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        bool has_value = i + 1 < argc;
        if (a == "--host" && has_value) opt.host = argv[++i];
        else if (a == "--port" && has_value) opt.port = parse_port(argv[++i], 0);
        else if (a == "--json") opt.json = true;
        else if (a == "--no-names") opt.names = false;
        else if (a == "--out" && has_value) opt.out_path = argv[++i];
        else if (a == "--clipboard") opt.clipboard = true;
        else return false;
    }
    return opt.port != 0;
}

} // namespace

int main(int argc, char** argv) {
    Options opt;
    if (!parse_args(argc, argv, opt)) {
        usage();
        bool help = argc > 1 && (std::strcmp(argv[1], "--help") == 0 || std::strcmp(argv[1], "-h") == 0);
        return help ? 0 : 2;
    }
#ifndef _WIN32
    if (opt.clipboard) std::fprintf(stderr, "--clipboard is only supported on Windows\n");
#endif
    if (!net::startup()) {
        std::fprintf(stderr, "socket library initialisation failed\n");
        return 1;
    }
    std::ofstream out_file;
    if (!opt.out_path.empty()) {
        out_file.open(std::filesystem::u8path(opt.out_path), std::ios::app | std::ios::binary);
        if (!out_file) {
            std::fprintf(stderr, "cannot open %s\n", opt.out_path.c_str());
            return 1;
        }
    }

    bool announced_wait = false;
    for (;;) {
        std::string err;
        net::Socket s = net::connect_tcp(opt.host, opt.port, err);
        if (s == net::kInvalid) {
            if (!announced_wait) {
                console_write("# waiting for the hook on " + opt.host + ":" + std::to_string(opt.port) +
                              " (inject it with vnhook-inject)\n");
                announced_wait = true;
            }
            std::this_thread::sleep_for(std::chrono::seconds(2));
            continue;
        }
        announced_wait = false;

        std::string pending;
        char buf[4096];
        int n;
        while ((n = net::recv_some(s, buf, sizeof(buf))) > 0) {
            pending.append(buf, static_cast<size_t>(n));
            size_t nl;
            while ((nl = pending.find('\n')) != std::string::npos) {
                std::string line = pending.substr(0, nl);
                pending.erase(0, nl + 1);
                if (line.empty()) continue;
                Json ev;
                bool parsed = json_parse(line, ev);
                std::string shown = opt.json ? line + "\n" : parsed ? render(ev, opt) : "[unparsed] " + line + "\n";
                if (!shown.empty()) {
                    console_write(shown);
                    if (out_file) {
                        out_file << shown;
                        out_file.flush();
                    }
                }
                if (opt.clipboard && parsed && ev.get_string("type") == "text") clipboard_set(ev.get_string("text"));
            }
        }
        net::close_socket(s);
        console_write("# disconnected\n");
    }
}
