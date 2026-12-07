#include "sigscan.h"

#include <cctype>

namespace vnhook {

namespace {
int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
} // namespace

bool parse_pattern(const char* text, Pattern& out) {
    out.bytes.clear();
    out.mask.clear();
    const char* p = text;
    while (*p) {
        if (std::isspace(static_cast<unsigned char>(*p))) { ++p; continue; }
        if (*p == '?') {
            ++p;
            if (*p == '?') ++p;
            out.bytes.push_back(0);
            out.mask.push_back(0);
            continue;
        }
        int hi = hexval(p[0]);
        int lo = hi >= 0 ? hexval(p[1]) : -1;
        if (hi < 0 || lo < 0) return false;
        out.bytes.push_back(static_cast<uint8_t>(hi << 4 | lo));
        out.mask.push_back(1);
        p += 2;
    }
    return !out.bytes.empty() && out.mask.front() == 1;
}

std::vector<size_t> find_pattern(const uint8_t* data, size_t len, const Pattern& p, size_t max_hits) {
    std::vector<size_t> hits;
    const size_t n = p.size();
    if (n == 0 || len < n) return hits;
    const uint8_t first = p.bytes[0];
    for (size_t i = 0; i + n <= len; ++i) {
        if (data[i] != first) continue;
        size_t k = 1;
        while (k < n && (!p.mask[k] || data[i + k] == p.bytes[k])) ++k;
        if (k == n) {
            hits.push_back(i);
            if (hits.size() >= max_hits) break;
        }
    }
    return hits;
}

} // namespace vnhook
