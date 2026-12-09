#include "plan.h"

#include "../common/config.h"
#include "fs.h"
#include "gameinfo.h"
#include "presets.h"
#include "steam.h"

namespace vnhook::launcher {

bool translator_enabled(const Game& g) {
    if (g.translator != Toggle::Auto) return g.translator == Toggle::On;
    const Preset* p = find_preset(g.preset);
    return !(p && p->official_english);
}

bool learn_enabled(const Game& g, const Settings& s) {
    if (g.learn != Toggle::Auto) return g.learn == Toggle::On;
    return s.learn;
}

int game_bits(const Game& g) {
    if (g.bits == 32 || g.bits == 64) return g.bits;
    if (int b = pe_bits(g.exe)) return b;
    if (const Preset* p = find_preset(g.preset)) return p->bits;
    return 32;
}

StartMode effective_start(const Game& g) {
    if (g.start != StartMode::Auto) return g.start;
    return g.source == Source::Steam && g.steam_app ? StartMode::Attach : StartMode::Launch;
}

std::vector<std::string> split_args(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    bool quoted = false, any = false;
    for (char c : s) {
        if (c == '"') {
            quoted = !quoted;
            any = true;
        } else if ((c == ' ' || c == '\t') && !quoted) {
            if (any) out.push_back(cur);
            cur.clear();
            any = false;
        } else {
            cur += c;
            any = true;
        }
    }
    if (any) out.push_back(cur);
    return out;
}

std::string to_wine_path(const std::string& unix_path, const std::string& prefix) {
    if (unix_path.empty() || unix_path[0] != '/') return unix_path;  // already a Windows path
    std::string rest;
    std::string drive = "Z:";
    const std::string drive_c = prefix.empty() ? std::string() : fs::join(prefix, "drive_c");
    if (!drive_c.empty() && unix_path.compare(0, drive_c.size(), drive_c) == 0 &&
        (unix_path.size() == drive_c.size() || unix_path[drive_c.size()] == '/')) {
        drive = "C:";
        rest = unix_path.substr(drive_c.size());
    } else {
        rest = unix_path;
    }
    if (rest.empty()) rest = "/";
    for (char& c : rest) {
        if (c == '/') c = '\\';
    }
    return drive + rest;
}

std::string redact(const std::string& command_line) {
    const std::string flag = "--api-key ";
    size_t at = command_line.find(flag);
    if (at == std::string::npos) return command_line;
    size_t start = at + flag.size();
    size_t end = start;
    if (end < command_line.size() && command_line[end] == '"') {
        end = command_line.find('"', end + 1);
        end = end == std::string::npos ? command_line.size() : end + 1;
    } else {
        while (end < command_line.size() && command_line[end] != ' ') ++end;
    }
    return command_line.substr(0, start) + "****" + command_line.substr(end);
}

namespace {

std::string value_or(const std::map<std::string, std::string>& m, const std::string& key, const std::string& def) {
    auto it = m.find(key);
    return it != m.end() && !it->second.empty() ? it->second : def;
}

struct WineSetup {
    bool on = false;
    std::string wine, prefix;
    std::string error;
};

// The wine of the Proton that made a Steam game's prefix: the prefix's
// config_info names Proton's files/ folder (".../Proton 9.0/files/share/fonts/").
std::string proton_wine(const std::string& compatdata_app) {
    std::string text;
    if (!fs::read_file(fs::join(compatdata_app, "config_info"), text)) return {};
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        const std::string line = text.substr(pos, end - pos);
        size_t at = line.find("/files/");
        if (at == std::string::npos) at = line.find("\\files\\");
        if (at != std::string::npos) {
            for (const char* name : {"files/bin/wine", "files/bin/wine64"}) {
                const std::string wine = fs::join(line.substr(0, at), name);
                if (fs::is_file(wine)) return wine;
            }
        }
        pos = end + 1;
    }
    return {};
}

WineSetup wine_setup(const PlanInput& in) {
    WineSetup w;
    if (in.windows) return w;
    const Game& g = *in.game;
    const Settings& s = *in.settings;
    w.on = true;
    w.wine = !g.wine.empty() ? g.wine : s.wine;
    w.prefix = g.wineprefix;
    if (w.prefix.empty() && g.source == Source::Steam && g.steam_app) {
        // Proton keeps each Steam game in its own prefix. Only Proton's own
        // wine may touch it: another version would update the prefix under it.
        const std::string app = fs::join(fs::parent(fs::parent(g.dir)), "compatdata/" + std::to_string(g.steam_app));
        const std::string pfx = fs::join(app, "pfx");
        if (fs::is_dir(pfx)) {
            w.prefix = pfx;
            if (g.wine.empty()) w.wine = proton_wine(app);
            if (w.wine.empty())
                w.error = "Steam runs this game with Proton, and its Proton wasn't found: set the game's Wine "
                          "program (Game tab) to the wine of the Proton it uses, .../Proton <version>/files/bin/wine.";
        }
    }
    if (w.wine.empty() && w.error.empty()) w.wine = "wine";
    if (w.prefix.empty()) w.prefix = s.wineprefix;
    return w;
}

// vnhook-inject with `args`, run directly or through Wine.
sys::Command injector(const PlanInput& in, const std::string& hook_dir, const std::vector<std::string>& args) {
    const WineSetup w = wine_setup(in);
    sys::Command cmd;
    if (w.on) {
        cmd.argv = {w.wine, injector_in(hook_dir)};
        if (!w.prefix.empty()) cmd.env.emplace_back("WINEPREFIX", w.prefix);
        cmd.env.emplace_back("WINEDEBUG", "-all");
    } else {
        cmd.argv = {injector_in(hook_dir)};
    }
    cmd.argv.insert(cmd.argv.end(), args.begin(), args.end());
    cmd.cwd = hook_dir;
    // The injector may start the game: stopping the injector must not stop it.
    cmd.stop_children = false;
    return cmd;
}

std::string program_path_for_injector(const PlanInput& in, const std::string& path) {
    return in.windows ? path : to_wine_path(path, wine_setup(in).prefix);
}

std::string venv_python(const std::string& venv, bool windows) {
    return windows ? fs::join(venv, "Scripts\\python.exe") : fs::join(venv, "bin/python");
}

void plan_translator(const PlanInput& in, Plan& plan) {
    const Game& g = *in.game;
    const Settings& s = *in.settings;
    const Components& c = *in.components;
    if (!translator_enabled(g)) return;
    if (c.translator.empty() || !fs::is_file(c.translator)) {
        plan.notes.push_back("no translator: vnhook-translate wasn't found (set it in Settings)");
        return;
    }
    plan.translator = true;
    sys::Command& cmd = plan.translate;
    cmd.argv = {c.translator};
    cmd.cwd = fs::parent(c.translator);
    if (!s.translate_config.empty()) {
        cmd.argv.push_back("--config");
        cmd.argv.push_back(s.translate_config);
    }
    std::string profile = g.translate_profile;
    if (!profile.empty() && profile.find_first_of("/\\") == std::string::npos) profile = fs::join(c.profiles, profile);
    if (!profile.empty() && !fs::is_file(profile)) {
        plan.notes.push_back("translation profile not found, using the generic one: " + profile);
        profile.clear();
    }
    // Always say which: "" is the generic prompt, not the profile line of
    // vnhook-translate.ini (another game's).
    cmd.argv.push_back("--profile");
    cmd.argv.push_back(profile);
    // A translator installed somewhere writable keeps its cache next to it
    // (a source build does), named after the profile; a packaged one keeps it
    // in the data folder. A game without a profile gets a cache of its own.
    const std::string own_cache = fs::join(cmd.cwd, "cache");
    if (!fs::is_dir(own_cache)) {
        const std::string name = profile.empty() ? g.id : fs::stem(profile);
        cmd.argv.push_back("--cache");
        cmd.argv.push_back(fs::join(fs::join(in.data_dir, "cache"), name + ".jsonl"));
    } else if (profile.empty()) {
        cmd.argv.push_back("--cache");
        cmd.argv.push_back(fs::join(own_cache, g.id + ".jsonl"));
    }
    plan.transcript = fs::join(fs::join(in.data_dir, "logs"), "transcript-" + g.id + "-" + in.timestamp + ".txt");
    cmd.argv.push_back("--out");
    cmd.argv.push_back(plan.transcript);

    const std::pair<const char*, const std::string*> shared[] = {
        {"api", &s.api}, {"model", &s.model}, {"api_key", &s.api_key}, {"reasoning_effort", &s.reasoning_effort}};
    for (const auto& kv : shared) {
        const std::string v = value_or(g.translate, kv.first, *kv.second);
        if (v.empty()) continue;
        std::string flag = std::string("--") + kv.first;
        for (char& ch : flag) {
            if (ch == '_') ch = '-';
        }
        cmd.argv.push_back(flag);
        cmd.argv.push_back(v);
    }
    for (const char* key : {"context", "temperature", "top_p", "top_k", "max_tokens"}) {
        const std::string v = value_or(g.translate, key, "");
        if (v.empty()) continue;
        std::string flag = std::string("--") + key;
        for (char& ch : flag) {
            if (ch == '_') ch = '-';
        }
        cmd.argv.push_back(flag);
        cmd.argv.push_back(v);
    }
    if (value_or(g.translate, "clipboard", "0") == "1") cmd.argv.push_back("--clipboard");
    if (value_or(g.translate, "overlay", "1") == "0") cmd.argv.push_back("--no-overlay");
    if (plan.hook_port != kDefaultPort) {
        cmd.argv.push_back("--port");
        cmd.argv.push_back(std::to_string(plan.hook_port));
    }
}

void plan_learn(const PlanInput& in, Plan& plan) {
    const Game& g = *in.game;
    const Settings& s = *in.settings;
    if (!learn_enabled(g, s)) return;
    const LearnSetup ls = learn_setup(in);
    if (!ls.found) {
        plan.notes.push_back("no vnlearn: its folder wasn't found (set it in Settings)");
        return;
    }
    // Installing it is the user's choice (Settings > vnlearn), never a side effect of playing.
    if (!ls.installed) {
        plan.notes.push_back("no vnlearn: it isn't installed (optional: Settings > vnlearn > Install vnlearn)");
        return;
    }
    plan.learn = true;
    plan.learn_port = s.learn_port;
    plan.learn_profile = g.learn_profile;
    plan.learn_run.argv = {ls.python, "-m", "vnlearn", "--port", std::to_string(s.learn_port)};
    if (s.learn_open) plan.learn_run.argv.push_back("--open");
    plan.learn_run.cwd = in.components->learn;
    plan.learn_run.env = ls.env;
}

} // namespace

