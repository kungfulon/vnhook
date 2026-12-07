// Byte-pattern search ("8D 4B 10 E8 ?? ?? ?? ??") over a memory range.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace vnhook {

struct Pattern {
    std::vector<uint8_t> bytes;
    std::vector<uint8_t> mask;  // 1 = must match, 0 = wildcard
    size_t size() const { return bytes.size(); }
};

// Tokens are two hex digits or "?"/"??"; separated by whitespace.
bool parse_pattern(const char* text, Pattern& out);

// Returns offsets (relative to `data`) of up to `max_hits` matches.
std::vector<size_t> find_pattern(const uint8_t* data, size_t len, const Pattern& p, size_t max_hits = 16);

inline uint32_t read_u32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

} // namespace vnhook
