// Exercises the 64-bit entry stub on real x64 code: functions written as
// bytes, hooked, then called through function pointers.
#include <cstring>

#include "../src/hook/callhook.h"
#include "../src/hook/platform.h"
#include "check.h"

using namespace vnhook;

TEST(callhook_x64_displaced_code_takes_whole_prologue_instructions) {
    // Summer Pockets REFLECTION BLUE's show(): mov [rsp+10h], rdx / push rbx
    const uint8_t show[] = {0x48, 0x89, 0x54, 0x24, 0x10, 0x53, 0x57, 0x41, 0x54};
    CHECK(displaced_code(show, sizeof(show)).length == 5);
    CHECK(!displaced_code(show, sizeof(show)).jumps);
    // mov rax, rsp / mov [rax+10h], rbx
    const uint8_t frame[] = {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x10, 0x48, 0x89, 0x70, 0x18};
    CHECK(displaced_code(frame, sizeof(frame)).length == 7);
    // push rbx (with a REX prefix) / sub rsp, 20h
    const uint8_t rex_push[] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xD9};
    CHECK(displaced_code(rex_push, sizeof(rex_push)).length == 6);
    // push rbp / push r14 / lea rbp, [rsp-58h] / sub rsp, 158h
    const uint8_t lea[] = {0x55, 0x41, 0x56, 0x48, 0x8D, 0x6C, 0x24, 0xA8, 0x48, 0x81, 0xEC, 0x58, 0x01, 0x00, 0x00};
    CHECK(displaced_code(lea, sizeof(lea)).length == 8);
    // movaps [rax-38h], xmm6 after mov rax, rsp
    const uint8_t sse[] = {0x48, 0x8B, 0xC4, 0x0F, 0x29, 0x70, 0xC8, 0x90};
    CHECK(displaced_code(sse, sizeof(sse)).length == 7);
    // xor eax, eax / mov ecx, 5
    const uint8_t imm[] = {0x33, 0xC0, 0xB9, 0x05, 0x00, 0x00, 0x00};
    CHECK(displaced_code(imm, sizeof(imm)).length == 7);

    // Another program's hooks end the displaced code: Steam's jmp rel32,
    const uint8_t steam[] = {0xE9, 0x45, 0x7C, 0xF7, 0xFF, 0x48, 0x89, 0x74, 0x24, 0x18};
    Displaced d = displaced_code(steam, sizeof(steam));
    CHECK(d.length == 5 && d.jumps && d.jump_at == 0);
    // jmp [rip+0] / dq target,
    const uint8_t abs[] = {0xFF, 0x25, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8};
    d = displaced_code(abs, sizeof(abs));
    CHECK(d.length == 6 && d.jumps && d.jump_at == 0);
    // and mov rax, imm64 / jmp rax after a push.
    const uint8_t movabs[] = {0x55, 0x48, 0xB8, 1, 2, 3, 4, 5, 6, 7, 8, 0xFF, 0xE0};
    d = displaced_code(movabs, sizeof(movabs));
    CHECK(d.length == 13 && d.jumps && d.jump_at == 1);

    // RIP-relative operands would point elsewhere from the stub: refused.
    const uint8_t rip[] = {0x48, 0x8B, 0x05, 0x10, 0x00, 0x00, 0x00, 0x90};
    CHECK(displaced_code(rip, sizeof(rip)).length == 0);
    const uint8_t rip_later[] = {0x53, 0x48, 0x8D, 0x0D, 0x10, 0x00, 0x00, 0x00};
    CHECK(displaced_code(rip_later, sizeof(rip_later)).length == 0);
    // call rel32 and jmp rel8: refused
    const uint8_t call[] = {0xE8, 0, 0, 0, 0, 0x55};
    CHECK(displaced_code(call, sizeof(call)).length == 0);
    const uint8_t short_jump[] = {0x55, 0xEB, 0x02, 0x90, 0x90, 0x90};
    CHECK(displaced_code(short_jump, sizeof(short_jump)).length == 0);
    // instruction cut off by the end of the buffer
    CHECK(displaced_code(show, 4).length == 0);
    CHECK(displaced_code(steam, 4).length == 0);
}

