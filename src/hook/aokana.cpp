// How Aokana shows text (Steam version: Unity 2018.2 with its legacy Mono
// runtime; read from Assembly-CSharp.dll):
//
// The script (scripts/merge/*.bs5 in the game's .dat archives) holds every
// line in all four languages:
//   ␂【Girl】：...I need to go now.␂【女の子】：「……そろそろ、行かなきゃ」␂…
// ScriptAokana.DoText splits off the speakers and passes the text and the
// names, each still "en␂ja␂cn␂tc", to UIAdv.ShowText, which displays the part
// for EngineMain.lang. Lines restored from the history or a save reach
// ShowText too, with UIAdv.prepTextTags' display tweaks already applied. A
// menu shows its prompt through ShowText, then calls
// AdvChoice.ShowMenu(List<string>[] options per language, menu id).
//
// The hook finds both methods through Mono's embedding API (mono.h), has them
// compiled if the game hasn't run them yet, and hooks their entries
// (callhook.h). That happens on the game's main thread, the only one that
// runs them, so the patch can't race with the game.
#include "aokana.h"

#include <chrono>
#include <cstdio>
#include <thread>
#include <vector>

#include "../common/json.h"
#include "../common/utf.h"
#include "aokana_text.h"
#include "callhook.h"
#include "log.h"
#include "mono.h"
#include "overlay.h"
#include "platform.h"
#include "server.h"

namespace vnhook {

namespace {

constexpr const char* kAssembly = "Assembly-CSharp";
constexpr int kRuntimeTries = 120;  // 60 s for the game to start its runtime
constexpr int kWaitLoggedAfter = 120;

Broadcaster* g_out = nullptr;
mono::Runtime g_mono;
OfficialOverlay g_overlay = OfficialOverlay::Auto;

// Located at install time. Offsets are -1 when a field is missing.
uint8_t* g_statics = nullptr;              // EngineMain's static fields
int32_t g_engine = -1, g_lang = -1;        // static EngineMain.engine, EngineMain.lang
int32_t g_actscr = -1;                     // EngineMain.actscr: the running ScriptAokana
int32_t g_scr_name = -1, g_scr_line = -1;  // ScriptAokana.scrName, scrExecLine (1-based)

// Main-thread state: the hooked methods run nowhere else.
int64_t g_seq = 0;
int64_t g_text_seq = -1;
std::string g_text_ja;                        // the line on screen
int32_t g_list_items = -1, g_list_size = -1;  // List<string>._items, ._size

template <class T>
T field(const uint8_t* object, int32_t offset) {
    return *reinterpret_cast<const T*>(object + offset);
}

const void* arg_ptr(const Regs* r, int k) {
    return reinterpret_cast<const void*>(static_cast<uintptr_t>(entry_arg(r, k)));
}

std::string hex(const void* p) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned>(reinterpret_cast<uintptr_t>(p)));
    return buf;
}

AokanaLang shown_language() {
    if (!g_statics || g_lang < 0) return AokanaLang::Japanese;
    const int32_t v = field<int32_t>(g_statics, g_lang);
    return v >= 0 && v <= 3 ? static_cast<AokanaLang>(v) : AokanaLang::English;
}

bool overlay_in_english() {
    switch (g_overlay) {
    case OfficialOverlay::English: return true;
    case OfficialOverlay::Japanese: return false;
    default: return shown_language() == AokanaLang::Japanese;
    }
}

void script_position(std::string& storage, int64_t& line) {
    if (!g_statics || g_engine < 0 || g_actscr < 0) return;
    const auto* engine = field<const uint8_t*>(g_statics, g_engine);
    const auto* scr = engine ? field<const uint8_t*>(engine, g_actscr) : nullptr;
    if (!scr) return;
    if (g_scr_name >= 0) storage = utf16_to_utf8(g_mono.string_value(field<const void*>(scr, g_scr_name)));
    if (g_scr_line >= 0) line = field<int32_t>(scr, g_scr_line);
}

