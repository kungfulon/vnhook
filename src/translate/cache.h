// Persistent translation cache: one JSON object per line, appended as
// translations are made, so re-reads and backlog jumps are instant.
#pragma once

#include <cstdint>
#include <fstream>
#include <map>
#include <mutex>
#include <string>

namespace vnhook {

class TranslationCache {
public:
    // Loads existing entries (later lines win) and opens the file for append.
    bool open(const std::string& path_utf8, std::string& err);
    bool lookup(const std::string& key, std::string& en);
    void store(const std::string& key, const std::string& en, int64_t scene, int64_t line, const std::string& model);
    size_t size();

private:
    std::mutex mu_;
    std::map<std::string, std::string> entries_;
    std::ofstream file_;
};

} // namespace vnhook
