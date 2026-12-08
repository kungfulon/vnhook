// Win32 implementation of platform.h. Uses only long-standing documented
// kernel32 APIs so that it behaves the same under Wine.
#include "platform.h"

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstring>

#include "../common/utf.h"

namespace vnhook::plat {

namespace {

std::string narrow(const wchar_t* s, size_t n) {
    static_assert(sizeof(wchar_t) == sizeof(char16_t), "Win32 wchar_t is UTF-16");
    return utf16_to_utf8(reinterpret_cast<const char16_t*>(s), n);
}

std::string module_path(HMODULE h) {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(h, &buf[0], static_cast<DWORD>(buf.size()));
        if (n == 0) return {};
        if (n < buf.size()) return narrow(buf.data(), n);
        buf.resize(buf.size() * 2);
    }
}

HMODULE self_module() {
    HMODULE h = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&self_module), &h);
    return h;
}

Range image_range(HMODULE h) {
    auto* base = reinterpret_cast<uint8_t*>(h);
    if (!base) return {};
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return {};
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return {};
    return {base, nt->OptionalHeader.SizeOfImage};
}

// call_on_window_thread() subclasses the window once and sends it this
// message; the original window procedure is kept in a window property.
const wchar_t kProcProp[] = L"vnhook.proc";
constexpr WPARAM kCallMagic = 0x766E686B;  // "vnhk"

struct WindowCall {
    void (*fn)(void*);
    void* ctx;
};

UINT call_message() {
    static const UINT msg = RegisterWindowMessageW(L"vnhook.call");
    return msg;
}

LRESULT CALLBACK call_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    auto orig = reinterpret_cast<WNDPROC>(GetPropW(w, kProcProp));
    if (msg == call_message() && wp == kCallMagic) {
        auto* call = reinterpret_cast<WindowCall*>(lp);
        call->fn(call->ctx);
        return 1;
    }
    if (msg == WM_NCDESTROY) RemovePropW(w, kProcProp);
    return orig ? CallWindowProcW(orig, w, msg, wp, lp) : DefWindowProcW(w, msg, wp, lp);
}

} // namespace

std::vector<Range> main_code_ranges(std::string& err) {
    std::vector<Range> out;
    auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (!base || dos->e_magic != IMAGE_DOS_SIGNATURE) {
        err = "main module has no DOS header";
        return out;
    }
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) {
        err = "main module has no NT header";
        return out;
    }
    const size_t image_size = nt->OptionalHeader.SizeOfImage;
    IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        if (!(sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        size_t va = sec[i].VirtualAddress;
        size_t sz = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize : sec[i].SizeOfRawData;
        if (va >= image_size) continue;
        if (va + sz > image_size) sz = image_size - va;
        out.push_back({base + va, sz});
    }
    if (out.empty()) err = "main module has no executable section";
    return out;
}

Range main_image() {
    return image_range(GetModuleHandleW(nullptr));
}

std::string main_module_name() {
    std::string p = module_path(nullptr);
    size_t slash = p.find_last_of("\\/");
    return slash == std::string::npos ? p : p.substr(slash + 1);
}

std::string self_dir() {
    std::string p = module_path(self_module());
    size_t slash = p.find_last_of("\\/");
    return slash == std::string::npos ? std::string() : p.substr(0, slash + 1);
}

std::string get_env(const char* name) {
    std::u16string wname = utf8_to_utf16(name);
    const auto* wn = reinterpret_cast<const wchar_t*>(wname.c_str());
    DWORD n = GetEnvironmentVariableW(wn, nullptr, 0);
    if (n == 0) return {};
    std::wstring buf(n, L'\0');
    n = GetEnvironmentVariableW(wn, &buf[0], n);
    return narrow(buf.data(), n);
}

void* loaded_module(const char* name) {
    std::u16string w = utf8_to_utf16(name);
    return GetModuleHandleW(reinterpret_cast<const wchar_t*>(w.c_str()));
}

void* module_symbol(void* module, const char* name) {
    return module ? reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(module), name)) : nullptr;
}

void* alloc_exec(size_t size) {
    return VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
}