std::vector<std::u16string> list_strings(const void* list) {
    std::vector<std::u16string> out;
    if (!list) return out;
    if (g_list_items < 0 || g_list_size < 0) {
        g_list_items = g_mono.object_field_offset(list, "_items");
        g_list_size = g_mono.object_field_offset(list, "_size");
        if (g_list_items < 0 || g_list_size < 0) return out;
    }
    const auto* p = static_cast<const uint8_t*>(list);
    const int32_t size = field<int32_t>(p, g_list_size);
    uint32_t capacity = 0;
    void* const* items = g_mono.array_items(field<const void*>(p, g_list_items), capacity);
    if (!items || size < 0 || static_cast<uint32_t>(size) > capacity) return out;
    for (int32_t i = 0; i < size; ++i) out.push_back(g_mono.string_value(items[i]));
    return out;
}

// UIAdv.ShowText(string txin, string dispnamein, bool updateonly)
void VNHOOK_HANDLER on_show_text(void*, Regs* r) {
    try {
        const std::u16string text = g_mono.string_value(arg_ptr(r, 1));
        const std::u16string name = g_mono.string_value(arg_ptr(r, 2));
        const bool update_only = (entry_arg(r, 3) & 0xFF) != 0;
        const std::string ja = aokana_clean(aokana_part(text, AokanaLang::Japanese));
        const std::string en = aokana_clean(aokana_part(text, AokanaLang::English));
        const std::string name_ja = aokana_clean(aokana_part(name, AokanaLang::Japanese));
        const std::string name_en = aokana_clean(aokana_part(name, AokanaLang::English));
        const bool english = overlay_in_english();
        if (update_only) {
            // The line on screen again, e.g. after a language switch in the settings.
            if (ja == g_text_ja) overlay_model().on_translation(g_text_seq, english ? name_en : name_ja, english ? en : ja);
            return;
        }
        if (ja.empty() && en.empty()) return;
        g_text_ja = ja;
        g_text_seq = ++g_seq;
        overlay_model().on_text(g_seq);
        overlay_model().on_translation(g_seq, english ? name_en : name_ja, english ? en : ja);

        std::string storage;
        int64_t line = -1;
        script_position(storage, line);
        JsonObjectWriter w;
        w.str("type", "text").num("seq", g_seq).num("scene", -1).num("line", line).str("storage", storage);
        w.str("name", name_ja).str("text", ja);
        w.raw("official", JsonObjectWriter().str("lang", "en").str("name", name_en).str("text", en).text());
        g_out->publish(w.line(), true);
    } catch (...) {
    }
}

// AdvChoice.ShowMenu(List<string>[] mplist, string id): the options, per language.
void VNHOOK_HANDLER on_show_menu(void*, Regs* r) {
    try {
        uint32_t n = 0;
        void* const* lists = g_mono.array_items(arg_ptr(r, 1), n);
        if (!lists || n == 0) return;
        const std::vector<std::u16string> en = list_strings(lists[0]);
        const std::vector<std::u16string> ja = list_strings(lists[n > 1 ? 1 : 0]);
        const bool english = overlay_in_english();
        for (size_t i = 0; i < ja.size(); ++i) {
            const std::string text_ja = aokana_clean(ja[i]);
            const std::string text_en = i < en.size() ? aokana_clean(en[i]) : std::string();
            ++g_seq;
            overlay_model().on_choice(g_seq, static_cast<int64_t>(i));
            overlay_model().on_translation(g_seq, "", english ? text_en : text_ja);
            JsonObjectWriter w;
            w.str("type", "choice").num("seq", g_seq).num("index", static_cast<int64_t>(i)).str("text", text_ja);
            w.raw("official", JsonObjectWriter().str("lang", "en").str("text", text_en).text());
            g_out->publish(w.line());
        }
    } catch (...) {
    }
}

