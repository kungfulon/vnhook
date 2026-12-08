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

namespace {

int g_entry_hits = 0;
uint32_t g_entry_args[2] = {};

void VNHOOK_HANDLER on_entry(void* user, Regs* r) {
    ++g_entry_hits;
    g_entry_args[0] = entry_arg(r, 0);
    g_entry_args[1] = entry_arg(r, 1);
    *static_cast<int*>(user) += 1;
}

void VNHOOK_HANDLER on_entry_newer(void* user, Regs*) {
    *static_cast<int*>(user) += 100;
}

using EntryFn = int(VNHOOK_CDECL*)(int, int);

} // namespace

TEST(callhook_displaced_code_takes_whole_prologue_instructions) {
    // Mono's JIT: push ebp / mov ebp, esp / push ebx / push edi / push esi / sub esp, 2Ch
    const uint8_t mono[] = {0x55, 0x8B, 0xEC, 0x53, 0x57, 0x56, 0x83, 0xEC, 0x2C, 0x8B, 0x7D, 0x08};
    CHECK(displaced_code(mono, sizeof(mono)).length == 5);
    CHECK(!displaced_code(mono, sizeof(mono)).jumps);
    // push ebp / mov ebp, esp / sub esp, 8
    const uint8_t small[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x8B, 0x45, 0x08};
    CHECK(displaced_code(small, sizeof(small)).length == 6);
    // push ebp / mov ebp, esp / mov eax, [ebp+8]
    const uint8_t load[] = {0x55, 0x89, 0xE5, 0x8B, 0x45, 0x08};
    CHECK(displaced_code(load, sizeof(load)).length == 6);
    // Windows' hot-patchable entry: mov edi, edi / push ebp / mov ebp, esp
    const uint8_t hotpatch[] = {0x8B, 0xFF, 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8};
    CHECK(displaced_code(hotpatch, sizeof(hotpatch)).length == 5);
    // MinGW: push esi / mov eax, [esp+8] / push ebx
    const uint8_t gcc[] = {0x56, 0x8B, 0x44, 0x24, 0x08, 0x53};
    CHECK(displaced_code(gcc, sizeof(gcc)).length == 5);
    // sub esp, imm32
    const uint8_t big[] = {0x81, 0xEC, 0x00, 0x01, 0x00, 0x00};
    CHECK(displaced_code(big, sizeof(big)).length == 6);
    // Another program's hook (jmp rel32) is taken whole and ends the code.
    const uint8_t hooked[] = {0xE9, 0x65, 0x9C, 0xB6, 0x03, 0x83, 0xE4, 0xF8};
    CHECK(displaced_code(hooked, sizeof(hooked)).length == 5);
    CHECK(displaced_code(hooked, sizeof(hooked)).jumps);
    const uint8_t late_jump[] = {0x55, 0xE9, 0, 0, 0, 0};
    CHECK(displaced_code(late_jump, sizeof(late_jump)).length == 6);
    CHECK(displaced_code(late_jump, sizeof(late_jump)).jumps);
    // call rel32 first: position-dependent, refused
    const uint8_t call[] = {0xE8, 0, 0, 0, 0, 0x55};
    CHECK(displaced_code(call, sizeof(call)).length == 0);
    // push ebp / jmp rel8: refused
    const uint8_t jump[] = {0x55, 0xEB, 0x02, 0x90, 0x90, 0x90};
    CHECK(displaced_code(jump, sizeof(jump)).length == 0);
    // mov eax, [ecx+8] (memory operand, not register to register): refused
    const uint8_t mem[] = {0x8B, 0x41, 0x08, 0x55, 0x55, 0x55};
    CHECK(displaced_code(mem, sizeof(mem)).length == 0);
    // instruction cut off by the end of the buffer
    CHECK(displaced_code(mono, 3).length == 0);
    CHECK(displaced_code(hooked, 4).length == 0);
}