bool patch_code(void* dst, const void* src, size_t n) {
    DWORD old = 0;
    if (!VirtualProtect(dst, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    std::memcpy(dst, src, n);
    DWORD ignored = 0;
    VirtualProtect(dst, n, old, &ignored);
    flush_code(dst, n);
    return true;
}

bool patch_code_atomic(void* dst, uint64_t expected, uint64_t desired) {
    DWORD old = 0;
    if (!VirtualProtect(dst, 8, PAGE_EXECUTE_READWRITE, &old)) return false;
    const bool ok = InterlockedCompareExchange64(static_cast<volatile LONG64*>(dst), static_cast<LONG64>(desired),
                                                 static_cast<LONG64>(expected)) == static_cast<LONG64>(expected);
    DWORD ignored = 0;
    VirtualProtect(dst, 8, old, &ignored);
    flush_code(dst, 8);
    return ok;
}

void flush_code(void* p, size_t n) {
    FlushInstructionCache(GetCurrentProcess(), p, n);
}

bool readable(const void* p, size_t n) {
    auto cur = reinterpret_cast<uintptr_t>(p);
    const uintptr_t end = cur + n;
    if (cur == 0 || end < cur) return false;
    while (cur < end) {
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQuery(reinterpret_cast<LPCVOID>(cur), &mbi, sizeof(mbi)) == 0) return false;
        if (mbi.State != MEM_COMMIT) return false;
        const DWORD prot = mbi.Protect & 0xFF;
        if (prot == PAGE_NOACCESS || prot == PAGE_EXECUTE || (mbi.Protect & PAGE_GUARD)) return false;
        cur = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    }
    return true;
}

bool executable(const void* p) {
    MEMORY_BASIC_INFORMATION mbi;
    if (!p || VirtualQuery(p, &mbi, sizeof(mbi)) == 0 || mbi.State != MEM_COMMIT) return false;
    const DWORD prot = mbi.Protect & 0xFF;
    return prot == PAGE_EXECUTE_READ || prot == PAGE_EXECUTE_READWRITE || prot == PAGE_EXECUTE_WRITECOPY;
}

void debug_output(const std::string& utf8) {
    std::u16string w = utf8_to_utf16(utf8);
    OutputDebugStringW(reinterpret_cast<const wchar_t*>(w.c_str()));
}

// A named CALLBACK (stdcall) function rather than a lambda: MSVC converts a
// captureless lambda to a stdcall pointer, but clang/GCC (MinGW) do not.
static BOOL CALLBACK collect_process_window(HWND w, LPARAM lp) {
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid != GetCurrentProcessId()) return TRUE;
    wchar_t cls[256];
    const int n = GetClassNameW(w, cls, 256);
    Window win;
    win.handle = reinterpret_cast<uintptr_t>(w);
    win.cls = narrow(cls, n > 0 ? static_cast<size_t>(n) : 0);
    reinterpret_cast<std::vector<Window>*>(lp)->push_back(win);
    return TRUE;
}

std::vector<Window> process_windows() {
    std::vector<Window> out;
    EnumWindows(collect_process_window, reinterpret_cast<LPARAM>(&out));
    return out;
}

bool call_on_window_thread(uintptr_t window, void (*fn)(void*), void* ctx) {
    HWND w = reinterpret_cast<HWND>(window);
    if (!IsWindow(w)) return false;
    // Subclassed once and left in place: another hook may have subclassed
    // the window after us, so removing ours could break its chain.
    if (!GetPropW(w, kProcProp)) {
        auto orig = reinterpret_cast<HANDLE>(GetWindowLongPtrW(w, GWLP_WNDPROC));
        if (!orig || !SetPropW(w, kProcProp, orig)) return false;
        auto prev = reinterpret_cast<HANDLE>(
            SetWindowLongPtrW(w, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&call_proc)));
        if (!prev) {
            RemovePropW(w, kProcProp);
            return false;
        }
        if (prev != orig) SetPropW(w, kProcProp, prev);
    }
    WindowCall call{fn, ctx};
    return SendMessageW(w, call_message(), kCallMagic, reinterpret_cast<LPARAM>(&call)) == 1;
}

} // namespace vnhook::plat
