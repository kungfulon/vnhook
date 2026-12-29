// Per-game translation profile: system prompt, few-shot examples and the
// glossary used for speaker labels. See profiles/anemoi.ini for the format.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace vnhook {

// Who narrates a scene, from one of its lines on (the hook's scene and line).
struct Narrator {
    int64_t scene = -1, from_line = 0;
    std::string name;
};

struct Profile {
    std::string title;                                         // [game] title
    std::map<std::string, std::string> names;                  // [names]
    std::vector<std::pair<std::string, std::string>> examples;  // [examples]
    std::vector<Narrator> narrators;                           // [narrators]
    std::string prompt;                                        // [prompt]
};

// Generic visual-novel profile used when no profile file is given.
Profile default_profile();

// Sections missing from the file fall back to default_profile().
bool load_profile(const std::string& path_utf8, Profile& out, std::string& err);

// English label for a speaker name, or "" when the glossary has none.
std::string lookup_name(const Profile& p, const std::string& name_ja);

// The tag that marks narration for the model: "Narration", or "Narration: NAME"
// where [narrators] says who tells this part of the script.
std::string narration_tag(const Profile& p, int64_t scene, int64_t line);

} // namespace vnhook