TEST(callhook_entry_stub_runs_handler_then_function) {
    auto* mem = static_cast<uint8_t*>(plat::alloc_exec(4096));
    CHECK(mem != nullptr);
    if (!mem) return;
    // int f(int a, int b): push ebp / mov ebp, esp / push ebx / push edi / push esi / sub esp, 2Ch /
    //                      mov eax, [ebp+0Ch] / sub eax, [ebp+8] / add esp, 2Ch / pop esi / pop edi /
    //                      pop ebx / pop ebp / ret
    const uint8_t fn[] = {0x55, 0x8B, 0xEC, 0x53, 0x57, 0x56, 0x83, 0xEC, 0x2C, 0x8B, 0x45, 0x0C, 0x2B, 0x45, 0x08,
                          0x83, 0xC4, 0x2C, 0x5E, 0x5F, 0x5B, 0x5D, 0xC3};
    std::memcpy(mem, fn, sizeof(fn));
    plat::flush_code(mem, sizeof(fn));
    auto f = reinterpret_cast<EntryFn>(mem);
    CHECK(f(3, 10) == 7);

    int count = 0;
    bool took_over = true;
    std::string err;
    CHECK(hook_entry(mem, on_entry, &count, took_over, err));
    CHECK(!took_over);
    CHECK(mem[0] == 0xE9);
    CHECK(f(3, 10) == 7);
    CHECK(count == 1);
    CHECK(g_entry_hits == 1);
    CHECK(g_entry_args[0] == 3);
    CHECK(g_entry_args[1] == 10);
    CHECK(f(5, 6) == 1);
    CHECK(g_entry_args[0] == 5);

    // A newer copy re-hooking the same entry points the existing stub at itself.
    CHECK(hook_entry(mem, on_entry_newer, &count, took_over, err));
    CHECK(took_over);
    count = 0;
    CHECK(f(1, 2) == 1);
    CHECK(count == 100);
    CHECK(g_entry_hits == 2);  // the first handler no longer runs

    uint8_t* other = mem + 256;
    const uint8_t unknown[] = {0xE8, 0, 0, 0, 0, 0xC3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    std::memcpy(other, unknown, sizeof(unknown));
    CHECK(!hook_entry(other, on_entry, &count, took_over, err));
    CHECK(err.find("E8 00 00") != std::string::npos);
}

namespace {

int g_foreign_hits = 0;

} // namespace

TEST(callhook_entry_hook_runs_ahead_of_another_programs_hook) {
    auto* mem = static_cast<uint8_t*>(plat::alloc_exec(4096));
    CHECK(mem != nullptr);
    if (!mem) return;
    // int f(int a, int b) with a hot-patchable entry: mov edi, edi / push ebp / mov ebp, esp /
    //                      mov eax, [ebp+0Ch] / sub eax, [ebp+8] / pop ebp / ret
    const uint8_t fn[] = {0x8B, 0xFF, 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x0C, 0x2B, 0x45, 0x08, 0x5D, 0xC3};
    std::memcpy(mem, fn, sizeof(fn));
    // Another program's hook: inc dword [counter] / the displaced 5 bytes / jmp f+5
    uint8_t* foreign = mem + 128;
    const auto counter = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&g_foreign_hits));
    uint8_t hook[] = {0xFF, 0x05, 0, 0, 0, 0, 0x8B, 0xFF, 0x55, 0x8B, 0xEC, 0xE9, 0, 0, 0, 0};
    std::memcpy(hook + 2, &counter, 4);
    const uint32_t back = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(mem + 5)) -
                          static_cast<uint32_t>(reinterpret_cast<uintptr_t>(foreign + sizeof(hook)));
    std::memcpy(hook + 12, &back, 4);
    std::memcpy(foreign, hook, sizeof(hook));
    const uint32_t to_foreign = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(foreign)) -
                                static_cast<uint32_t>(reinterpret_cast<uintptr_t>(mem + 5));
    mem[0] = 0xE9;
    std::memcpy(mem + 1, &to_foreign, 4);
    plat::flush_code(mem, 4096);

    auto f = reinterpret_cast<EntryFn>(mem);
    CHECK(f(3, 10) == 7);
    CHECK(g_foreign_hits == 1);

    int count = 0;
    bool took_over = true;
    std::string err;
    CHECK(hook_entry(mem, on_entry, &count, took_over, err));
    CHECK(!took_over);
    CHECK(f(4, 10) == 6);
    CHECK(count == 1);           // ours first,
    CHECK(g_foreign_hits == 2);  // then theirs, then the function
    CHECK(g_entry_args[0] == 4 && g_entry_args[1] == 10);
}