namespace {

int g_hits = 0;
uint64_t g_args[5] = {};

void on_entry(void* user, Regs* r) {
    ++g_hits;
    for (int k = 0; k < 5; ++k) g_args[k] = entry_arg(r, k);
    *static_cast<int*>(user) += 1;
    // Use the SSE registers the way a handler might; the stub restores them.
    volatile double x = 1.5;
    volatile double y = x * 3.25 + static_cast<double>(g_hits);
    (void)y;
}

void on_entry_newer(void* user, Regs*) {
    *static_cast<int*>(user) += 100;
}

using SubFn = int64_t (*)(int64_t, int64_t, int64_t, int64_t, int64_t);
using AddFn = double (*)(double, double);

uint8_t* exec_page() {
    return static_cast<uint8_t*>(plat::alloc_exec(4096));
}

} // namespace

TEST(callhook_x64_entry_stub_runs_handler_then_function) {
    uint8_t* mem = exec_page();
    CHECK(mem != nullptr);
    if (!mem) return;
    // int64 f(a, b, c, d, e) = b - a + e:
    //   mov [rsp+8], rbx / push rdi / sub rsp, 20h / mov rax, rdx / sub rax, rcx /
    //   add rax, [rsp+50h] (e) / add rsp, 20h / pop rdi / mov rbx, [rsp+8] / ret
    const uint8_t fn[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xD0,
                          0x48, 0x29, 0xC8, 0x48, 0x03, 0x44, 0x24, 0x50, 0x48, 0x83, 0xC4, 0x20, 0x5F,
                          0x48, 0x8B, 0x5C, 0x24, 0x08, 0xC3};
    std::memcpy(mem, fn, sizeof(fn));
    plat::flush_code(mem, sizeof(fn));
    auto f = reinterpret_cast<SubFn>(mem);
    CHECK(f(3, 10, 0, 0, 100) == 107);

    int count = 0;
    bool took_over = true;
    std::string err;
    CHECK(hook_entry(mem, on_entry, &count, took_over, err));
    CHECK(!took_over);
    CHECK(mem[0] == 0xE9);
    CHECK(f(3, 10, 20, 30, 100) == 107);
    CHECK(count == 1);
    CHECK(g_hits == 1);
    CHECK(g_args[0] == 3 && g_args[1] == 10 && g_args[2] == 20 && g_args[3] == 30 && g_args[4] == 100);
    CHECK(f(5, 6, 0, 0, 1) == 2);
    CHECK(g_args[0] == 5);

    // A newer copy re-hooking the same entry points the existing stub at itself.
    CHECK(hook_entry(mem, on_entry_newer, &count, took_over, err));
    CHECK(took_over);
    count = 0;
    CHECK(f(1, 2, 0, 0, 0) == 1);
    CHECK(count == 100);
    CHECK(g_hits == 2);  // the first handler no longer runs

    uint8_t* other = mem + 256;
    const uint8_t unknown[32] = {0xE8, 0, 0, 0, 0, 0xC3};
    std::memcpy(other, unknown, sizeof(unknown));
    CHECK(!hook_entry(other, on_entry, &count, took_over, err));
    CHECK(err.find("E8 00 00") != std::string::npos);
}

TEST(callhook_x64_entry_stub_keeps_sse_arguments) {
    uint8_t* mem = exec_page();
    CHECK(mem != nullptr);
    if (!mem) return;
    // double f(a, b) = a + b: mov [rsp+8], rbx / addsd xmm0, xmm1 / ret
    const uint8_t fn[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0xF2, 0x0F, 0x58, 0xC1, 0xC3};
    std::memcpy(mem, fn, sizeof(fn));
    plat::flush_code(mem, sizeof(fn));
    auto f = reinterpret_cast<AddFn>(mem);
    int count = 0;
    bool took_over = false;
    std::string err;
    CHECK(hook_entry(mem, on_entry, &count, took_over, err));
    CHECK(f(1.25, 2.5) == 3.75);
    CHECK(count == 1);
}

namespace {

int64_t g_foreign_hits = 0;

} // namespace

