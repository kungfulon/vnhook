// Exercises the generated stub on real x86 code: a thiscall-style callee and a
// caller containing the `call rel32` we retarget.
#include <cstring>

#include "../src/hook/callhook.h"
#include "../src/hook/platform.h"
#include "check.h"

using namespace vnhook;

namespace {

int g_hits = 0;
uint32_t g_ecx = 0;
uint32_t g_eax = 0;
int g_value_seen = 0;

void VNHOOK_HANDLER on_after(void* user, Regs* r) {
    ++g_hits;
    g_ecx = r->ecx;
    g_eax = r->eax;
    g_value_seen = *reinterpret_cast<int*>(static_cast<uintptr_t>(r->ecx));
    *static_cast<int*>(user) = 1;
    r->eax = 0xDEAD;  // POPAD loads this back, so the caller sees it
}

using CallerFn = int(VNHOOK_CDECL*)(int*);

} // namespace

TEST(callhook_after_stub_runs_callee_then_handler) {
    auto* mem = static_cast<uint8_t*>(plat::alloc_exec(4096));
    CHECK(mem != nullptr);
    if (!mem) return;

    // callee: mov dword ptr [ecx], 42 / mov eax, 7 / ret
    const uint8_t callee[] = {0xC7, 0x01, 0x2A, 0x00, 0x00, 0x00, 0xB8, 0x07, 0x00, 0x00, 0x00, 0xC3};
    std::memcpy(mem, callee, sizeof(callee));

    // caller(int* p): push ebx / mov ebx, 0x11223344 / mov ecx, [esp+8] /
    //                 call callee / cmp ebx, 0x11223344 / jne bad / pop ebx / ret /
    //          bad:   mov eax, -1 / pop ebx / ret
    uint8_t* caller = mem + 64;
    uint8_t code[] = {0x53, 0xBB, 0x44, 0x33, 0x22, 0x11, 0x8B, 0x4C, 0x24, 0x08, 0xE8, 0, 0, 0, 0,
                      0x81, 0xFB, 0x44, 0x33, 0x22, 0x11, 0x75, 0x02, 0x5B, 0xC3,
                      0xB8, 0xFF, 0xFF, 0xFF, 0xFF, 0x5B, 0xC3};
    uint8_t* site = caller + 10;
    std::memcpy(caller, code, sizeof(code));
    const uint32_t rel = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(mem)) -
                         static_cast<uint32_t>(reinterpret_cast<uintptr_t>(site) + 5);
    std::memcpy(site + 1, &rel, 4);
    plat::flush_code(mem, 4096);

    auto fn = reinterpret_cast<CallerFn>(caller);
    int value = 0;
    CHECK(fn(&value) == 7);  // unhooked
    CHECK(value == 42);

    int flag = 0;
    std::string err;
    CHECK(call_target(site) == static_cast<uint32_t>(reinterpret_cast<uintptr_t>(mem)));
    CHECK(hook_call_after(site, on_after, &flag, err));
    CHECK(call_target(site) != static_cast<uint32_t>(reinterpret_cast<uintptr_t>(mem)));

    value = 0;
    // The handler overwrote regs->eax, and POPAD restores that slot: the hook
    // can change the callee's result. Here it proves the register frame is live.
    CHECK(fn(&value) == 0xDEAD);
    CHECK(value == 42);
    CHECK(flag == 1);
    CHECK(g_hits == 1);
    CHECK(g_ecx == static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&value)));
    CHECK(g_eax == 7);
    CHECK(g_value_seen == 42);

    // A second call goes through the stub again and EBX survives (no -1).
    CHECK(fn(&value) == 0xDEAD);
    CHECK(g_hits == 2);

    std::string err2;
    CHECK(!hook_call_after(caller, on_after, &flag, err2));  // not an E8
}
