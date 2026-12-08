// How Summer Pockets REFLECTION BLUE shows text (Steam version 1.4.2.2:
// Prototype's LUCA System engine, 64-bit, Direct3D 11; read from the
// SummerPocketsRB.exe that Steam's DRM unpacks in memory):
//
// SCRIPT.PAK holds the compiled scenario. Its MESSAGE instruction (opcode
// 0x24) carries the line in Japanese (UTF-16), English (UTF-8) and Simplified
// Chinese (UTF-16); SELECT (0x28) carries a choice menu, one string per
// language with the options separated by $d (luca_text.h). The interpreter
// reads them into an array of three string views and passes it to
//
//   show(message_window, views[3])             displays views[language]
//   open_choice(task, a, b, c, views[3])       the fifth argument
//
// where `language` is a global (0 Japanese, 1 English, 2 Chinese) that the
// settings and the left+right click switch change. show() also runs for the
// lines restored when the game goes back to a choice. A string view is 40
// bytes: begin, end (at the terminator), then an encoding byte (2 = UTF-8,
// anything else UTF-16).
//
// Both functions are found by their first instructions and hooked at their
// entries (callhook.h); the language global by the instruction in show()
// that indexes the array with it. Steam's DRM decrypts the code only once the
// game starts, so the search waits for it.
#include "luca.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "../common/json.h"
#include "../common/sigscan.h"
#include "../common/utf.h"
#include "callhook.h"
#include "log.h"
#include "luca_text.h"
#include "platform.h"
#include "server.h"

