// How Koi x Shin Ai Kanojo shows text (DMM download edition: koikake.exe
// 1.15.0.0 of 2015-09-04, unwrapped from its SoftDenchi launcher, with
// Pal.dll 1.10.0.0; AMUSE CRAFT's PAL engine):
//
// data.pac holds SCRIPT.SRC, the compiled scenario, and TEXT.DAT, every
// string it uses: [u32 id][Shift-JIS text\0]..., encrypted on disk. The
// interpreter passes a string as its byte offset into the decrypted
// TEXT.DAT, and one routine copies it out:
//
//   fetch_text(dst, text_list, offset, size)          cdecl
//
// The message commands (text, text_w, text_a, text_wa) fetch the speaker and
// the line, expand variables in it, draw it and record it in the backlog:
//
//   backlog_add(backlog, string, kind)                cdecl
//
// with kind 4 to begin an entry, 1 for the speaker (nullptr for none), 2 for
// the line, 3 for its voice file and 5 to end it. A line drawn in pieces
// (_text_n, then text_cat) is recorded whole beforehand by set_history, and
// its pieces are drawn while the backlog is switched off (its second field
// non-zero). So the backlog sees every line once, whole and with its
// speaker; the hook reads it there. Lines keep the engine's markup
// (pal_text.h).
//
// The select command fetches the text of each option it shows from one call
// site, so the hook on fetch_text takes the strings fetched from there as
// options, and the id of any other string as the number of the line that
// follows. A hook on the select command's entry starts a new menu.
//
// Pal.dll draws with Direct3D 9. Its system object (a global) starts with
// the renderer, which holds the device. Pal.dll walks text with its C
// runtime's _mbsnextc, which follows the code page for non-Unicode programs:
// on a system where that isn't Japanese (932) it splits Shift-JIS characters
// and crashes on the first line. The hook switches the C runtimes of Pal.dll
// and of the game to 932 with their own _setmbcp, once Pal.dll is running.
#include "pal.h"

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
#include "overlay.h"
#include "pal_text.h"
#include "platform.h"
#include "server.h"

