#include "hook_main.h"

#include "../common/config.h"
#include "../common/json.h"
#include "../common/rosetta_wow64.h"
#include "callhook.h"
#include "frame_limit.h"
#include "log.h"
#include "overlay.h"
#include "overlay_renderer.h"
#include "platform.h"
#include "server.h"
#if VNHOOK_X64
#  include "luca.h"
#else
#  include "aokana.h"
#  include "kirikiri.h"
#  include "mono.h"
#  include "pal.h"
#  include "siglus.h"
#endif

namespace vnhook {

namespace {

std::string json_array(const std::vector<std::string>& items) {
    std::string out = "[";
    for (size_t i = 0; i < items.size(); ++i) {
        if (i) out += ',';
        json_escape(out, items[i]);
    }
    return out + "]";
}

// {"type":"translation","seq":N,"name":"...","text":"..."} from a translator.
void on_client_message(const std::string& line) {
    Json msg;
    if (!json_parse(line, msg) || msg.get_string("type") != "translation") return;
    overlay_model().on_translation(static_cast<int64_t>(msg.get_number("seq", -1)), msg.get_string("name"),
                                   msg.get_string("text"));
}

} // namespace

void hook_main() {
    const std::string dir = plat::self_dir();
    const std::string module = plat::main_module_name();
    log_open(dir + "vnhook.log");
    log_line("loaded into " + module);
#if !VNHOOK_X64
    // Before any hook writes code: under Wine on Rosetta 2 a write to code
    // that has run can crash the game (src/common/rosetta_wow64.h).
    const rosetta_wow64::Result fix = rosetta_wow64::apply();
    if (fix.outcome != rosetta_wow64::Outcome::NotNeeded) log_line("Rosetta 2 fix: " + fix.message);
#endif

    // vnhook.ini next to the DLL, then the settings vnhook-inject --config
    // left for this process (the launcher's per-game ones), then environment
    // variables.
    auto cfg = read_config_file(dir + "vnhook.ini");
    const std::string session = plat::session_config_path();
    if (!session.empty()) {
        const auto overrides = read_config_file(session);
        if (!overrides.empty()) {
            for (const auto& kv : overrides) cfg[kv.first] = kv.second;
            log_line("settings from " + session);
        }
        // Read once: a later process that gets this pid must not inherit them.
        plat::remove_file(session);
    }
    std::string host = cfg.count("host") ? cfg["host"] : kDefaultHost;
    uint16_t port = parse_port(cfg["port"], kDefaultPort);
    std::string env_host = plat::get_env("VNHOOK_HOST");
    if (!env_host.empty()) host = env_host;
    port = parse_port(plat::get_env("VNHOOK_PORT"), port);
    const OverlayStyle style =
        parse_overlay_style(cfg["overlay"], cfg["overlay_font"], cfg["overlay_font_ja"], cfg["overlay_font_size"],
                            cfg["overlay_width"], cfg["overlay_anchor"], cfg["overlay_y"], cfg["overlay_opacity"],
                            cfg["overlay_toggle_key"]);
    const bool y_configured = !cfg["overlay_y"].empty();

    const int frame_limit = parse_frame_limit(cfg["frame_limit"]);

    // Leaked on purpose: hooks may fire until the process exits.
    auto* out = new Broadcaster();
    auto set_hello = [out, module](const InstallReport& rep) {
        out->set_hello(JsonObjectWriter()
                           .str("type", "hello")
                           .num("protocol", kProtocolVersion)
                           .str("engine", rep.engine)
                           .str("module", module)
                           .raw("hooks", json_array(rep.installed))
                           .raw("errors", json_array(rep.errors))
                           .line());
    };
    auto finish = [set_hello, style, y_configured, frame_limit](InstallReport rep) {
        // The overlay and the frame limiter share the Present hook.
        if ((style.enabled || frame_limit > 0) && (rep.d3d_device_slot || rep.dxgi)) {
            OverlayStyle game_style = style;
            if (!y_configured && rep.overlay_y > 0) game_style.y = rep.overlay_y;
            std::string err;
#if VNHOOK_X64
            const bool started = start_dxgi_overlay_renderer(game_style, frame_limit, err);
#else
            const bool started = rep.d3d_device_slot
                                     ? start_overlay_renderer(rep.d3d_device_slot, game_style, frame_limit, err)
                                     : start_dxgi_overlay_renderer(game_style, frame_limit, err);
#endif
            if (started) {
                if (style.enabled) rep.installed.push_back("overlay");
                if (frame_limit > 0) log_line("frame limit: " + std::to_string(frame_limit) + " fps");
            } else {
                rep.errors.push_back("overlay: " + err);
            }
        }
        for (const auto& h : rep.installed) log_line("hooked " + h);
        for (const auto& e : rep.errors) log_line("error: " + e);
        set_hello(rep);
    };

#if VNHOOK_X64
    {
        // Summer Pockets REFLECTION BLUE, the only 64-bit game so far. Installed
        // once Steam's DRM has unpacked the game's code.
        InstallReport pending;
        pending.engine = "LUCA System";
        pending.errors.push_back("hooks not installed yet: waiting for the game's code");
        set_hello(pending);
        install_luca_hooks(*out, parse_official_overlay(cfg["overlay_language"]), finish);
    }
#else
    if (is_kirikiri()) {
        // Installed from the game's main thread once its scripts run.
        InstallReport pending;
        pending.engine = "KiriKiri";
        pending.errors.push_back("hooks not installed yet: waiting for the game's scripts");
        set_hello(pending);
        install_kirikiri_hooks(*out, parse_kag_config(cfg["kag_name"], cfg["kag_noname"], cfg["kag_choice"]), finish);
    } else if (mono::is_unity_player()) {
        // Installed from the game's main thread once its scripts are loaded.
        InstallReport pending;
        pending.engine = "Aokana";
        pending.errors.push_back("hooks not installed yet: waiting for the game's scripts");
        set_hello(pending);
        install_aokana_hooks(*out, parse_official_overlay(cfg["overlay_language"]), finish);
    } else if (is_pal()) {
        // Koi x Shin Ai Kanojo. The overlay waits for Pal.dll to start.
        InstallReport pending;
        pending.engine = "PAL";
        pending.errors.push_back("hooks not installed yet: waiting for Pal.dll");
        set_hello(pending);
        install_pal_hooks(*out, finish);
    } else {
        finish(install_siglus_hooks(*out));
    }
#endif
    out->set_message_handler(on_client_message);

    std::string err;
    if (!out->serve(host, port, err)) log_line("server stopped: " + err);
}

} // namespace vnhook
