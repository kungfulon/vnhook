// Per-game translation profile: system prompt, few-shot examples and the
// glossary used for speaker labels. See profiles/anemoi.ini for the format.
#pragma once

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace vnhook {

struct Profile {
    std::string title;                                         // [game] title
    std::map<std::string, std::string> names;                  // [names]
    std::vector<std::pair<std::string, std::string>> examples;  // [examples]
    std::string prompt;                                        // [prompt]
};

// Generic visual-novel profile used when no profile file is given.
Profile default_profile();

// Sections missing from the file fall back to default_profile().
bool load_profile(const std::string& path_utf8, Profile& out, std::string& err);

// English label for a speaker name, or "" when the glossary has none.
std::string lookup_name(const Profile& p, const std::string& name_ja);

} // namespace vnhook