Plan make_plan(const PlanInput& in) {
    Plan plan;
    const Game& g = *in.game;
    const Components& c = *in.components;

    plan.program = fs::file_name(g.exe);
    plan.bits = game_bits(g);
    plan.hook_dir = c.hook(plan.bits);
    const StartMode mode = effective_start(g);

    if (g.exe.empty()) {
        plan.errors.push_back("Choose the game's program on the Game tab.");
    } else if (!fs::is_file(g.exe)) {
        plan.errors.push_back("The game's program isn't there: " + g.exe);
    }
    if (!is_hook_dir(plan.hook_dir, plan.bits)) {
        plan.errors.push_back(std::string("The ") + (plan.bits == 64 ? "64" : "32") +
                              "-bit hook (vnhook.dll and vnhook-inject.exe) wasn't found. Set its folder in Settings.");
    }
    if (mode == StartMode::Attach && g.source == Source::Steam && !g.steam_app)
        plan.errors.push_back("This game has no Steam app id.");
    if (!in.windows) {
        const WineSetup w = wine_setup(in);
        if (!w.error.empty()) plan.errors.push_back(w.error);
    }

    const auto installed = installed_hook_settings(plan.hook_dir);
    auto port_it = installed.find("port");
    plan.hook_port = parse_port(port_it == installed.end() ? std::string() : port_it->second, kDefaultPort);
    plan.hook_port = parse_port(value_or(g.hook, "port", ""), plan.hook_port);

    // The game's hook settings.
    std::string text;
    for (const auto& kv : g.hook) {
        if (!kv.second.empty()) text += kv.first + " = " + kv.second + "\n";
    }
    if (!text.empty()) {
        plan.hook_settings = "# vnhook settings for " + g.title + ", from vnhook-launcher's library\n" + text;
        plan.hook_settings_path = fs::join(fs::join(in.data_dir, "sessions"), g.id + ".ini");
    }

    std::vector<std::string> args;
    if (!plan.hook_settings_path.empty()) {
        args.push_back("--config");
        args.push_back(program_path_for_injector(in, plan.hook_settings_path));
    }
    args.push_back("--watch");
    if (mode == StartMode::Attach) {
        args.insert(args.end(), {"--name", plan.program, "--wait", "--wait-window"});
        if (g.source == Source::Steam && g.steam_app) {
            plan.steam_url = steam_run_url(g.steam_app);
        } else {
            plan.start_game = true;
            if (in.windows) {
                plan.game.argv = {g.exe};
            } else {
                const WineSetup w = wine_setup(in);
                plan.game.argv = {w.wine, g.exe};
                if (!w.prefix.empty()) plan.game.env.emplace_back("WINEPREFIX", w.prefix);
                plan.game.env.emplace_back("WINEDEBUG", "-all");
            }
            for (auto& a : split_args(g.args)) plan.game.argv.push_back(a);
            plan.game.cwd = fs::parent(g.exe);
        }
    } else {
        args.insert(args.end(), {"--attach-if-running", "--launch", program_path_for_injector(in, g.exe)});
        for (auto& a : split_args(g.args)) args.push_back(a);
    }
    plan.inject = injector(in, plan.hook_dir, args);

    plan_translator(in, plan);
    plan_learn(in, plan);
    return plan;
}