namespace vnhook {

namespace {

// Hooked functions are found by their code from the sixth byte on: an
// earlier vnhook copy may have replaced the first five with its jmp.
constexpr size_t kEntrySkip = 5;

// backlog_add(): push ebp / mov ebp, esp / sub esp, 10h (its last byte) /
// mov eax, [ebp+8] / cmp dword [eax+4], 0 / jz / jmp to the end /
// mov dword [ebp-0Ch], 0 / cmp dword [ebp+0Ch], 0 / jz / mov ecx, [ebp+0Ch] /
// push ecx / call [lstrlenA]
constexpr const char* kBacklogPattern =
    "10 8B 45 08 83 78 04 00 74 05 E9 ?? ?? ?? ?? C7 45 F4 00 00 00 00 83 7D 0C 00 74 0D 8B 4D 0C 51 FF 15";
// fetch_text(): push ebp / mov ebp, esp / push ecx / mov eax, [ebp+10h] (its
// last 2 bytes) / and eax, 10000000h / jz / mov ecx, [ebp+10h] /
// and ecx, 0EFFFFFFFh / mov [ebp+10h], ecx
constexpr const char* kFetchPattern = "45 10 25 00 00 00 10 74 ?? 8B 4D 10 81 E1 FF FF FF EF 89 4D 10";
// The select command: push ebp / mov ebp, esp / sub esp, 1B0h (its last 4
// bytes) / mov eax, [security cookie] / xor eax, ebp / mov [ebp-4], eax /
// mov eax, [ebp+8] / cmp dword [eax+scene_skip], 0 / jz /
// push offset "cancel scene skip select"
constexpr const char* kSelectPattern = "B0 01 00 00 A1 ?? ?? ?? ?? 33 C5 89 45 FC 8B 45 08 83 B8 ?? ?? ?? ?? 00 74 ?? 68";
constexpr size_t kSelectSearch = 0x800;  // bytes of the select command searched for its fetch_text call
// The C runtime's _setmbcp (Visual C++ 2013), in the game and in Pal.dll:
// push 10h / push offset scope table / call _SEH_prolog4 / or edi, -1 /
// call _getptd / mov ebx, eax / mov [ebp-20h], ebx / call __updatetmbcinfo /
// mov esi, [ebx+68h] / push [ebp+8] / call getSystemCP / pop ecx /
// mov [ebp+8], eax / cmp eax, [esi+4] / jz / push 220h / call _malloc_crt
constexpr const char* kSetMbcpPattern =
    "6A 10 68 ?? ?? ?? ?? E8 ?? ?? ?? ?? 83 CF FF E8 ?? ?? ?? ?? 8B D8 89 5D E0 E8 ?? ?? ?? ?? "
    "8B 73 68 FF 75 08 E8 ?? ?? ?? ?? 59 89 45 08 3B 46 04 0F 84 ?? ?? ?? ?? 68 20 02 00 00 E8";
// Pal.dll, after a frame: mov ecx, [system] / mov edx, [ecx] / push edx /
// call / add esp, 4 / mov eax, [system] / mov ecx, [eax] / push ecx /
// call present(renderer)
constexpr const char* kPresentCallPattern =
    "8B 0D ?? ?? ?? ?? 8B 11 52 E8 ?? ?? ?? ?? 83 C4 04 A1 ?? ?? ?? ?? 8B 08 51 E8";
constexpr size_t kPresentCallSystem = 0x02;
constexpr size_t kPresentCallSystem2 = 0x12;
constexpr size_t kPresentCallSite = 0x19;
// In present(): mov eax, [esi+device] / push eax / mov ecx, [eax] /
// call [ecx+44h] (IDirect3DDevice9::Present) / test eax, eax / jns
constexpr const char* kPresentDevicePattern = "8B 46 ?? 50 8B 08 FF 51 44 85 C0 79";
constexpr size_t kPresentSearch = 0x80;

constexpr unsigned kShiftJis = 932;
constexpr uint32_t kBacklogBegin = 4, kBacklogName = 1, kBacklogText = 2, kBacklogEnd = 5;
constexpr uint32_t kRuntimeString = 0x10000000;  // offset flag: a string built at run time
constexpr uint32_t kNoString = 0x0FFFFFFF;
constexpr size_t kMaxBytes = 4096;
constexpr int kPalTries = 1200;  // 120 s for Pal.dll to start

Broadcaster* g_out = nullptr;

std::mutex g_mu;  // the state below; the hooks run on the game's script thread
int64_t g_seq = 0;
uint32_t g_choice_return = 0;  // where fetch_text returns to in the select command
int64_t g_choice_index = 0;
int64_t g_last_id = -1;  // TEXT.DAT id of the last string fetched

// The backlog entry being recorded.
struct Entry {
    bool open = false;
    std::string name, text;  // Shift-JIS
    int64_t line = -1;
};
Entry g_entry;

const uint8_t* ptr(uint32_t a) { return reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(a)); }

// A NUL-terminated string, at most kMaxBytes long.
std::string read_cstr(uint32_t addr) {
    std::string out;
    for (size_t i = 0; i < kMaxBytes; ++i) {
        const uint8_t* p = ptr(addr + static_cast<uint32_t>(i));
        if ((i == 0 || (reinterpret_cast<uintptr_t>(p) & 0xFFF) == 0) && !plat::readable(p, 1)) break;
        if (*p == 0) break;
        out += static_cast<char>(*p);
    }
    return out;
}

std::string clean(const std::string& sjis) {
    return pal_clean(plat::decode_code_page(sjis.data(), sjis.size(), kShiftJis));
}

// Under g_mu.
void publish_entry() {
    const std::string text = clean(g_entry.text);
    if (text.empty()) return;
    const int64_t seq = ++g_seq;
    g_choice_index = 0;
    overlay_model().on_text(seq);
    JsonObjectWriter w;
    w.str("type", "text").num("seq", seq).num("scene", -1).num("line", g_entry.line);
    w.str("name", clean(g_entry.name)).str("text", text);
    g_out->publish(w.line(), true);
}

// backlog_add(backlog, string, kind)
void VNHOOK_HANDLER on_backlog(void*, Regs* r) {
    try {
        const uint32_t backlog = entry_arg(r, 0);
        const uint32_t str = entry_arg(r, 1);
        const uint32_t kind = entry_arg(r, 2);
        // Switched off while a line it already holds is drawn in pieces.
        if (!plat::readable(ptr(backlog + 4), 4) || read_u32(ptr(backlog + 4)) != 0) return;
        std::lock_guard<std::mutex> lock(g_mu);
        switch (kind) {
        case kBacklogBegin:
            g_entry = Entry();
            g_entry.open = true;
            break;
        case kBacklogName:
            if (g_entry.open) g_entry.name = str ? read_cstr(str) : std::string();
            break;
        case kBacklogText:
            if (g_entry.open && str) {
                g_entry.text = read_cstr(str);
                g_entry.line = g_last_id;
            }
            break;
        case kBacklogEnd:
            if (g_entry.open) publish_entry();
            g_entry.open = false;
            break;
        default:
            break;
        }
    } catch (...) {
        // Never let an exception unwind into game code.
    }
}

// fetch_text(dst, text_list, offset, size)
void VNHOOK_HANDLER on_fetch(void*, Regs* r) {
    try {
        const uint32_t ret = read_u32(ptr(r->esp + 4));
        const uint32_t list = entry_arg(r, 1);
        const uint32_t offset = entry_arg(r, 2);
        if ((offset & kRuntimeString) || offset == kNoString || !plat::readable(ptr(list), 24)) return;
        // The list: +4 the decrypted TEXT.DAT, +20 its size.
        const uint32_t base = read_u32(ptr(list + 4));
        const uint32_t size = read_u32(ptr(list + 20));
        if (offset >= size || size - offset < 5 || !plat::readable(ptr(base + offset), 4)) return;
        const uint32_t id = read_u32(ptr(base + offset));
        std::lock_guard<std::mutex> lock(g_mu);
        if (ret != g_choice_return) {
            g_last_id = id;
            return;
        }
        const int64_t seq = ++g_seq;
        overlay_model().on_choice(seq, g_choice_index);
        JsonObjectWriter w;
        w.str("type", "choice").num("seq", seq).num("index", g_choice_index++);
        w.str("text", clean(read_cstr(base + offset + 4)));
        g_out->publish(w.line());
    } catch (...) {
    }
}

// The select command, before it lists its options.
void VNHOOK_HANDLER on_select(void*, Regs*) {
    std::lock_guard<std::mutex> lock(g_mu);
    g_choice_index = 0;
}

std::string hex(const void* p) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned>(reinterpret_cast<uintptr_t>(p)));
    return buf;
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

