#include "components.h"

#include "../common/config.h"
#include "fs.h"
#include "gameinfo.h"
#include "system.h"

namespace vnhook::launcher {

bool is_hook_dir(const std::string& dir, int bits) {
    if (dir.empty()) return false;
    const std::string dll = fs::join(dir, "vnhook.dll");
    return fs::is_file(injector_in(dir)) && fs::is_file(dll) && pe_bits(dll) == bits;
}

bool is_learn_dir(const std::string& dir) {
    return !dir.empty() && fs::is_file(fs::join(dir, "vnlearn/__main__.py"));
}

std::string injector_in(const std::string& hook_dir) {
    return fs::join(hook_dir, "vnhook-inject.exe");
}

namespace {

// The source tree around a build output folder: the nearest parent with src/hook/.
std::string find_repo(const std::string& start) {
    std::string dir = start;
    for (int i = 0; i < 6 && !dir.empty(); ++i) {
        if (fs::is_file(fs::join(dir, "src/hook/hook_main.cpp")) && fs::is_file(fs::join(dir, "CMakeLists.txt")))
            return dir;
        const std::string up = fs::parent(dir);
        if (up == dir) break;
        dir = up;
    }
    return {};
}

// Build output folders of a tree, newest configuration conventions first.
std::vector<std::string> build_outputs(const std::string& repo, const std::vector<const char*>& trees) {
    std::vector<std::string> out;
    for (const char* tree : trees) {
        const std::string bin = fs::join(fs::join(repo, tree), "bin");
        for (const char* config : {"Release", "RelWithDebInfo", "MinSizeRel", "Debug"})
            out.push_back(fs::join(bin, config));
        out.push_back(bin);
    }
    return out;
}

std::string first_hook_dir(const std::vector<std::string>& candidates, int bits) {
    for (const auto& c : candidates) {
        if (is_hook_dir(c, bits)) return c;
    }
    return {};
}

} // namespace

Components locate_components(const Settings& s, const std::string& program_dir) {
    Components c;
    c.repo = find_repo(program_dir);
    const std::string exe = sys::kExeSuffix;

    std::vector<std::string> dirs32 = {fs::join(program_dir, "x86"), program_dir};
    std::vector<std::string> dirs64 = {fs::join(program_dir, "x64"), program_dir};
    if (!c.repo.empty()) {
        for (const auto& d : build_outputs(c.repo, {"build", "build-win32", "build32"})) dirs32.push_back(d);
        for (const auto& d : build_outputs(c.repo, {"build64", "build-win64"})) dirs64.push_back(d);
    }
    c.hook32 = !s.hook32_dir.empty() ? s.hook32_dir : first_hook_dir(dirs32, 32);
    c.hook64 = !s.hook64_dir.empty() ? s.hook64_dir : first_hook_dir(dirs64, 64);

    if (!s.translator.empty()) {
        c.translator = s.translator;
    } else {
        std::vector<std::string> dirs = {program_dir};
        if (!c.repo.empty()) {
            // Native builds first: on macOS and Linux the hook folders hold Windows programs.
            for (const auto& d : build_outputs(c.repo, {"build-mac", "build-linux", "build64", "build"})) dirs.push_back(d);
        }
        for (const auto& d : dirs) {
            const std::string p = fs::join(d, "vnhook-translate" + exe);
            if (fs::is_file(p)) {
                c.translator = p;
                break;
            }
        }
    }

    if (!s.profiles_dir.empty()) {
        c.profiles = s.profiles_dir;
    } else {
        std::vector<std::string> dirs = {fs::join(program_dir, "profiles")};
        if (!c.repo.empty()) dirs.push_back(fs::join(c.repo, "profiles"));
        if (!c.translator.empty()) dirs.push_back(fs::join(fs::parent(c.translator), "profiles"));
        for (const auto& d : dirs) {
            if (fs::is_dir(d)) {
                c.profiles = d;
                break;
            }
        }
    }

    if (!s.learn_dir.empty()) {
        c.learn = s.learn_dir;
    } else {
        std::vector<std::string> dirs = {fs::join(program_dir, "learn")};
        if (!c.repo.empty()) dirs.push_back(fs::join(c.repo, "learn"));
        for (const auto& d : dirs) {
            if (is_learn_dir(d)) {
                c.learn = d;
                break;
            }
        }
    }
    return c;
}

std::vector<ProfileChoice> translate_profiles(const std::string& dir) {
    std::vector<ProfileChoice> out;
    for (const auto& name : fs::list(dir, fs::Entries::Files)) {
        if (fs::extension(name) != ".ini") continue;
        out.push_back({name, fs::stem(name)});
    }
    return out;
}

std::vector<ProfileChoice> learn_profiles(const std::string& learn_dir) {
    std::vector<ProfileChoice> out;
    const std::string dir = fs::join(learn_dir, "vnlearn/profiles");
    for (const auto& name : fs::list(dir, fs::Entries::Files)) {
        if (fs::extension(name) != ".toml") continue;
        ProfileChoice p{fs::stem(name), fs::stem(name)};
        // The first `title = "..."` line; enough for these hand-written files.
        std::string text;
        if (fs::read_file(fs::join(dir, name), text)) {
            size_t pos = 0;
            while (pos < text.size()) {
                size_t end = text.find('\n', pos);
                if (end == std::string::npos) end = text.size();
                const std::string line = text.substr(pos, end - pos);
                pos = end + 1;
                if (line.compare(0, 5, "title") != 0) continue;
                size_t q1 = line.find('"');
                size_t q2 = q1 == std::string::npos ? q1 : line.find('"', q1 + 1);
                if (q2 != std::string::npos) p.title = line.substr(q1 + 1, q2 - q1 - 1);
                break;
            }
        }
        out.push_back(std::move(p));
    }
    return out;
}

std::map<std::string, std::string> installed_hook_settings(const std::string& hook_dir) {
    if (hook_dir.empty()) return {};
    return read_config_file(fs::join(hook_dir, "vnhook.ini"));
}

std::map<std::string, std::string> installed_translate_settings(const Components& c, const Settings& s) {
    if (!s.translate_config.empty()) return read_config_file(s.translate_config);
    if (c.translator.empty()) return {};
    return read_config_file(fs::join(fs::parent(c.translator), "vnhook-translate.ini"));
}

} // namespace vnhook::launcher