sys::Command inject_command_for_pid(const PlanInput& in, const Plan& plan, int bits, long pid) {
    std::vector<std::string> args;
    if (!plan.hook_settings_path.empty()) {
        args.push_back("--config");
        args.push_back(program_path_for_injector(in, plan.hook_settings_path));
    }
    args.insert(args.end(), {"--watch", "--pid", std::to_string(pid)});
    return injector(in, in.components->hook(bits), args);
}

LearnSetup learn_setup(const PlanInput& in) {
    const Components& c = *in.components;
    LearnSetup ls;
    ls.found = is_learn_dir(c.learn);
    if (!ls.found) return ls;

    // A source checkout set up by hand (learn/.venv) is used as it is; otherwise
    // vnlearn's environment and data live in the launcher's data folder.
    const std::string dev_venv = fs::join(c.learn, ".venv");
    ls.dev = fs::is_file(venv_python(dev_venv, in.windows));
    const std::string own = fs::join(in.data_dir, "vnlearn");
    ls.venv = ls.dev ? dev_venv : fs::join(own, "venv");
    ls.data = ls.dev ? fs::join(c.learn, "data") : fs::join(own, "data");
    ls.python = venv_python(ls.venv, in.windows);
    ls.env = {{"PYTHONUTF8", "1"}};
    if (!ls.dev) ls.env.emplace_back("VNLEARN_DATA", ls.data);

    auto step = [&](LearnStep::Kind kind, const char* what, std::vector<std::string> argv) {
        LearnStep st{kind, what, {}};
        st.cmd.argv = std::move(argv);
        st.cmd.cwd = c.learn;
        st.cmd.env = ls.env;
        ls.steps.push_back(std::move(st));
    };
    const std::string requirements = fs::join(c.learn, "requirements.txt");
    if (!ls.dev) {
        ls.marker = fs::join(ls.venv, ".vnhook-packages");
        if (!fs::is_file(ls.python)) {
            const char* what = "Making its Python environment";
            if (!in.uv.empty()) {
                // A Python found (or chosen in Settings) is used; otherwise uv
                // finds or downloads one. "py -3" means nothing to uv.
                const std::string want = in.python.size() == 1 ? in.python[0] : std::string(">=3.11");
                step(LearnStep::MakeEnvironment, what, {in.uv, "venv", "--python", want, ls.venv});
            } else if (!in.python.empty()) {
                std::vector<std::string> argv = in.python;
                argv.insert(argv.end(), {"-m", "venv", ls.venv});
                step(LearnStep::MakeEnvironment, what, std::move(argv));
            } else {
                ls.needs_python = true;
            }
        }
        if (!fs::is_file(ls.marker)) {
            const char* what = "Installing its Python packages";
            if (!in.uv.empty())
                step(LearnStep::Packages, what, {in.uv, "pip", "install", "--python", ls.python, "-r", requirements});
            else
                step(LearnStep::Packages, what, {ls.python, "-m", "pip", "install", "-r", requirements});
        }
    }
    if (!fs::is_file(fs::join(ls.data, "jmdict.db")))
        step(LearnStep::Dictionaries, "Downloading its dictionaries", {ls.python, "-m", "vnlearn", "setup"});
    ls.installed = ls.steps.empty() && !ls.needs_python;
    return ls;
}

