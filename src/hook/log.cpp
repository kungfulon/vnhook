#include "log.h"

#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>

#include "platform.h"

namespace vnhook {

namespace {
std::mutex g_mu;
std::ofstream g_file;

std::string timestamp() {
    std::time_t t = std::time(nullptr);
    char buf[32];
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm);
    return buf;
}
} // namespace

void log_open(const std::string& path_utf8) {
    std::lock_guard<std::mutex> lock(g_mu);
    g_file.open(std::filesystem::u8path(path_utf8), std::ios::app | std::ios::binary);
}

void log_line(const std::string& utf8) {
    std::string line = timestamp() + "  " + utf8 + "\n";
    plat::debug_output("[vnhook] " + line);
    std::lock_guard<std::mutex> lock(g_mu);
    if (g_file.is_open()) {
        g_file << line;
        g_file.flush();
    }
}

} // namespace vnhook