uint8_t* call_dest(uint8_t* site) { return reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(call_target(site))); }

bool hook(uint8_t* code, CallHookFn fn, const char* id, InstallReport& rep) {
    bool took_over = false;
    std::string err;
    if (!hook_entry(code, fn, nullptr, took_over, err)) {
        rep.errors.push_back(std::string(id) + ": " + err);
        return false;
    }
    if (took_over) log_line(std::string(id) + ": took over the hook of an earlier vnhook copy");
    rep.installed.push_back(std::string(id) + "@" + hex(code));
    return true;
}

// Has the C runtime in `code` use Shift-JIS for its multibyte functions.
void use_shift_jis(const std::vector<plat::Range>& code, const std::string& module, InstallReport& rep) {
    const std::vector<uint8_t*> hits = scan(code, kSetMbcpPattern, 2);
    if (hits.size() != 1) {
        rep.errors.push_back(module + ": cannot switch its C runtime to Shift-JIS (_setmbcp not found); run the "
                                      "game with a Japanese locale");
        return;
    }
    using SetMbcp = int(VNHOOK_CDECL*)(int);
    const int rc = reinterpret_cast<SetMbcp>(hits[0])(static_cast<int>(kShiftJis));
    if (rc != 0) {
        rep.errors.push_back(module + ": its C runtime refused code page 932 (" + std::to_string(rc) + ")");
        return;
    }
    log_line(module + ": C runtime switched to code page 932 (the system's is " +
             std::to_string(plat::ansi_code_page()) + ")");
}

