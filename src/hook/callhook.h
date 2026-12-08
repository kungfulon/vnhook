// Call-site and entry hooks for 32-bit x86.
//
// For engine code we retarget one `call rel32` instruction to a small stub
// generated at runtime: the stub runs the original callee and then hands the
// register state to a C++ callback. That needs no instruction decoding or
// relocation. Code compiled at run time (Mono's JIT) has no fixed call sites to
// find, and a system DLL's methods are shared with other programs' hooks, so
// there we hook the function's entry instead: its prologue is made of a few
// position-independent instructions (push ebp / mov ebp, esp / ...), or of
// another hook's jmp, which the stub runs after the callback. Generating the
// stubs as bytes keeps this independent of the compiler (no inline asm /
// naked functions).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#if defined(_MSC_VER)
#  define VNHOOK_CDECL __cdecl
#  define VNHOOK_HANDLER __cdecl
#elif defined(__GNUC__) && defined(__i386__)
#  define VNHOOK_CDECL __attribute__((cdecl))
// The game only guarantees 4-byte stack alignment.
#  define VNHOOK_HANDLER __attribute__((cdecl, force_align_arg_pointer))
#else
#  define VNHOOK_CDECL
#  define VNHOOK_HANDLER
#endif

namespace vnhook {

// Register snapshot in PUSHAD order, followed by EFLAGS. `esp` is the value
// before PUSHAD; the stub's return address is at esp + 4.
struct Regs {
    uint32_t edi, esi, ebp, esp, ebx, edx, ecx, eax;
    uint32_t eflags;
};

using CallHookFn = void(VNHOOK_CDECL*)(void* user, Regs* regs);

// Destination of the `E8 rel32` instruction at `site`.
uint32_t call_target(const uint8_t* site);

// Machine code for a stub located at `stub_addr` that calls `target`, then
// fn(user, &regs) with ECX holding the value it had before the call and EAX
// the callee's return value. Exposed for testing.
std::vector<uint8_t> build_after_stub(uint32_t stub_addr, uint32_t target, uint32_t fn, uint32_t user);

// Retargets the call at `site` to a stub that calls the original callee and
// then `fn`. Only valid when the callee takes no stack arguments (thiscall /
// fastcall with register arguments only): the stub pushes ECX on the stack
// across the call.
bool hook_call_after(uint8_t* site, CallHookFn fn, void* user, std::string& err);

// The whole instructions at the start of a function that an entry hook
// displaces: at least 5 bytes (a jmp rel32) of push reg, mov reg, reg,
// sub/and esp, imm and mov reg, [ebp/esp+disp8], or a jmp rel32 that another
// program's hook put there. Only these are known to run unchanged at another
// address (the jmp once its offset is adjusted); length 0 if something else
// comes first.
struct Displaced {
    size_t length = 0;
    bool jumps = false;  // ends with a jmp rel32
};
Displaced displaced_code(const uint8_t* code, size_t available);

// Machine code for a stub located at `stub_addr` that calls fn(user, &regs)
// with the registers as they were at the function's entry, then runs the
// displaced instructions (`code`, which run at `code_addr`) and continues
// after them, or where their jmp went. Exposed for testing.
std::vector<uint8_t> build_entry_stub(uint32_t stub_addr, const uint8_t* code, uint32_t code_addr,
                                      const Displaced& d, uint32_t fn, uint32_t user);

// Makes the function at `entry` call fn(user, &regs) before it runs, ahead of
// any hook another program put there. If an earlier copy of vnhook already
// hooked it, its stub is pointed at `fn` and `user` instead, so the newest
// copy takes over. `took_over` says which. The jmp is written atomically when
// the entry is aligned; a thread that is inside the first instructions at
// that moment is not protected, so prefer the thread that alone runs the
// function.
bool hook_entry(uint8_t* entry, CallHookFn fn, void* user, bool& took_over, std::string& err);

// The k-th 32-bit stack argument of a hooked function (0 = the first; `this`
// for a Mono method, which passes every argument on the stack).
inline uint32_t entry_arg(const Regs* r, int k) {
    // regs->esp is the stack pointer after the stub's PUSHFD.
    return *reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(r->esp) + 8 + 4 * k);
}

} // namespace vnhook