namespace vnhook {

namespace {

// The functions are found by their first instructions, from the sixth byte
// on: an earlier vnhook copy may have replaced the first five with its jmp.
constexpr size_t kEntrySkip = 5;

// show(): mov [rsp+10h], rdx / push rbx / push rdi / push r12 / sub rsp, 40h /
// mov [rsp+38h], rsi / xor r12d, r12d / mov rdi, rcx / mov [rsp+30h], r13 /
// mov [rsp+28h], r14 / mov [rsp+20h], r15 / mov r15, rdx
constexpr const char* kShowPattern =
    "53 57 41 54 48 83 EC ?? 48 89 74 24 ?? 45 33 E4 48 8B F9 "
    "4C 89 6C 24 ?? 4C 89 74 24 ?? 4C 89 7C 24 ?? 4C 8B FA";
// In show(): movsxd rax, [language] / lea rbx, [...] / mov rsi, rbx /
// lea rax, [rax+rax*4] (the index of a 40-byte view)
constexpr const char* kLanguagePattern = "48 63 05 ?? ?? ?? ?? 48 8D 1D ?? ?? ?? ?? 48 8B F3 48 8D 04 80";
constexpr size_t kLanguageSearch = 0x200;  // bytes of show() searched for it
// open_choice(): mov rax, rsp / mov [rax+10h], rbx (its last 2 bytes) / ...
// its prologue, then it saves the task in a global and calls one of its
// virtual methods: mov [global], rcx / mov rax, [rcx] / call [rax+...]
constexpr const char* kChoicePattern =
    "58 10 48 89 70 18 48 89 78 20 55 41 54 41 55 41 56 41 57 48 8D A8 ?? ?? ?? ?? "
    "48 81 EC ?? ?? ?? ?? 0F 29 70 C8 0F 29 78 B8 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 85 ?? ?? ?? ?? "
    "44 89 4D ?? 44 89 45 ?? 89 55 ?? 48 8B F1 48 89 4D ?? 48 8B 9D ?? ?? ?? ?? 45 33 FF "
    "48 8B 05 ?? ?? ?? ?? 48 89 45 ?? 48 89 85 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? 48 89 85 ?? ?? ?? ?? "
    "48 89 0D ?? ?? ?? ?? 48 8B 01 FF 90";

constexpr int kJapanese = 0, kEnglish = 1, kLanguages = 3;
constexpr size_t kViewSize = 40;
constexpr size_t kMaxTextBytes = 64 * 1024;
constexpr int kCodeTries = 120;  // 60 s for Steam's DRM to unpack the game

Broadcaster* g_out = nullptr;
OfficialOverlay g_overlay = OfficialOverlay::Auto;
const int32_t* g_language = nullptr;

// One line or option on screen, in both languages, for when the game
// switches language.
struct Shown {
    int64_t seq;
    LucaLine ja, en;
};

std::mutex g_mu;  // the state below: hooks run on the game's thread, the tick on the server's
int64_t g_seq = 0;
std::vector<Shown> g_shown;  // the current line, then the options of a menu
int g_overlay_lang = -1;     // the game's language when the overlay was last filled

int game_language() {
    if (!g_language) return kJapanese;
    const int32_t v = *g_language;
    return v >= 0 && v < kLanguages ? v : kJapanese;
}

// Under g_mu.
void fill_overlay(const Shown& s, int lang) {
    const bool english =
        g_overlay == OfficialOverlay::English || (g_overlay == OfficialOverlay::Auto && lang == kJapanese);
    const LucaLine& l = english ? s.en : s.ja;
    overlay_model().on_translation(s.seq, l.name, l.text);
}

// The text of a string view, or "" if it doesn't look like one.
std::u16string view_text(const uint8_t* view) {
    if (!plat::readable(view, kViewSize)) return {};
    const uint8_t* begin = nullptr;
    const uint8_t* end = nullptr;
    std::memcpy(&begin, view, sizeof(begin));
    std::memcpy(&end, view + 8, sizeof(end));
    const uint8_t encoding = view[16];
    if (!begin || end <= begin) return {};
    const auto n = static_cast<size_t>(end - begin);
    if (n > kMaxTextBytes || !plat::readable(begin, n)) return {};
    if (encoding == 2) return utf8_to_utf16(std::string(reinterpret_cast<const char*>(begin), n));
    std::u16string out(n / 2, u'\0');
    if (!out.empty()) std::memcpy(&out[0], begin, out.size() * 2);  // may be unaligned
    return out;
}

const uint8_t* arg_ptr(const Regs* r, int k) {
    return reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(entry_arg(r, k)));
}

std::string official(const LucaLine& en, bool with_name) {
    JsonObjectWriter w;
    w.str("lang", "en");
    if (with_name) w.str("name", en.name);
    return w.str("text", en.text).text();
}

// show(message_window, views[3])
void VNHOOK_HANDLER on_show(void*, Regs* r) {
    try {
        const uint8_t* views = arg_ptr(r, 1);
        const std::u16string ja_raw = view_text(views + kJapanese * kViewSize);
        const std::u16string en_raw = view_text(views + kEnglish * kViewSize);
        Shown s{0, luca_line(ja_raw), luca_line(en_raw)};
        if (s.ja.text.empty() && s.en.text.empty()) return;
        // Debug and test scripts leave the English the same as the Japanese.
        if (en_raw == ja_raw) s.en = LucaLine();

        std::lock_guard<std::mutex> lock(g_mu);
        s.seq = ++g_seq;
        g_shown.assign(1, s);
        g_overlay_lang = game_language();
        overlay_model().on_text(s.seq);
        fill_overlay(s, g_overlay_lang);

        JsonObjectWriter w;
        w.str("type", "text").num("seq", s.seq).num("scene", -1).num("line", -1);
        w.str("name", s.ja.name).str("text", s.ja.text);
        if (!s.en.text.empty()) w.raw("official", official(s.en, true));
        g_out->publish(w.line(), true);
    } catch (...) {
        // Never let an exception unwind into game code.
    }
}

// open_choice(task, ..., views[3])
void VNHOOK_HANDLER on_choice(void*, Regs* r) {
    try {
        const uint8_t* views = arg_ptr(r, 4);
        const std::vector<std::string> ja = luca_options(view_text(views + kJapanese * kViewSize));
        const std::vector<std::string> en = luca_options(view_text(views + kEnglish * kViewSize));
        std::lock_guard<std::mutex> lock(g_mu);
        if (g_shown.size() > 1) g_shown.resize(1);  // a new menu replaces the last one's options
        g_overlay_lang = game_language();
        for (size_t i = 0; i < ja.size(); ++i) {
            Shown s{++g_seq, {"", ja[i]}, {"", i < en.size() && en.size() == ja.size() ? en[i] : std::string()}};
            g_shown.push_back(s);
            overlay_model().on_choice(s.seq, static_cast<int64_t>(i));
            fill_overlay(s, g_overlay_lang);
            JsonObjectWriter w;
            w.str("type", "choice").num("seq", s.seq).num("index", static_cast<int64_t>(i)).str("text", s.ja.text);
            if (!s.en.text.empty()) w.raw("official", official(s.en, false));
            g_out->publish(w.line());
        }
    } catch (...) {
    }
}

// Server thread: the player switched the game's language.
void on_tick() {
    std::lock_guard<std::mutex> lock(g_mu);
    const int lang = game_language();
    if (lang == g_overlay_lang || g_shown.empty()) return;
    g_overlay_lang = lang;
    for (const Shown& s : g_shown) fill_overlay(s, lang);
}

std::string hex(const void* p) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "0x%llX", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(p)));
    return buf;
}

