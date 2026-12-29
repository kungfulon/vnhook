#include "presets.h"

#include "fs.h"

namespace vnhook::launcher {

const std::vector<Preset>& presets() {
    static const std::vector<Preset> all = {
        {"anemoi", "anemoi", "SiglusEngine.exe", "anemoi", 0, "SiglusEngine", 32, false, true, false, "anemoi.ini",
         "Key/VISUAL ARTS. Lines go to the translator, with anemoi's cast and glossary."},
        {"relief", "Re:LieF", "ReLieF.exe", nullptr, 1518770, "KiriKiri", 32, false, true,
         false, "relief.ini", "Lines go to the translator, with Re:LieF's cast and glossary."},
        {"aokana", "Aokana - Four Rhythms Across the Blue", "Aokana.exe", nullptr, 1044620, "Unity", 32, true, true,
         false, nullptr,
         "The panel shows the official English while the game shows Japanese, and the Japanese while it shows "
         "English. The game's E and J keys switch its language."},
        {"senren", "Senren＊Banka", "SenrenBanka.exe", nullptr, 1144400, "KiriKiri", 32, true, false, false, nullptr,
         "The game shows the Japanese and the official English together, so there is no panel and no "
         "translator: vnlearn follows along with both."},
        {"riddlejoker", "Riddle Joker", "RiddleJoker.exe", nullptr, 1277930, "KiriKiri", 32, true, false, false,
         nullptr,
         "The game shows the Japanese and the official English together, so there is no panel and no "
         "translator: vnlearn follows along with both."},
        {"oppai", "OPPAI Academy: Big, Bouncy, Booby Babes!", "hmaho.exe", nullptr, 1590600, "KiriKiri", 32, true,
         false, false, nullptr,
         "The game holds the Japanese and the official English and can show both, so there is no panel and no "
         "translator: vnlearn gets both, whichever the game shows."},
        {"sprb", "Summer Pockets REFLECTION BLUE", "SummerPocketsRB.exe", nullptr, 3418570, "LUCA System", 64, true,
         true, false, nullptr,
         "A 64-bit game. The panel shows the official English while the game shows Japanese, and the Japanese "
         "while it shows English; it follows the game's left+right click switch."},
        {"spss", "Summer Pockets Sunnyside Stories", "SiglusEngine.exe", "sunnyside", 0, "SiglusEngine", 32, false,
         true, false, "spss.ini",
         "Key/VISUAL ARTS. Lines go to the translator, with the cast, the official English's terms and who "
         "narrates each of the 16 stories."},
        {"koikake", "Koi x Shin Ai Kanojo", "koikake.exe", nullptr, 0, "PAL", 32, false, true, true, "koikake.ini",
         "The DMM download edition. On Windows set to a language other than Japanese the game needs the hook "
         "before its first line, so vnhook starts it."},
    };
    return all;
}

const Preset* find_preset(const std::string& id) {
    for (const auto& p : presets()) {
        if (id == p.id) return &p;
    }
    return nullptr;
}

const Preset* find_preset_by_steam(uint32_t appid) {
    if (appid == 0) return nullptr;
    for (const auto& p : presets()) {
        if (p.steam_app == appid) return &p;
    }
    return nullptr;
}

const Preset* find_preset_by_program(const std::string& exe_name, const std::string& folder) {
    const std::string folder_lower = fs::lower(fs::file_name(folder));
    for (const auto& p : presets()) {
        if (!fs::iequals(exe_name, p.exe)) continue;
        if (p.folder_hint && folder_lower.find(p.folder_hint) == std::string::npos) continue;
        return &p;
    }
    return nullptr;
}

} // namespace vnhook::launcher
