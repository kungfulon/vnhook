#include "cache.h"

#include <filesystem>

#include "../common/json.h"

namespace vnhook {

bool TranslationCache::open(const std::string& path_utf8, std::string& err) {
    std::lock_guard<std::mutex> lock(mu_);
    const auto path = std::filesystem::u8path(path_utf8);
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    {
        std::ifstream in(path, std::ios::binary);
        std::string line;
        while (std::getline(in, line)) {
            Json doc;
            if (!json_parse(line, doc)) continue;
            const Json* key = doc.get("key");
            const Json* en = doc.get("en");
            if (key && en && key->kind == Json::String && en->kind == Json::String) entries_[key->s] = en->s;
        }
    }
    file_.open(path, std::ios::app | std::ios::binary);
    if (!file_) {
        err = "cannot write cache file " + path_utf8;
        return false;
    }
    return true;
}

bool TranslationCache::lookup(const std::string& key, std::string& en) {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = entries_.find(key);
    if (it == entries_.end()) return false;
    en = it->second;
    return true;
}

void TranslationCache::store(const std::string& key, const std::string& en, int64_t scene, int64_t line,
                             const std::string& model) {
    std::lock_guard<std::mutex> lock(mu_);
    entries_[key] = en;
    if (!file_) return;
    file_ << JsonObjectWriter()
                 .str("key", key)
                 .str("en", en)
                 .num("scene", scene)
                 .num("line", line)
                 .str("model", model)
                 .line();
    file_.flush();
}

size_t TranslationCache::size() {
    std::lock_guard<std::mutex> lock(mu_);
    return entries_.size();
}

} // namespace vnhook