void hook(uint8_t* code, CallHookFn fn, const char* id, InstallReport& rep) {
    bool took_over = false;
    std::string err;
    if (!hook_entry(code, fn, nullptr, took_over, err)) {
        rep.errors.push_back(std::string(id) + ": " + err);
        return;
    }
    if (took_over) log_line(std::string(id) + ": took over the hook of an earlier vnhook copy");
    rep.installed.push_back(std::string(id) + "@" + hex(code));
}

struct InstallCall {
    InstallReport* rep;
    bool done = false;  // installed, or failed for good
};

void install_on_main(void* p) {
    auto* call = static_cast<InstallCall*>(p);
    InstallReport& rep = *call->rep;
    void* image = g_mono.image(kAssembly);
    if (!image) return;  // the game's scripts are still loading
    call->done = true;
    void* adv = g_mono.find_class(image, "", "UIAdv");
    void* choice = g_mono.find_class(image, "", "AdvChoice");
    void* engine = g_mono.find_class(image, "", "EngineMain");
    void* script = g_mono.find_class(image, "", "ScriptAokana");
    if (!adv || !engine || !script) {
        rep.errors.push_back("unsupported Unity game: Aokana's script engine classes are missing");
        return;
    }

    g_statics = g_mono.static_data(engine);
    g_engine = g_mono.field_offset(engine, "engine");
    g_lang = g_mono.field_offset(engine, "lang");
    g_actscr = g_mono.field_offset(engine, "actscr");
    g_scr_name = g_mono.field_offset(script, "scrName");
    g_scr_line = g_mono.field_offset(script, "<scrExecLine>k__BackingField");
    if (!g_statics || g_lang < 0) rep.errors.push_back("language setting not found; the overlay assumes Japanese");
    if (g_engine < 0 || g_actscr < 0 || g_scr_name < 0 || g_scr_line < 0) {
        rep.errors.push_back("script position not found; lines are sent without storage and line");
    }

    std::string err;
    if (uint8_t* code = g_mono.compile(adv, "ShowText", 3, err)) {
        hook(code, on_show_text, "text", rep);
    } else {
        rep.errors.push_back("text: " + err);
    }
    if (uint8_t* code = choice ? g_mono.compile(choice, "ShowMenu", 2, err) : nullptr) {
        hook(code, on_show_menu, "choice", rep);
    } else {
        rep.errors.push_back("choice: " + (choice ? err : std::string("class AdvChoice not found")));
    }
}

uintptr_t game_window() {
    for (const auto& w : plat::process_windows()) {
        if (w.cls == "UnityWndClass") return w.handle;
    }
    return 0;
}

void install_thread(std::function<void(const InstallReport&)> done) {
    InstallReport rep;
    rep.engine = "Aokana";
    rep.dxgi = true;
    rep.overlay_y = 0.67;  // above the name plate
    std::string err;
    for (int i = 0; !mono::runtime_loaded(); ++i) {
        if (i == kRuntimeTries) {
            rep.errors.push_back("mono: no Mono runtime in this Unity game (IL2CPP builds are not supported)");
            done(rep);
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    if (!g_mono.load(err)) {
        rep.errors.push_back("mono: " + err);
        done(rep);
        return;
    }
    for (int i = 0;; ++i) {
        InstallCall call{&rep};
        const uintptr_t window = game_window();
        if (window && plat::call_on_window_thread(window, install_on_main, &call) && call.done) break;
        if (i == kWaitLoggedAfter) log_line("still waiting for the game's window and scripts");
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    done(rep);
}

} // namespace

OfficialOverlay parse_official_overlay(const std::string& value) {
    if (value == "en" || value == "english") return OfficialOverlay::English;
    if (value == "ja" || value == "jp" || value == "japanese") return OfficialOverlay::Japanese;
    return OfficialOverlay::Auto;
}

void install_aokana_hooks(Broadcaster& out, OfficialOverlay overlay, std::function<void(const InstallReport&)> done) {
    g_out = &out;
    g_overlay = overlay;
    std::thread(install_thread, std::move(done)).detach();
}

} // namespace vnhook
