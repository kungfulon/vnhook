// The Rosetta 2 fix for WoW64 (src/common/rosetta_wow64.h): the plan, on a
// copy of Wine 11.23's wow64cpu.dll layout; and, in the 32-bit Windows build,
// the fix itself (which only applies under Wine on Rosetta 2).
#include <cstring>
#include <map>
#include <vector>

#include "../src/common/rosetta_wow64.h"
#include "check.h"

#if defined(_WIN32) && !defined(_WIN64)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <winsock2.h>
#  include <windows.h>
#endif

using namespace vnhook::rosetta_wow64;

namespace {

// Wine 11.23's wow64cpu.dll as loaded at 0x7b700000.
constexpr uint32_t kText = 0x7b701000;
constexpr uint32_t kSyscallFn = 0x7b70110c;
constexpr uint32_t kUnixFn = 0x7b701210;
constexpr uint32_t kThunk = 0x7b705000;
constexpr uint16_t kCs64 = 0x33;
constexpr uint8_t kTail[] = {0x89, 0x54, 0x24, 0x04, 0x45, 0x8b, 0xb5, 0xc4, 0x00, 0x00,
                             0x00, 0x49, 0x87, 0xe6, 0x41, 0xff, 0x2e};

void put32(std::vector<uint8_t>& v, size_t at, uint32_t x) {
    for (int i = 0; i < 4; ++i) v[at + i] = static_cast<uint8_t>(x >> (8 * i));
}

uint32_t get32(const uint8_t* p) {
    return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24;
}

struct FakeProcess {
    std::map<uint32_t, std::vector<uint8_t>> regions;

