// How SiglusEngine shows text (analysed on SiglusEngine 1.1.141.3, "anemoi"):
//
// The scene interpreter decodes string literals from Scene.pck (XOR with
// 0x7087 * index) onto a string stack and dispatches opcode 0x31 (text) and
// 0x32 (speaker name). Both, and the equivalent mwnd.* script commands, end up
// in two methods of the message-window element:
//
//   print(read_flag_no, ..., std::wstring text)
//   set_name(std::wstring name)
//
// Each one first passes its by-value string to an "expand" routine
// (thiscall, ECX = std::wstring*, no stack arguments) that substitutes name
// variables such as "＊Ａ" / "％Ａ" in place. The two selection routines
// (message-window sel and selbtn) run every option through it as well, and
// so does the message window's `ruby` command when it opens a furigana span.
//
// A line with furigana takes several commands: print("愛に…男、"),
// ruby("ティアーズブラッド"), print("速川麦"), ruby() to close. print() also
// appends each piece to an engine buffer holding the message so far, which
// the message window clears when it starts a new page. Comparing that buffer
// with what we assembled tells continuation pieces from new messages.
//
// We retarget those calls to the expand routine, so each hook sees exactly the
// string the engine is about to render. The text signature also yields the
// engine global that holds the current scene number and read-flag line, which
// together identify a message.
#include "siglus.h"

#include <chrono>
#include <cstdint>
#include <mutex>

#include "../common/json.h"
#include "../common/sigscan.h"
#include "../common/utf.h"
#include "callhook.h"
#include "message.h"
#include "overlay.h"
#include "platform.h"
#include "server.h"

namespace vnhook {

namespace {

// In print():  mov eax,[global] / mov [eax+scene],edx / mov edx,[ebx+8] /
//              mov [eax+line],edx / call / call / lea ecx,[ebx+10h] /
//              call expand / lea ecx,[ebx+10h] / call
constexpr const char* kTextPattern =
    "A1 ?? ?? ?? ?? 89 90 ?? ?? ?? ?? 8B 53 08 89 90 ?? ?? ?? ?? "
    "E8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 8D 4B 10 E8 ?? ?? ?? ?? 8D 4B 10 E8";
constexpr size_t kTextCall = 0x21;
constexpr size_t kTextGlobal = 0x01;
constexpr size_t kTextSceneOff = 0x07;
constexpr size_t kTextLineOff = 0x10;

// Right after the text site: lea ecx,[ebx+10h] / call / mov ecx,[global] /
// lea eax,[ebx+10h] / cmp [ebx+24h],esi / push [ebx+20h] / cmova eax,[ebx+10h] /
// lea ecx,[ecx+buffer] -> the engine's copy of the message so far.
constexpr const char* kBufferPattern =
    "8D 4B 10 E8 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? 8D 43 10 39 73 24 FF 73 20 0F 47 43 10 8D 89";
constexpr size_t kBufferGlobal = 0x0A;
constexpr size_t kBufferOff = 0x1D;

// Same site without the scene/line stores, for builds where those moved.
constexpr const char* kTextPatternLoose = "8D 4B 10 E8 ?? ?? ?? ?? 8D 4B 10 E8";
constexpr size_t kTextLooseCall = 0x03;

// In set_name(): lea ecx,[ebx+8] / call expand / cmp dword ptr [edi+?],1
constexpr const char* kNamePattern = "8D 4B 08 E8 ?? ?? ?? ?? 83 BF ?? ?? ?? ?? 01";
constexpr size_t kNameCall = 0x03;

// In both selection builders: lea ecx,[ebp+str] / mov [ebp-4],0 /
// call expand / push [esi+1Ch] / lea eax,[ebp+str] / mov ecx,edi /
// push [esi+18h] / push eax / call add_item
constexpr const char* kChoicePattern =
    "8D 4D ?? C7 45 FC 00 00 00 00 E8 ?? ?? ?? ?? FF 76 1C 8D 45 ?? 8B CF FF 76 18 50 E8";
constexpr size_t kChoiceCall = 0x0A;

// Message window command `ruby` with a reading: lea ecx,[ebp+str] /
// mov byte [ebp-4],? / call expand / mov ecx,[esi+1E0h] / test ecx,ecx / js
constexpr const char* kRubyPattern =
    "8D 4D ?? C6 45 FC ?? E8 ?? ?? ?? ?? 8B 8E E0 01 00 00 85 C9 78 ?? 8B 86 ?? ?? ?? ?? 8B 96";
constexpr size_t kRubyCall = 0x07;

// Pieces of one message are printed within the same frame; publish a message
// once it has been stable this long.
constexpr uint64_t kQuietMs = 40;

// The window procedure's repaint: mov ecx,[device] / test ecx,ecx / jz /
// cmp byte [flag],0 / jnz / push 0 x3 / mov byte [flag],0 / mov eax,[ecx] /
// push 0 / push ecx / call [eax+44h] (IDirect3DDevice9::Present)
constexpr const char* kDevicePattern =
    "8B 0D ?? ?? ?? ?? 85 C9 0F 84 ?? ?? ?? ?? 80 3D ?? ?? ?? ?? 00 0F 85 ?? ?? ?? ?? "
    "6A 00 6A 00 6A 00 C6 05 ?? ?? ?? ?? 00 8B 01 6A 00 51 FF 50 44";
constexpr size_t kDeviceGlobal = 0x02;

// Longer strings are treated as garbage rather than text.
constexpr uint32_t kMaxChars = 0x10000;

enum class Kind { Text, Name, Choice, Ruby };

struct SiteCtx {
    Kind kind;
};

SiteCtx g_text_ctx{Kind::Text};
SiteCtx g_name_ctx{Kind::Name};
SiteCtx g_choice_ctx{Kind::Choice};
SiteCtx g_ruby_ctx{Kind::Ruby};

Broadcaster* g_out = nullptr;
uint32_t g_msg_global = 0;  // address of the engine pointer holding scene/line
uint32_t g_scene_off = 0;
uint32_t g_line_off = 0;
uint32_t g_buffer_off = 0;  // engine's message-so-far wstring, same global

std::mutex g_mu;
MessageAssembler g_assembler;
int g_choice_index = 0;
int64_t g_seq = 0;

const uint8_t* ptr(uint32_t a) { return reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(a)); }

// MSVC x86 std::wstring: 16-byte inline buffer / heap pointer union,
// then size and capacity. Capacity > 7 means the data lives on the heap.
bool read_msvc_wstring(uint32_t addr, std::u16string& out) {
    const uint8_t* p = ptr(addr);
    if (!plat::readable(p, 24)) return false;
    const uint32_t size = read_u32(p + 16);
    const uint32_t cap = read_u32(p + 20);
    if (size > cap || size > kMaxChars) return false;
    const auto* data = reinterpret_cast<const char16_t*>(cap > 7 ? ptr(read_u32(p)) : p);
    if (size && !plat::readable(data, size * sizeof(char16_t))) return false;
    out.assign(data, size);
    return true;
}

int64_t read_engine_int(uint32_t offset) {
    if (!g_msg_global || !plat::readable(ptr(g_msg_global), 4)) return -1;
    const uint32_t base = read_u32(ptr(g_msg_global));
    if (!base || !plat::readable(ptr(base + offset), 4)) return -1;
    return static_cast<int32_t>(read_u32(ptr(base + offset)));
}

uint64_t now_ms() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch())
                                     .count());
}

