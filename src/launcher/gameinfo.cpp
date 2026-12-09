#include "gameinfo.h"

#include <algorithm>
#include <cstdint>
#include <fstream>

#include "fs.h"

namespace vnhook::launcher {

int pe_bits(const std::string& exe_path) {
    std::ifstream in(fs::to_path(exe_path), std::ios::binary);
    if (!in) return 0;
    unsigned char dos[64];
    if (!in.read(reinterpret_cast<char*>(dos), sizeof(dos)) || dos[0] != 'M' || dos[1] != 'Z') return 0;
    const uint32_t lfanew = dos[0x3C] | (dos[0x3D] << 8) | (dos[0x3E] << 16) | (static_cast<uint32_t>(dos[0x3F]) << 24);
    unsigned char nt[6];
    in.seekg(lfanew);
    if (!in.read(reinterpret_cast<char*>(nt), sizeof(nt))) return 0;
    if (nt[0] != 'P' || nt[1] != 'E' || nt[2] != 0 || nt[3] != 0) return 0;
    const unsigned machine = nt[4] | (nt[5] << 8);
    if (machine == 0x014C) return 32;  // IMAGE_FILE_MACHINE_I386
    if (machine == 0x8664) return 64;  // IMAGE_FILE_MACHINE_AMD64
    return 0;
}

std::string guess_engine(const std::string& dir) {
    if (!fs::is_dir(dir)) return {};
    bool xp3 = false, siglus = false, unity = false, pal = false, luca = false;
    for (const auto& name : fs::list(dir, fs::Entries::Files)) {
        const std::string n = fs::lower(name);
        const std::string ext = fs::extension(n);
        if (ext == ".xp3") xp3 = true;
        if ((n.compare(0, 5, "scene") == 0 && ext == ".pck") || n.compare(0, 12, "siglusengine") == 0) siglus = true;
        if (n == "unityplayer.dll") unity = true;
        if (n == "pal.dll") pal = true;
        if (n == "script.pak") luca = true;
    }
    if (!luca) luca = fs::is_file(fs::join(dir, "files/SCRIPT.PAK"));
    if (siglus) return "SiglusEngine";
    if (xp3) return "KiriKiri";
    if (unity) return "Unity";
    if (pal) return "PAL";
    if (luca) return "LUCA System";
    return {};
}

std::vector<std::string> candidate_programs(const std::string& dir) {
    struct Candidate {
        std::string name;
        int rank;  // lower is likelier
        uint64_t size;
    };
    static const char* const kUnlikely[] = {"unins", "setup", "install", "crash", "redist", "dxweb", "dxsetup",
                                            "vcredist", "config", "update", "patch", "register", "notification",
                                            "helper", "easyanticheat", "launcherhelper"};
    std::vector<Candidate> found;
    for (const auto& name : fs::list(dir, fs::Entries::Files)) {
        if (fs::extension(name) != ".exe") continue;
        const std::string n = fs::lower(name);
        int rank = 0;
        for (const char* bad : kUnlikely) {
            if (n.find(bad) != std::string::npos) rank = 1;
        }
        found.push_back({name, rank, fs::file_size(fs::join(dir, name))});
    }
    std::sort(found.begin(), found.end(), [](const Candidate& a, const Candidate& b) {
        if (a.rank != b.rank) return a.rank < b.rank;
        return a.size > b.size;  // the game is usually the biggest program
    });
    std::vector<std::string> out;
    for (auto& c : found) out.push_back(std::move(c.name));
    return out;
}

} // namespace vnhook::launcher
