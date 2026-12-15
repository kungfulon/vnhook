// A fix for 32-bit games under Wine on Apple Silicon Macs (WineHQ bug 60494),
// applied inside the game's own process.
//
// Wine runs a 32-bit program in a 64-bit process (WoW64), and each system call
// switches to 64-bit code and back with a far jump (ljmp) in wow64cpu.dll.
// Under Rosetta 2 the switch sometimes fails, so the 64-bit code runs as 32-bit
// code: "page fault on read access to 00002DC1 at <wow64cpu>+0x1239" (or
// 00002EC5 at +0x1135), or a hang. Writing to code that has already run and
// then calling FlushInstructionCache sets it off every time; CrossOver blames
// a race with Wine's signals, and avoids it by entering 64-bit code with lcall
// and leaving with lretq.
// apply() makes that change to Wine's thunks in the running process only:
//
//  * The two 32-bit thunks, for system calls and for Unix calls, sit alone
//    in a page of wow64cpu.dll as `ljmp *[far pointer]`. Each becomes
//    `lcall *[far pointer]` into a 64-bit stub, written to the unused rest of
//    that page, which drops the return frame and jumps where the ljmp went.
//  * syscall_32to64 and unix_call_32to64 jump back to 32-bit code with
//    `ljmp *(%r14)`. The instruction two before it becomes a jmp to a stub
//    that does the same work and then returns with lretq.
//
// Every switch is one aligned 8-byte write, and each leaves a working path in
// both directions, so the game's other threads can keep making system calls
// while it is applied.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace vnhook::rosetta_wow64 {

// Reads `n` bytes at `addr` in the process being fixed; false if unreadable.
using ReadFn = std::function<bool(uint32_t addr, void* out, size_t n)>;

enum class State {
    Unpatched,  // Wine's ljmp thunks: the plan below fixes them
    Patched,    // this fix is already in place
    OtherFix,   // the thunks already use lcall (a fixed wow64cpu.dll, e.g. CrossOver's)
    Unknown,    // not the code this fix knows; nothing is changed
};

// An aligned 8-byte word, replaced in one write.
struct Swap {
    uint32_t addr;
    uint64_t before;
    uint64_t after;
};

struct Plan {
    State state = State::Unknown;
    std::string detail;          // why, for OtherFix and Unknown
    uint32_t code_addr = 0;      // first `code` goes here: the thunks' page, past what Wine uses
    std::vector<uint8_t> code;
    std::vector<Swap> swaps;     // then these, in this order
};

// `thunk` is the value of 32-bit ntdll's Wow64Transition: Wine's system-call thunk.
Plan plan(uint32_t thunk, const ReadFn& read);

enum class Outcome { Applied, AlreadyApplied, NotNeeded, Off, Failed };

struct Result {
    Outcome outcome;
    std::string message;
};

// Applies the fix to this process (32-bit Windows builds only), when it runs
// under Wine on Rosetta 2. VNHOOK_ROSETTA_FIX=0 turns it off; =1 applies it
// wherever Wine's thunks are found, Rosetta or not.
Result apply();

} // namespace vnhook::rosetta_wow64
