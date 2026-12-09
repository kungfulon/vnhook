#include "config.h"

#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace vnhook {

namespace {
std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}
} // namespace

std::map<std::string, std::string> read_config_file(const std::string& path) {
    std::map<std::string, std::string> out;
    std::ifstream in(std::filesystem::u8path(path));
    std::string line;
    while (std::getline(in, line)) {
        size_t c = line.find_first_of("#;");
        if (c != std::string::npos) line.erase(c);
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trim(line.substr(0, eq));
        for (char& ch : k) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (!k.empty()) out[k] = trim(line.substr(eq + 1));
    }
    return out;
}

uint16_t parse_port(const std::string& s, uint16_t fallback) {
    if (s.empty()) return fallback;
    char* end = nullptr;
    long v = std::strtol(s.c_str(), &end, 10);
    if (*end != '\0' || v <= 0 || v > 65535) return fallback;
    return static_cast<uint16_t>(v);
}

std::string session_config_name(unsigned long pid) {
    return "vnhook-" + std::to_string(pid) + ".ini";
}

} // namespace vnhook