TEST(callhook_x64_entry_hook_runs_ahead_of_another_programs_hook) {
    // Steam's overlay: jmp rel32 to a trampoline next to the function, which
    // counts, runs the displaced instruction and jumps back.
    uint8_t* mem = exec_page();
    CHECK(mem != nullptr);
    if (!mem) return;
    const uint8_t fn[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xD0,
                          0x48, 0x29, 0xC8, 0x48, 0x03, 0x44, 0x24, 0x50, 0x48, 0x83, 0xC4, 0x20, 0x5F,
                          0x48, 0x8B, 0x5C, 0x24, 0x08, 0xC3};
    std::memcpy(mem, fn, sizeof(fn));
    // trampoline: push rax / mov rax, &counter / inc qword [rax] / pop rax /
    //             mov [rsp+8], rbx / jmp [rip+0] / dq fn+5
    uint8_t* foreign = mem + 128;
    std::vector<uint8_t> t = {0x50, 0x48, 0xB8};
    const auto counter = reinterpret_cast<uint64_t>(&g_foreign_hits);
    for (int i = 0; i < 8; ++i) t.push_back(static_cast<uint8_t>(counter >> (8 * i)));
    const uint8_t rest[] = {0x48, 0xFF, 0x00, 0x58, 0x48, 0x89, 0x5C, 0x24, 0x08, 0xFF, 0x25, 0, 0, 0, 0};
    t.insert(t.end(), rest, rest + sizeof(rest));
    const auto back = reinterpret_cast<uint64_t>(mem + 5);
    for (int i = 0; i < 8; ++i) t.push_back(static_cast<uint8_t>(back >> (8 * i)));
    std::memcpy(foreign, t.data(), t.size());
    const auto to_foreign = static_cast<int32_t>(foreign - (mem + 5));
    mem[0] = 0xE9;
    std::memcpy(mem + 1, &to_foreign, 4);
    plat::flush_code(mem, 4096);

    auto f = reinterpret_cast<SubFn>(mem);
    CHECK(f(3, 10, 0, 0, 0) == 7);
    CHECK(g_foreign_hits == 1);

    int count = 0;
    bool took_over = true;
    std::string err;
    CHECK(hook_entry(mem, on_entry, &count, took_over, err));
    CHECK(!took_over);
    CHECK(f(4, 10, 0, 0, 0) == 6);
    CHECK(count == 1);           // ours first,
    CHECK(g_foreign_hits == 2);  // then theirs, then the function
    CHECK(g_args[0] == 4 && g_args[1] == 10);
}

TEST(callhook_x64_stub_follows_a_jump_through_a_pointer) {
    // jmp [rip+disp32] through a pointer elsewhere, which its owner may change.
    uint8_t* mem = exec_page();
    CHECK(mem != nullptr);
    if (!mem) return;
    // two functions: ret 1 and ret 2 (mov eax, n / ret)
    const uint8_t one[] = {0xB8, 1, 0, 0, 0, 0xC3};
    const uint8_t two[] = {0xB8, 2, 0, 0, 0, 0xC3};
    std::memcpy(mem + 512, one, sizeof(one));
    std::memcpy(mem + 576, two, sizeof(two));
    auto* cell = reinterpret_cast<uint64_t*>(mem + 1024);
    *cell = reinterpret_cast<uint64_t>(mem + 512);
    // entry: jmp [rip+disp] -> cell
    const auto disp = static_cast<int32_t>(reinterpret_cast<uint8_t*>(cell) - (mem + 6));
    mem[0] = 0xFF;
    mem[1] = 0x25;
    std::memcpy(mem + 2, &disp, 4);
    plat::flush_code(mem, 4096);
    using Fn = int (*)();
    auto f = reinterpret_cast<Fn>(mem);
    CHECK(f() == 1);

    int count = 0;
    bool took_over = false;
    std::string err;
    CHECK(hook_entry(mem, on_entry, &count, took_over, err));
    CHECK(f() == 1);
    CHECK(count == 1);
    *cell = reinterpret_cast<uint64_t>(mem + 576);
    CHECK(f() == 2);
    CHECK(count == 2);
}
