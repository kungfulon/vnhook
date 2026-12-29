#include "profile.h"

#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace vnhook {

namespace {

const char* const kDefaultPrompt =
    R"(You are an expert Japanese-to-English translator localizing a visual novel. You receive the script one line at a time. Reply with the English translation of that one line and nothing else.

# Input format
- Every line starts with a tag in 【】 that says who is speaking, for example 【???】「……」. The tag is not part of the line: never translate or repeat it.
- 【Narration】 marks narration, usually the protagonist's inner monologue. Translate it in the first person ("I"), in the same tense as the Japanese.
- 【Choice】 marks a menu option the player can pick. Translate it as a short option.
- Earlier messages are the preceding lines of the scene, for context only. Translate only the newest line.

# Output rules
- Output only the English translation of the line. No notes, explanations, alternatives, romaji or Japanese.
- Never continue the story, describe actions or add speech tags such as "she said". If the line is short, the translation is short.
- Never add stage directions or comments in parentheses, such as (she says) or (sighs). Parentheses appear only where the Japanese has （）.
- Plain text only: no markdown, asterisks or italics.
- Text in 《》 right after a word is the furigana (ruby) printed above that word in the game. If it is just the normal pronunciation, ignore it. If it is a different reading (a nickname, a loanword, a special name), that reading is what the author means: translate the reading, for example 漆黒の翼《ダークウィング》 is "Dark Wing". Never output the 《》 brackets.
- Keep the quotation style: 「…」 becomes "…"; 『…』 becomes '…' inside dialogue and "…" elsewhere; （…） becomes (…).
- Write …… and … as "...". Write ―― as an em dash (—). Keep stutters ("W-Wait").
- Keep honorifics (-san, -chan, -kun, -senpai, -sensei, -sama) attached to names, and keep family address terms romanized: 兄さん is "Nii-san", お兄ちゃん is "Onii-chan".
- Translate only what the line says. Never add names, places or details that are not in it. Japanese often omits the subject: infer it from the preceding lines, and if they do not settle it, use the most natural reading for the speaker.
- Match each character's voice: casual speech stays casual, polite speech stays polite. Do not soften or omit information.
- Give sound effects and interjections natural English equivalents ("Huh?", "Hmm...", "Whoa!").)";

std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::string strip_spaces(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == ' ') continue;
        if (s.compare(i, 3, "\xE3\x80\x80") == 0) {  // U+3000 ideographic space
            i += 2;
            continue;
        }
        out += s[i];
    }
    return out;
}

} // namespace

Profile default_profile() {
    Profile p;
    p.title = "default";
    p.prompt = kDefaultPrompt;
    p.examples = {
        {"【Narration】風の強い町だった。", "It was a windy town."},
        {"【???】「ちょ、ちょっと待って……！」", "\"W-Wait a second...!\""},
        {"【Choice】家に帰る", "Go home"},
        {"【???】「俺の名は漆黒の翼《ダークウィング》だ」", "\"The name's Dark Wing.\""},
    };
    return p;
}

bool load_profile(const std::string& path_utf8, Profile& out, std::string& err) {
    std::ifstream in(std::filesystem::u8path(path_utf8), std::ios::binary);
    if (!in) {
        err = "cannot open profile " + path_utf8;
        return false;
    }
    std::stringstream ss;
    ss << in.rdbuf();
    std::string text = ss.str();
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);

    Profile p;
    bool saw_examples = false;
    std::string section;
    std::istringstream lines(text);
    std::string raw;
    while (std::getline(lines, raw)) {
        if (!raw.empty() && raw.back() == '\r') raw.pop_back();
        const std::string line = trim(raw);
        if (line == "[game]" || line == "[names]" || line == "[examples]" || line == "[narrators]" ||
            line == "[prompt]") {
            section = line;
            saw_examples |= section == "[examples]";
            continue;
        }
        if (section == "[prompt]") {  // verbatim, including "#" headings
            p.prompt += raw + "\n";
            continue;
        }
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (section == "[examples]") {
            size_t arrow = line.find("=>");
            if (arrow != std::string::npos) p.examples.emplace_back(trim(line.substr(0, arrow)), trim(line.substr(arrow + 2)));
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trim(line.substr(0, eq)), v = trim(line.substr(eq + 1));
        if (section == "[game]" && k == "title") p.title = v;
        if (section == "[names]" && !k.empty()) p.names[k] = v;
        if (section == "[narrators]") {  // SCENE = NAME, or SCENE:LINE = NAME from that line on
            char* end = nullptr;
            Narrator n;
            n.scene = std::strtoll(k.c_str(), &end, 10);
            if (end == k.c_str()) continue;
            if (*end == ':') n.from_line = std::strtoll(end + 1, nullptr, 10);
            n.name = v;
            p.narrators.push_back(std::move(n));
        }
    }

    Profile def = default_profile();
    p.prompt = trim(p.prompt);
    if (p.prompt.empty()) p.prompt = def.prompt;
    if (!saw_examples) p.examples = def.examples;
    if (p.title.empty()) p.title = std::filesystem::u8path(path_utf8).stem().u8string();
    out = std::move(p);
    return true;
}

std::string lookup_name(const Profile& p, const std::string& name_ja) {
    auto it = p.names.find(name_ja);
    if (it != p.names.end()) return it->second;
    const std::string compact = strip_spaces(name_ja);
    for (const auto& kv : p.names) {
        if (strip_spaces(kv.first) == compact) return kv.second;
    }
    return std::string();
}

std::string narration_tag(const Profile& p, int64_t scene, int64_t line) {
    const Narrator* best = nullptr;
    for (const Narrator& n : p.narrators) {
        if (n.scene != scene || n.from_line > (line < 0 ? 0 : line)) continue;
        if (!best || n.from_line >= best->from_line) best = &n;
    }
    return best && !best->name.empty() ? "Narration: " + best->name : "Narration";
}

} // namespace vnhook
