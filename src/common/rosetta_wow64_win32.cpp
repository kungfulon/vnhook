// rosetta_wow64::apply() for 32-bit Windows programs: the hook DLL and the
// injector. On anything but Wine on Rosetta 2 it only finds it isn't needed.
#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#if defined(_MSC_VER)
#  include <intrin.h>
#else
#  include <cpuid.h>
#endif

#include <cstring>

#include "rosetta_wow64.h"

namespace vnhook::rosetta_wow64 {

namespace {

// Rosetta 2 reports its CPU as "VirtualApple @ 2.50GHz processor".
bool under_rosetta() {
    unsigned r[12] = {};
#if defined(_MSC_VER)
    int max[4];
    __cpuid(max, 0x80000000);
    if (static_cast<unsigned>(max[0]) < 0x80000004) return false;
    for (int i = 0; i < 3; ++i) __cpuid(reinterpret_cast<int*>(r + 4 * i), 0x80000002 + i);
#else
    if (__get_cpuid_max(0x80000000, nullptr) < 0x80000004) return false;
    for (unsigned i = 0; i < 3; ++i) __get_cpuid(0x80000002 + i, &r[4 * i], &r[4 * i + 1], &r[4 * i + 2], &r[4 * i + 3]);
#endif
    char brand[sizeof r + 1] = {};
    std::memcpy(brand, r, sizeof r);
    return std::strstr(brand, "VirtualApple") != nullptr;
}

std::string env(const char* name) {
    char buf[16];
    const DWORD n = GetEnvironmentVariableA(name, buf, sizeof buf);
    return n && n < sizeof buf ? std::string(buf, n) : std::string();
}

// Committed, readable memory only: the addresses come out of Wine's code.
bool read_here(uint32_t addr, void* out, size_t n) {
    const DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                           PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    uintptr_t at = addr;
    const uintptr_t end = at + n;
    while (at < end) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(reinterpret_cast<void*>(at), &mbi, sizeof mbi)) return false;
        if (mbi.State != MEM_COMMIT || (mbi.Protect & PAGE_GUARD) || !(mbi.Protect & readable)) return false;
        at = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    }
    std::memcpy(out, reinterpret_cast<const void*>(static_cast<uintptr_t>(addr)), n);
    return true;
}

struct Unprotected {
    void* page;
    DWORD old;
};

} // namespace

Result apply() {
    const std::string mode = env("VNHOOK_ROSETTA_FIX");
    if (mode == "0") return {Outcome::Off, "off (VNHOOK_ROSETTA_FIX=0)"};
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll || !GetProcAddress(ntdll, "wine_get_version")) return {Outcome::NotNeeded, "not running under Wine"};
    if (mode != "1" && !under_rosetta()) return {Outcome::NotNeeded, "not running under Rosetta 2"};
    const auto* transition = reinterpret_cast<const uint32_t*>(GetProcAddress(ntdll, "Wow64Transition"));
    if (!transition) return {Outcome::NotNeeded, "this Wine has no WoW64 thunks"};

    const Plan p = plan(*transition, read_here);
    switch (p.state) {
    case State::Patched: return {Outcome::AlreadyApplied, "already applied"};
    case State::OtherFix: return {Outcome::NotNeeded, p.detail};
    case State::Unknown: return {Outcome::Failed, "not applied: " + p.detail};
    case State::Unpatched: break;
    }

    // Writable first: from the first write to the last switch there is no
    // system call. These are writes to code that has run, which can upset this
    // thread's next switch to 64-bit code; that one then takes the new path.
    std::vector<Unprotected> pages;
    auto unprotect = [&pages](uint32_t addr) {
        void* page = reinterpret_cast<void*>(static_cast<uintptr_t>(addr & ~0xfffu));
        for (const auto& u : pages) {
            if (u.page == page) return true;
        }
        DWORD old = 0;
        if (!VirtualProtect(page, 0x1000, PAGE_EXECUTE_READWRITE, &old)) return false;
        pages.push_back({page, old});
        return true;
    };
    bool ok = unprotect(p.code_addr);
    for (const Swap& s : p.swaps) ok = ok && unprotect(s.addr);
    size_t done = 0;
    if (ok) {
        std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(p.code_addr)), p.code.data(), p.code.size());
        for (const Swap& s : p.swaps) {
            auto* word = reinterpret_cast<volatile LONG64*>(static_cast<uintptr_t>(s.addr));
            if (InterlockedCompareExchange64(word, static_cast<LONG64>(s.after), static_cast<LONG64>(s.before)) !=
                static_cast<LONG64>(s.before)) {
                break;
            }
            ++done;
        }
    }
    const DWORD err = ok ? 0 : GetLastError();
    for (const auto& u : pages) {
        DWORD ignored = 0;
        VirtualProtect(u.page, 0x1000, u.old, &ignored);
    }
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);

    if (!ok) return {Outcome::Failed, "not applied: VirtualProtect failed (error " + std::to_string(err) + ")"};
    if (done != p.swaps.size()) {
        // Each switch keeps the transitions working, so a partial fix is safe.
        return {Outcome::Failed, "partly applied: Wine's code changed under it (" + std::to_string(done) + " of " +
                                     std::to_string(p.swaps.size()) + " switches made)"};
    }
    return {Outcome::Applied, "applied: WoW64 system calls now enter 64-bit code with lcall and return with lretq"};
}

} // namespace vnhook::rosetta_wow64