bool parse_python_version(const std::string& text, int& major, int& minor, int& patch) {
    size_t i = text.find_first_of("0123456789");
    if (i == std::string::npos) return false;
    int parts[3] = {0, 0, 0};
    int n = 0;
    while (n < 3 && i < text.size() && text[i] >= '0' && text[i] <= '9') {
        int v = 0;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') v = v * 10 + (text[i++] - '0');
        parts[n++] = v;
        if (i < text.size() && text[i] == '.') ++i;
        else break;
    }
    if (n < 2) return false;
    major = parts[0];
    minor = parts[1];
    patch = parts[2];
    return true;
}

bool python_new_enough(int major, int minor) {
    return major > kLearnPythonMajor || (major == kLearnPythonMajor && minor >= kLearnPythonMinor);
}

std::vector<std::vector<std::string>> python_candidates(const Settings& s, bool windows) {
    if (!s.python.empty()) return {split_args(s.python)};
    if (windows) return {{"python"}, {"py", "-3"}, {"python3"}};
    // Versioned names first: distributions keep an older python3 and install
    // newer ones beside it, and macOS's /usr/bin/python3 may be the stand-in
    // that offers to install Apple's developer tools.
    return {{"python3.15"}, {"python3.14"}, {"python3.13"}, {"python3.12"}, {"python3.11"}, {"python3"}, {"python"}};
}

} // namespace vnhook::launcher