// The engine's copy of the current message, before the piece being printed.
bool read_engine_message(std::u16string& out) {
    if (!g_msg_global || !g_buffer_off || !plat::readable(ptr(g_msg_global), 4)) return false;
    const uint32_t base = read_u32(ptr(g_msg_global));
    return base && read_msvc_wstring(base + g_buffer_off, out);
}

// Publishes the assembled message if it is ready. Caller holds g_mu.
void publish_ready(uint64_t quiet_ms) {
    MessageAssembler::Message m;
    if (!g_assembler.take_ready(now_ms(), quiet_ms, m)) return;
    overlay_model().on_text(++g_seq);
    JsonObjectWriter w;
    w.str("type", "text")
        .num("seq", g_seq)
        .num("scene", m.scene)
        .num("line", m.line)
        .str("name", m.name)
        .str("text", m.text);
    if (m.update) w.boolean("update", true);
    g_choice_index = 0;
    g_out->publish(w.line(), true);
}

void on_string(Kind kind, const std::u16string& s) {
    std::lock_guard<std::mutex> lock(g_mu);
    switch (kind) {
    case Kind::Name:
        // The engine sets the name right before the message it belongs to.
        g_assembler.set_name(s);
        break;
    case Kind::Ruby:
        g_assembler.set_ruby(s);
        break;
    case Kind::Text: {
        std::u16string before;
        const bool known = read_engine_message(before);
        g_assembler.add_text(s, known ? &before : nullptr, g_msg_global ? read_engine_int(g_scene_off) : -1,
                             g_msg_global ? read_engine_int(g_line_off) : -1, now_ms());
        break;
    }
    case Kind::Choice: {
        const std::string text = utf16_to_utf8(s);
        publish_ready(0);  // the question comes before its options
        overlay_model().on_choice(++g_seq, g_choice_index);
        JsonObjectWriter w;
        w.str("type", "choice").num("seq", g_seq).num("index", g_choice_index++).str("text", text);
        g_out->publish(w.line());
        break;
    }
    }
}

// Runs on the game thread right after the expand routine returned.
void VNHOOK_HANDLER on_expanded(void* user, Regs* regs) {
    try {
        const auto* ctx = static_cast<const SiteCtx*>(user);
        std::u16string s;
        if (read_msvc_wstring(regs->ecx, s)) on_string(ctx->kind, s);
    } catch (...) {
        // Never let an exception unwind into game code.
    }
}

