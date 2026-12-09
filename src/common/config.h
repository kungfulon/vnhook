// Shared defaults and a tiny "key=value" config reader.
#pragma once

#include <cstdint>
#include <map>
#include <string>

namespace vnhook {

constexpr const char* kDefaultHost = "127.0.0.1";
constexpr uint16_t kDefaultPort = 47100;
constexpr int kProtocolVersion = 2;  // 2: clients may send "translation" lines back

// `path` is UTF-8. Lines are "key = value"; '#' and ';' start comments.
// Keys are lower-cased. A missing file yields an empty map.
std::map<std::string, std::string> read_config_file(const std::string& path);

// Parses a TCP port, returning `fallback` when `s` is empty or invalid.
uint16_t parse_port(const std::string& s, uint16_t fallback);

// File name, in the temporary directory, of the settings `vnhook-inject
// --config` hands to the hook it loads into process `pid`. The hook reads
// them over its vnhook.ini, then deletes the file.
std::string session_config_name(unsigned long pid);

} // namespace vnhook