    // `tail_shift` moves both functions' ends, to test where they land.
    explicit FakeProcess(uint32_t tail_shift = 0) {
        std::vector<uint8_t> text(0x1000, 0x90);
        // movl %edx,4(%rsp) at 0x7b70119e (syscall_32to64) and 0x7b701287 (unix_call_32to64)
        std::memcpy(&text[0x19e + tail_shift], kTail, sizeof kTail);
        std::memcpy(&text[0x287 + tail_shift], kTail, sizeof kTail);
        regions[kText] = text;

        std::vector<uint8_t> page(0x1000, 0);
        const uint8_t thunks[] = {0xff, 0x2d, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                  0xff, 0x2d, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        std::memcpy(page.data(), thunks, sizeof thunks);
        put32(page, 0x02, kThunk + 0x06);
        put32(page, 0x06, kSyscallFn);
        page[0x0a] = kCs64;
        put32(page, 0x0e, kThunk + 0x12);
        put32(page, 0x12, kUnixFn);
        page[0x16] = kCs64;
        regions[kThunk] = page;
    }

    uint8_t* at(uint32_t addr, size_t n) {
        for (auto& r : regions) {
            if (addr >= r.first && addr + n <= r.first + r.second.size()) return &r.second[addr - r.first];
        }
        return nullptr;
    }

    ReadFn reader() {
        return [this](uint32_t addr, void* out, size_t n) {
            const uint8_t* p = at(addr, n);
            if (p) std::memcpy(out, p, n);
            return p != nullptr;
        };
    }

    bool apply(const Plan& plan) {
        uint8_t* code = at(plan.code_addr, plan.code.size());
        if (!code) return false;
        std::memcpy(code, plan.code.data(), plan.code.size());
        for (const Swap& s : plan.swaps) {
            uint8_t* w = at(s.addr, 8);
            uint64_t now = 0;
            for (int i = 7; i >= 0; --i) now = now << 8 | w[i];
            if (s.addr % 8 || now != s.before) return false;
            for (int i = 0; i < 8; ++i) w[i] = static_cast<uint8_t>(s.after >> (8 * i));
        }
        return true;
    }
};

// Where a `jmp rel32` at `addr` goes.
uint32_t jmp_target(FakeProcess& p, uint32_t addr) {
    const uint8_t* j = p.at(addr, 5);
    return j[0] == 0xe9 ? addr + 5 + get32(j + 1) : 0;
}

} // namespace

TEST(rosetta_wow64_plans_lcall_entries_and_lretq_returns) {
    FakeProcess proc;
    const Plan plan = vnhook::rosetta_wow64::plan(kThunk, proc.reader());
    CHECK(plan.state == State::Unpatched);
    CHECK(plan.code_addr == kThunk + 0x100);
    CHECK(plan.swaps.size() == 4);
    for (const Swap& s : plan.swaps) CHECK(s.addr % 8 == 0);
    CHECK(proc.apply(plan));

    // The thunks: lcall through far pointers to the entry stubs.
    const uint8_t* page = proc.at(kThunk, 0x18);
    CHECK(page[0] == 0xff && page[1] == 0x1d && get32(page + 2) == kThunk + 0x100);
    CHECK(page[0x0c] == 0xff && page[0x0d] == 0x1d && get32(page + 0x0e) == kThunk + 0x108);
    CHECK(get32(page + 0x06) == kSyscallFn && get32(page + 0x12) == kUnixFn);  // untouched
    const uint8_t* far_sys = proc.at(kThunk + 0x100, 6);
    const uint8_t* far_unix = proc.at(kThunk + 0x108, 6);
    CHECK(get32(far_sys) == kThunk + 0x120 && far_sys[4] == kCs64 && far_sys[5] == 0);
    CHECK(get32(far_unix) == kThunk + 0x140 && far_unix[4] == kCs64 && far_unix[5] == 0);

    // The entry stubs: add $8,%esp / jmp *0(%rip) to where the ljmp went.
    const uint8_t enter[] = {0x83, 0xc4, 0x08, 0xff, 0x25, 0, 0, 0, 0};
    const uint8_t* e_sys = proc.at(kThunk + 0x120, 17);
    const uint8_t* e_unix = proc.at(kThunk + 0x140, 17);
    CHECK(std::memcmp(e_sys, enter, sizeof enter) == 0);
    CHECK(get32(e_sys + 9) == kSyscallFn && get32(e_sys + 13) == 0);
    CHECK(std::memcmp(e_unix, enter, sizeof enter) == 0);
    CHECK(get32(e_unix + 9) == kUnixFn && get32(e_unix + 13) == 0);

    // Both returns jump to the lretq stub, which starts with the instruction
    // the jmp replaced; the xchg and the ljmp after it stay as they were.
    CHECK(jmp_target(proc, 0x7b7011a2) == kThunk + 0x160);
    CHECK(jmp_target(proc, 0x7b70128b) == kThunk + 0x160);
    CHECK(std::memcmp(proc.at(0x7b7011a2 + 5, 8), kTail + 9, 8) == 0);
    CHECK(std::memcmp(proc.at(0x7b70128b + 5, 8), kTail + 9, 8) == 0);
    const uint8_t* ret = proc.at(kThunk + 0x160, 32);
    CHECK(std::memcmp(ret, kTail + 4, 10) == 0);
    CHECK(ret[30] == 0x48 && ret[31] == 0xcb);  // lretq
}

TEST(rosetta_wow64_knows_it_already_applied) {
    FakeProcess proc;
    CHECK(proc.apply(vnhook::rosetta_wow64::plan(kThunk, proc.reader())));
    const Plan again = vnhook::rosetta_wow64::plan(kThunk, proc.reader());
    CHECK(again.state == State::Patched);
    CHECK(again.swaps.empty());
}

TEST(rosetta_wow64_leaves_a_fixed_wow64cpu_alone) {
    // A wow64cpu.dll with CrossOver's fix built in enters with lcall already.
    FakeProcess proc;
    proc.at(kThunk, 2)[1] = 0x1d;
    const Plan plan = vnhook::rosetta_wow64::plan(kThunk, proc.reader());
    CHECK(plan.state == State::OtherFix);
    CHECK(plan.swaps.empty());
}

TEST(rosetta_wow64_changes_nothing_it_does_not_recognize) {
    {
        FakeProcess proc;
        proc.at(kThunk + 0x800, 1)[0] = 1;  // something else lives in the page
        CHECK(vnhook::rosetta_wow64::plan(kThunk, proc.reader()).state == State::Unknown);
    }
    {
        FakeProcess proc;
        proc.at(0x7b701287 + 14, 1)[0] = 0xc3;  // unix_call_32to64 ends differently
        const Plan plan = vnhook::rosetta_wow64::plan(kThunk, proc.reader());
        CHECK(plan.state == State::Unknown);
        CHECK(plan.swaps.empty());
    }
    {
        FakeProcess proc(4);  // the jmp would straddle two aligned words
        CHECK(vnhook::rosetta_wow64::plan(kThunk, proc.reader()).state == State::Unknown);
    }
    {
        FakeProcess proc;
        CHECK(vnhook::rosetta_wow64::plan(0, proc.reader()).state == State::Unknown);
        CHECK(vnhook::rosetta_wow64::plan(kThunk + 0x10, proc.reader()).state == State::Unknown);
        CHECK(vnhook::rosetta_wow64::plan(0x10000000, proc.reader()).state == State::Unknown);  // unreadable
    }
}

#if defined(_WIN32) && !defined(_WIN64)
TEST(rosetta_wow64_fix_survives_writes_to_code_that_ran) {
    const Result first = apply();
    if (first.outcome == Outcome::NotNeeded || first.outcome == Outcome::Off) return;  // not Wine on Rosetta
    CHECK(first.outcome == Outcome::Applied || first.outcome == Outcome::AlreadyApplied);
    if (first.outcome != Outcome::Applied && first.outcome != Outcome::AlreadyApplied) {
        std::printf("  %s\n", first.message.c_str());
        return;
    }

    // Without the fix this hangs on the second stub under Rosetta 2: a plain
    // write into a page whose code has run, then a system call.
    auto* page = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    CHECK(page != nullptr);
    if (!page) return;
    const uint8_t stub[] = {0x8b, 0x44, 0x24, 0x04, 0x40, 0xc3};  // mov eax,[esp+4] / inc eax / ret
    WSADATA wsa;
    const bool sockets = WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    int good = 0;
    for (int i = 0; i < 100; ++i) {
        uint8_t* s = page + (i * 32) % 4096;
        std::memcpy(s, stub, sizeof stub);
        FlushInstructionCache(GetCurrentProcess(), s, sizeof stub);
        good += reinterpret_cast<int(__cdecl*)(int)>(s)(i) == i + 1;
        char host[256];
        if (sockets) gethostname(host, sizeof host);  // a Unix call in Wine
    }
    CHECK(good == 100);
    if (sockets) WSACleanup();
    VirtualFree(page, 0, MEM_RELEASE);
    CHECK(apply().outcome == Outcome::AlreadyApplied);
}
#endif