// Entries of the functions whose code from the sixth byte on matches `text`
// and whose first byte is `first` or a hook's jmp.
std::vector<uint8_t*> find_functions(const std::vector<plat::Range>& ranges, const char* text, uint8_t first) {
    Pattern p;
    std::vector<uint8_t*> out;
    if (!parse_pattern(text, p)) return out;
    for (const auto& r : ranges) {
        for (size_t off : find_pattern(r.base, r.size, p, 4)) {
            if (off < kEntrySkip) continue;
            uint8_t* entry = r.base + off - kEntrySkip;
            if (entry[0] == first || entry[0] == 0xE9) out.push_back(entry);
        }
    }
    return out;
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

// The global that movsxd rax, [rip+disp32] at `insn` reads.
const int32_t* rip_target(const uint8_t* insn) {
    int32_t disp = 0;
    std::memcpy(&disp, insn + 3, 4);
    return reinterpret_cast<const int32_t*>(insn + 7 + disp);
}

void install_thread(std::function<void(const InstallReport&)> done) {
    InstallReport rep;
    rep.engine = "LUCA System";
    rep.dxgi = true;
    rep.overlay_y = 0.7;  // above the name plate

    std::string err;
    const std::vector<plat::Range> code = plat::main_code_ranges(err);
    if (code.empty()) {
        rep.errors.push_back(err);
        done(rep);
        return;
    }
    // Until Steam's DRM has decrypted the code, nothing matches.
    std::vector<uint8_t*> show;
    for (int i = 0; (show = find_functions(code, kShowPattern, 0x48)).empty() && i < kCodeTries; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    if (show.size() != 1) {
        rep.errors.push_back(show.empty() ? "unsupported game: LUCA System's message window not found"
                                          : "text: expected 1 match, found " + std::to_string(show.size()));
        done(rep);
        return;
    }

    Pattern lp;
    parse_pattern(kLanguagePattern, lp);
    const std::vector<size_t> lang = find_pattern(show[0], kLanguageSearch, lp, 2);
    if (lang.size() == 1 && plat::readable(rip_target(show[0] + lang[0]), 4)) {
        g_language = rip_target(show[0] + lang[0]);
    } else {
        rep.errors.push_back("language setting not found; the overlay assumes the game shows Japanese");
    }

    hook(show[0], on_show, "text", rep);
    const std::vector<uint8_t*> choice = find_functions(code, kChoicePattern, 0x48);
    if (choice.size() == 1) {
        hook(choice[0], on_choice, "choice", rep);
    } else {
        rep.errors.push_back("choice: expected 1 match, found " + std::to_string(choice.size()));
    }
    done(rep);
}

} // namespace

void install_luca_hooks(Broadcaster& out, OfficialOverlay overlay, std::function<void(const InstallReport&)> done) {
    g_out = &out;
    g_overlay = overlay;
    out.set_tick(on_tick);
    std::thread(install_thread, std::move(done)).detach();
}

} // namespace vnhook
