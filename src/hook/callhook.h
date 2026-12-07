// Call-site hooks for 32-bit x86.
//
// Instead of rewriting a function prologue (which needs an instruction-length
// decoder and relocation), we retarget one `call rel32` instruction to a small
// stub generated at runtime. The stub runs the original callee and then hands
// the register state to a C++ callback. Generating the stub as bytes keeps this
// independent of the compiler (no inline asm / naked functions).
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

} // namespace vnhook