std::vector<uint8_t*> scan(const std::vector<plat::Range>& ranges, const char* text, size_t max_hits) {
    Pattern p;
    std::vector<uint8_t*> out;
    if (!parse_pattern(text, p)) return out;
    for (const auto& r : ranges) {
        for (size_t off : find_pattern(r.base, r.size, p, max_hits)) out.push_back(r.base + off);
    }
    return out;
}

bool in_ranges(const std::vector<plat::Range>& ranges, uint32_t addr) {
    for (const auto& r : ranges) {
        const auto b = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(r.base));
        if (addr >= b && addr - b < r.size) return true;
    }
    return false;
}

std::string hex(uint32_t v) {
    static const char d[] = "0123456789ABCDEF";
    std::string s = "0x";
    for (int i = 7; i >= 0; --i) s += d[(v >> (i * 4)) & 0xF];
    return s;
}

bool install(uint8_t* site, SiteCtx* ctx, const char* id, InstallReport& rep) {
    std::string err;
    if (!hook_call_after(site, on_expanded, ctx, err)) {
        rep.errors.push_back(std::string(id) + ": " + err);
        return false;
    }
    rep.installed.push_back(std::string(id) + "@" + hex(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(site))));
    return true;
}

} // namespace

InstallReport install_siglus_hooks(Broadcaster& out) {
    InstallReport rep;
    rep.engine = "SiglusEngine";
    g_out = &out;

    std::string err;
    const std::vector<plat::Range> code = plat::main_code_ranges(err);
    if (code.empty()) {
        rep.errors.push_back(err);
        return rep;
    }

    uint8_t* text_site = nullptr;
    std::vector<uint8_t*> hits = scan(code, kTextPattern, 2);
    if (hits.size() == 1) {
        text_site = hits[0] + kTextCall;
        g_msg_global = read_u32(hits[0] + kTextGlobal);
        g_scene_off = read_u32(hits[0] + kTextSceneOff);
        g_line_off = read_u32(hits[0] + kTextLineOff);
    } else {
        hits = scan(code, kTextPatternLoose, 2);
        if (hits.size() == 1) {
            text_site = hits[0] + kTextLooseCall;
            rep.errors.push_back("text: scene/line lookup unavailable on this build");
        }
    }
    if (!text_site) {
        rep.errors.push_back("text: signature not found (unsupported SiglusEngine build)");
        return rep;
    }
    // The message buffer lives in the same engine object as scene/line.
    if (g_msg_global) {
        Pattern bp;
        parse_pattern(kBufferPattern, bp);
        if (find_pattern(text_site + 5, bp.size(), bp, 1).size() == 1 &&
            read_u32(text_site + 5 + kBufferGlobal) == g_msg_global) {
            g_buffer_off = read_u32(text_site + 5 + kBufferOff);
        } else {
            rep.errors.push_back("text: message buffer not found; furigana and split lines arrive in pieces");
        }
    }

    // Every hooked call must go to the same expand routine; this guards
    // against false-positive matches and against double injection (an
    // already-hooked call points into a stub outside the game image).
    const uint32_t expand = call_target(text_site);
    if (!in_ranges(code, expand)) {
        rep.errors.push_back("text: call already redirected (is another copy of vnhook loaded?)");
        return rep;
    }
    install(text_site, &g_text_ctx, "text", rep);

    std::vector<uint8_t*> name_sites;
    for (uint8_t* h : scan(code, kNamePattern, 8)) {
        if (call_target(h + kNameCall) == expand) name_sites.push_back(h + kNameCall);
    }
    if (name_sites.size() == 1) {
        install(name_sites[0], &g_name_ctx, "name", rep);
    } else {
        rep.errors.push_back("name: expected 1 match, found " + std::to_string(name_sites.size()));
    }

    std::vector<uint8_t*> ruby_sites;
    for (uint8_t* h : scan(code, kRubyPattern, 8)) {
        if (call_target(h + kRubyCall) == expand) ruby_sites.push_back(h + kRubyCall);
    }
    if (ruby_sites.size() == 1) {
        install(ruby_sites[0], &g_ruby_ctx, "ruby", rep);
    } else {
        rep.errors.push_back("ruby: expected 1 match, found " + std::to_string(ruby_sites.size()));
    }

    size_t choices = 0;
    for (uint8_t* h : scan(code, kChoicePattern, 8)) {
        if (call_target(h + kChoiceCall) == expand && install(h + kChoiceCall, &g_choice_ctx, "choice", rep)) ++choices;
    }
    if (choices == 0) rep.errors.push_back("choice: signature not found");

    out.set_tick([] {
        std::lock_guard<std::mutex> lock(g_mu);
        publish_ready(kQuietMs);
    });

    hits = scan(code, kDevicePattern, 2);
    if (hits.size() == 1) {
        rep.d3d_device_slot = reinterpret_cast<void* const*>(static_cast<uintptr_t>(read_u32(hits[0] + kDeviceGlobal)));
    } else {
        rep.errors.push_back("overlay: Direct3D device signature not found");
    }
    return rep;
}

} // namespace vnhook