// Pal.dll's system object, from the code that presents a frame, and the
// offset of the device in its renderer.
bool find_system(const std::vector<plat::Range>& code, uint32_t& system, uint8_t& device_offset) {
    const std::vector<uint8_t*> device = scan(code, kPresentDevicePattern, 2);
    if (device.size() != 1) return false;
    for (uint8_t* hit : scan(code, kPresentCallPattern, 8)) {
        const uint8_t* present = call_dest(hit + kPresentCallSite);
        if (present > device[0] || device[0] - present > static_cast<ptrdiff_t>(kPresentSearch)) continue;
        system = read_u32(hit + kPresentCallSystem);
        if (read_u32(hit + kPresentCallSystem2) != system) return false;
        device_offset = device[0][2];
        return true;
    }
    return false;
}

void install_thread(std::vector<plat::Range> code, std::function<void(const InstallReport&)> done) {
    InstallReport rep;
    rep.engine = "PAL";
    rep.overlay_y = 0.72;  // just above the name plate

    const std::vector<uint8_t*> backlog = find_functions(code, kBacklogPattern, 0x55);
    const std::vector<uint8_t*> fetch = find_functions(code, kFetchPattern, 0x55);
    const std::vector<uint8_t*> select = find_functions(code, kSelectPattern, 0x55);
    if (backlog.size() != 1) {
        rep.errors.push_back("text: expected 1 match, found " + std::to_string(backlog.size()));
    } else {
        hook(backlog[0], on_backlog, "text", rep);
    }
    // The select command's call to fetch_text: its return address marks options.
    if (fetch.size() == 1 && select.size() == 1) {
        std::vector<uint8_t*> sites;
        for (uint8_t* p = select[0]; p + 5 <= select[0] + kSelectSearch; ++p) {
            if (*p == 0xE8 && call_dest(p) == fetch[0]) sites.push_back(p);
        }
        if (sites.size() == 1) {
            g_choice_return = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(sites[0] + 5));
            if (hook(fetch[0], on_fetch, "choice", rep)) hook(select[0], on_select, "menu", rep);
        } else {
            rep.errors.push_back("choice: the select command calls the text routine " +
                                 std::to_string(sites.size()) + " times");
        }
    } else {
        rep.errors.push_back("choice: text routine or select command not found");
    }

    // Pal.dll is loaded on the game's first call into it, and starts in PalInit.
    void* pal = nullptr;
    std::vector<plat::Range> pal_code;
    uint32_t system = 0;
    uint8_t device_offset = 0;
    std::string err;
    for (int i = 0; i < kPalTries && !(pal = plat::loaded_module("PAL.dll")); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (pal) pal_code = plat::module_code_ranges(pal, err);
    if (pal_code.empty() || !find_system(pal_code, system, device_offset)) {
        rep.errors.push_back(pal ? "Pal.dll: its system object was not found" : "Pal.dll was not loaded");
        done(rep);
        return;
    }
    const auto* system_ptr = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(system));
    uint32_t renderer = 0;
    for (int i = 0; i < kPalTries; ++i) {
        const uint32_t object = plat::readable(system_ptr, 4) ? *system_ptr : 0;
        renderer = object && plat::readable(ptr(object), 4) ? read_u32(ptr(object)) : 0;
        if (renderer) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (!renderer) {
        rep.errors.push_back("Pal.dll did not start");
        done(rep);
        return;
    }
    // Both C runtimes are initialised once PalInit has run.
    if (plat::ansi_code_page() != kShiftJis) {
        use_shift_jis(code, plat::main_module_name(), rep);
        use_shift_jis(pal_code, "Pal.dll", rep);
    }
    rep.d3d_device_slot = reinterpret_cast<void* const*>(static_cast<uintptr_t>(renderer + device_offset));
    done(rep);
}

} // namespace

bool is_pal() {
    std::string err;
    return find_functions(plat::main_code_ranges(err), kBacklogPattern, 0x55).size() == 1;
}

void install_pal_hooks(Broadcaster& out, std::function<void(const InstallReport&)> done) {
    g_out = &out;
    std::string err;
    std::thread(install_thread, plat::main_code_ranges(err), std::move(done)).detach();
}

} // namespace vnhook
