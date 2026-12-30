#include "plan.h"

#include "../common/config.h"
#include "../common/http.h"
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

std::string effective_engine(const Game& g, const Settings& s) {
    auto it = g.translate.find("engine");
    if (it != g.translate.end() && (it->second == "llm" || it->second == "libretranslate")) return it->second;
    return s.engine == "libretranslate" ? s.engine : std::string("llm");
}

const char* extra_name(Extra e) { return e == Extra::Learn ? "vnlearn" : "LibreTranslate"; }

bool learn_enabled(const Game& g, const Settings& s) {
    if (g.learn != Toggle::Auto) return g.learn == Toggle::On;
    return s.learn;
}

bool learn_server(const Settings& s, std::string& url, std::string& err) {
    url.clear();
    const size_t b = s.learn_url.find_first_not_of(" \t");
    if (b == std::string::npos) return true;
    std::string text = s.learn_url.substr(b, s.learn_url.find_last_not_of(" \t") - b + 1);
    if (text.find("://") == std::string::npos) {
        const size_t slash = text.find('/');
        const std::string host = text.substr(0, slash);
        const size_t bracket = host.find(']');  // [::1] has colons of its own
        if (host.find(':', bracket == std::string::npos ? 0 : bracket) == std::string::npos)
            text.insert(host.size(), ":8765");
        text = "http://" + text;
    }
    HttpUrl u;
    if (!parse_http_url(text, u, err)) return false;
    if (u.path.back() != '/') u.path += '/';
    url = format_http_url(u);
    return true;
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
    std::string out = command_line;
    for (const std::string flag : {"--api-key ", "--libretranslate-key "}) {
        size_t at = out.find(flag);
        if (at == std::string::npos) continue;
        size_t start = at + flag.size();
        size_t end = start;
        if (end < out.size() && out[end] == '"') {
            end = out.find('"', end + 1);
            end = end == std::string::npos ? out.size() : end + 1;
        } else {
            while (end < out.size() && out[end] != ' ') ++end;
        }
        out = out.substr(0, start) + "****" + out.substr(end);
    }
    return out;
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
    // Joined part by part: a "\\" inside a part is no separator off Windows.
    return windows ? fs::join(fs::join(venv, "Scripts"), "python.exe")
                   : fs::join(fs::join(venv, "bin"), "python");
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
    // LibreTranslate: a server named in Settings, or the one vnhook installs,
    // started with the game. Installing it is the user's choice, never a side
    // effect of playing.
    const std::string engine = effective_engine(g, s);
    const bool libre = engine == "libretranslate";
    std::string libre_url = s.libre_url;
    if (libre && libre_url.empty()) {
        const PySetup ls = libre_setup(in);
        if (!ls.installed) {
            plan.notes.push_back("no translation: LibreTranslate isn't installed (Settings > Translation > "
                                 "Install LibreTranslate)");
            return;
        }
        plan.libre = true;
        plan.libre_port = s.libre_port;
        plan.libre_script = fs::join(ls.data, "vnhook-serve.py");
        plan.libre_run.argv = {ls.python, "-W", "ignore", plan.libre_script, "--host", "127.0.0.1",
                               "--port", std::to_string(s.libre_port), "--load-only", "ja,en"};
        plan.libre_run.cwd = ls.data;
        plan.libre_run.env = ls.env;
        libre_url = "http://127.0.0.1:" + std::to_string(s.libre_port);
    }
    plan.translator = true;
    plan.translate_engine = engine;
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
    // Each engine has its own (vnhook-translate names its default likewise).
    const std::string own_cache = fs::join(cmd.cwd, "cache");
    const std::string suffix = libre ? ".libretranslate.jsonl" : ".jsonl";
    if (!fs::is_dir(own_cache)) {
        const std::string name = profile.empty() ? g.id : fs::stem(profile);
        cmd.argv.push_back("--cache");
        cmd.argv.push_back(fs::join(fs::join(in.data_dir, "cache"), name + suffix));
    } else if (profile.empty()) {
        cmd.argv.push_back("--cache");
        cmd.argv.push_back(fs::join(own_cache, g.id + suffix));
    }
    plan.transcript = fs::join(fs::join(in.data_dir, "logs"), "transcript-" + g.id + "-" + in.timestamp + ".txt");
    cmd.argv.push_back("--out");
    cmd.argv.push_back(plan.transcript);

    if (libre) {
        cmd.argv.insert(cmd.argv.end(), {"--engine", "libretranslate", "--libretranslate", libre_url});
        if (!s.libre_key.empty()) cmd.argv.insert(cmd.argv.end(), {"--libretranslate-key", s.libre_key});
    }
    const std::pair<const char*, const std::string*> shared[] = {
        {"api", &s.api}, {"model", &s.model}, {"api_key", &s.api_key}, {"reasoning_effort", &s.reasoning_effort}};
    for (const auto& kv : shared) {
        if (libre) break;  // the model's settings mean nothing to LibreTranslate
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
        if (libre) break;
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
    std::string why;
    if (!learn_server(s, plan.learn_url, why)) {
        plan.notes.push_back("no vnlearn: its server's address in Settings isn't valid: " + why);
        return;
    }
    if (plan.learn_url.empty() && !learn_command(in, plan.learn_run, why)) {
        plan.notes.push_back("no vnlearn: " + why);
        return;
    }
    plan.learn = true;
    plan.learn_port = s.learn_port;
    plan.learn_profile = g.learn_profile;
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
    auto host_it = installed.find("host");
    plan.hook_host = value_or(g.hook, "host", host_it == installed.end() ? std::string() : host_it->second);
    if (plan.hook_host.empty()) plan.hook_host = kDefaultHost;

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

bool learn_command(const PlanInput& in, sys::Command& cmd, std::string& why) {
    const PySetup ls = learn_setup(in);
    if (!ls.found) {
        why = "its folder wasn't found (set it in Settings)";
        return false;
    }
    // Installing it is the user's choice (Settings > vnlearn), never a side effect of playing.
    if (!ls.installed) {
        why = "it isn't installed (optional: Settings > vnlearn > Install vnlearn)";
        return false;
    }
    // No --open: the launcher opens the page itself, when it should (LearnServer).
    cmd = {};
    cmd.argv = {ls.python, "-m", "vnlearn", "--port", std::to_string(in.settings->learn_port)};
    cmd.cwd = in.components->learn;
    cmd.env = ls.env;
    return true;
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

namespace {

// The steps that make an environment and install its packages (`pip_args`:
// what to install, e.g. {"-r", "requirements.txt"}).
void environment_steps(const PlanInput& in, PySetup& ls, const std::string& cwd,
                       const std::vector<std::string>& pip_args) {
    auto step = [&](PyStep::Kind kind, const char* what, std::vector<std::string> argv) {
        PyStep st{kind, what, {}};
        st.cmd.argv = std::move(argv);
        st.cmd.cwd = cwd;
        st.cmd.env = ls.env;
        ls.steps.push_back(std::move(st));
    };
    ls.marker = fs::join(ls.venv, ".vnhook-packages");
    if (!fs::is_file(ls.python)) {
        const char* what = "Making its Python environment";
        if (!in.uv.empty()) {
            // A Python found (or chosen in Settings) is used; otherwise uv
            // finds or downloads one. "py -3" means nothing to uv.
            const std::string want = in.python.size() == 1 ? in.python[0]
                                                           : ">=" + std::to_string(kPythonMajor) + "." +
                                                                 std::to_string(kPythonMinor);
            step(PyStep::MakeEnvironment, what, {in.uv, "venv", "--python", want, ls.venv});
        } else if (!in.python.empty()) {
            std::vector<std::string> argv = in.python;
            argv.insert(argv.end(), {"-m", "venv", ls.venv});
            step(PyStep::MakeEnvironment, what, std::move(argv));
        } else {
            ls.needs_python = true;
        }
    }
    if (!fs::is_file(ls.marker)) {
        const char* what = "Installing its Python packages";
        std::vector<std::string> argv = in.uv.empty() ? std::vector<std::string>{ls.python, "-m", "pip", "install"}
                                                      : std::vector<std::string>{in.uv, "pip", "install", "--python", ls.python};
        argv.insert(argv.end(), pip_args.begin(), pip_args.end());
        step(PyStep::Packages, what, std::move(argv));
    }
}

void data_step(PySetup& ls, const char* what, std::vector<std::string> argv, const std::string& cwd) {
    PyStep st{PyStep::Data, what, {}};
    st.cmd.argv = std::move(argv);
    st.cmd.cwd = cwd;
    st.cmd.env = ls.env;
    ls.steps.push_back(std::move(st));
}

} // namespace

PySetup learn_setup(const PlanInput& in) {
    const Components& c = *in.components;
    PySetup ls;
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

    if (!ls.dev) environment_steps(in, ls, c.learn, {"-r", fs::join(c.learn, "requirements.txt")});
    if (!fs::is_file(fs::join(ls.data, "jmdict.db")))
        data_step(ls, "Downloading its dictionaries", {ls.python, "-m", "vnlearn", "setup"}, c.learn);
    ls.installed = ls.steps.empty() && !ls.needs_python;
    return ls;
}

PySetup libre_setup(const PlanInput& in) {
    PySetup ls;
    ls.found = true;  // it comes from PyPI
    const std::string own = fs::join(in.data_dir, "libretranslate");
    ls.venv = fs::join(own, "venv");
    ls.data = own;
    ls.python = venv_python(ls.venv, in.windows);
    // Argos Translate (LibreTranslate's engine) keeps its models, and the
    // sentence splitter's, under XDG_DATA_HOME, on every system.
    const std::string share = fs::join(own, "share");
    ls.env = {{"PYTHONUTF8", "1"},
              {"PYTHONUNBUFFERED", "1"},
              {"XDG_DATA_HOME", share},
              {"XDG_CACHE_HOME", fs::join(own, "cache")},
              {"XDG_CONFIG_HOME", fs::join(own, "config")}};

    environment_steps(in, ls, in.data_dir, {kLibrePackage});
    const std::string argos = fs::join(share, "argos-translate");
    const bool models = fs::is_dir(fs::join(fs::join(argos, "packages"), "ja_en")) &&
                        fs::is_file(fs::join(fs::join(argos, "minisbd"), "ja.onnx"));
    if (!models) {
        // What LibreTranslate does when it first starts, for Japanese and
        // English only, so that starting it later needs no network. It gets
        // the sentence splitter's models only along with the first two
        // language models: asking again finishes an installation stopped
        // halfway (files already there aren't downloaded again).
        data_step(ls, "Downloading its Japanese and English models",
                  {ls.python, "-c",
                   "import argostranslate.sbd, libretranslate.init as i; from minisbd.models import download_models; "
                   "i.check_and_install_models(load_only_lang_codes=['ja', 'en']); "
                   "download_models(['ja', 'en'])"},
                  in.data_dir);
    }
    ls.installed = ls.steps.empty() && !ls.needs_python;
    return ls;
}

const char* libre_serve_script() {
    return R"(# Starts LibreTranslate for vnhook-launcher, which writes this file each time.
#
# Argos Translate, LibreTranslate's engine, decodes with length_penalty=0.2, so
# beam search favours short translations: lines lose their ends, and a line
# with a name the glossary keeps often comes back as the name alone
# (六花ちゃん、待って！ -> "Rikka"). CTranslate2's own default, 1.0, keeps
# whole sentences. Argos also logs every line it translates.
import logging
import sys

import ctranslate2

_Translator = ctranslate2.Translator


class Translator:
    def __init__(self, *args, **kwargs):
        self._translator = _Translator(*args, **kwargs)

    def translate_batch(self, *args, **kwargs):
        kwargs["length_penalty"] = 1.0
        return self._translator.translate_batch(*args, **kwargs)

    def __getattr__(self, name):
        return getattr(self._translator, name)


ctranslate2.Translator = Translator

import argostranslate.utils

argostranslate.utils.logger.setLevel(logging.WARNING)

from libretranslate.main import main

sys.exit(main())
)";
}

PySetup extra_setup(Extra e, const PlanInput& in) {
    return e == Extra::Learn ? learn_setup(in) : libre_setup(in);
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
    return major > kPythonMajor || (major == kPythonMajor && minor >= kPythonMinor);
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
