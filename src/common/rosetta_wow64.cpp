#include "rosetta_wow64.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace vnhook::rosetta_wow64 {

namespace {

constexpr uint32_t kPage = 0x1000;

// Wine's thunk page (wow64cpu.dll's code_buffer, page-aligned):
//   +0x00  ff 2d <+0x06>   ljmp *[+0x06]  system calls   (+0x06: offset32 of syscall_32to64, +0x0a: 64-bit cs)
//   +0x0c  ff 2d <+0x12>   ljmp *[+0x12]  Unix calls     (+0x12: offset32 of unix_call_32to64, +0x16: 64-bit cs)
// and nothing else. Our code goes at kCode in the same page:
constexpr uint32_t kCode = 0x100;
constexpr uint32_t kFarSyscall = 0x00;  // far pointers for the lcalls
constexpr uint32_t kFarUnix = 0x08;
constexpr uint32_t kEnterSyscall = 0x20;  // 64-bit entry stubs
constexpr uint32_t kEnterUnix = 0x40;
constexpr uint32_t kReturn = 0x60;  // 64-bit return stub
constexpr uint32_t kCodeSize = 0x80;

// The end of syscall_32to64 and of unix_call_32to64 (Wine 11.23):
//   89 54 24 04            movl %edx,4(%rsp)        far pointer to the 32-bit caller: cs
//   45 8b b5 c4 00 00 00   movl 0xc4(%r13),%r14d    context->Esp           <- jmp to kReturn
//   49 87 e6               xchgq %r14,%rsp
//   41 ff 2e               ljmp *(%r14)             back to 32-bit code
constexpr uint8_t kTail[] = {0x89, 0x54, 0x24, 0x04, 0x45, 0x8b, 0xb5, 0xc4, 0x00, 0x00,
                             0x00, 0x49, 0x87, 0xe6, 0x41, 0xff, 0x2e};
constexpr uint32_t kTailJmp = 4;  // where the jmp goes, from the start of kTail
constexpr uint32_t kTailScan = 0x180;  // how far into each function to look for it

// Entered from the lcall in 64-bit mode: add $8,%esp (drop the return frame;
// also clears the high half of rsp) / jmp *0(%rip) / the target.
constexpr uint8_t kEnter[] = {0x83, 0xc4, 0x08, 0xff, 0x25, 0x00, 0x00, 0x00, 0x00};

// The rest of Wine's return with lretq for the ljmp: the far pointer it
// built at (%rsp) is at (%r14) after the xchg.
constexpr uint8_t kReturnCode[] = {
    0x45, 0x8b, 0xb5, 0xc4, 0x00, 0x00, 0x00,  // movl 0xc4(%r13),%r14d   (the instruction replaced)
    0x49, 0x87, 0xe6,                          // xchgq %r14,%rsp
    0x48, 0x83, 0xec, 0x10,                    // subq $0x10,%rsp
    0x41, 0x8b, 0x56, 0x04,                    // movl 4(%r14),%edx       cs
    0x48, 0x89, 0x54, 0x24, 0x08,              // movq %rdx,8(%rsp)
    0x41, 0x8b, 0x16,                          // movl (%r14),%edx        eip
    0x48, 0x89, 0x14, 0x24,                    // movq %rdx,(%rsp)
    0x48, 0xcb,                                // lretq
};
static_assert(kReturn + sizeof(kReturnCode) <= kCodeSize, "return stub too large");

uint16_t rd16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | p[1] << 8);
}

uint32_t rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
           static_cast<uint32_t>(p[3]) << 24;
}

uint64_t rd64(const uint8_t* p) {
    return rd32(p) | static_cast<uint64_t>(rd32(p + 4)) << 32;
}

void wr16(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
}

void wr32(uint8_t* p, uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}

void wr64(uint8_t* p, uint64_t v) {
    for (int i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}

std::string hex(uint32_t v) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%08X", static_cast<unsigned>(v));
    return buf;
}

std::string hex_bytes(const uint8_t* p, size_t n) {
    std::string s;
    char buf[4];
    for (size_t i = 0; i < n; ++i) {
        std::snprintf(buf, sizeof buf, i ? " %02x" : "%02x", p[i]);
        s += buf;
    }
    return s;
}

Plan unknown(std::string why) {
    Plan p;
    p.state = State::Unknown;
    p.detail = std::move(why);
    return p;
}

// `ff <modrm> <op>`: a far jmp (modrm 2d) or call (1d) through the far pointer at `op`.
bool far_branch(const uint8_t* at, uint8_t modrm, uint32_t op) {
    return at[0] == 0xff && at[1] == modrm && rd32(at + 2) == op;
}

// The jmp to the return stub over the start of the tail of `function`.
bool plan_tail(uint32_t function, const char* name, uint32_t target, const ReadFn& read, Swap& out,
               std::string& err) {
    uint8_t code[kTailScan];
    if (!read(function, code, sizeof code)) {
        err = std::string("cannot read ") + name + " at " + hex(function);
        return false;
    }
    const uint8_t* begin = code;
    const uint8_t* end = code + sizeof code;
    const uint8_t* found = std::search(begin, end, kTail, kTail + sizeof kTail);
    if (found == end) {
        err = std::string(name) + " does not end the way this fix knows";
        return false;
    }
    const uint32_t at = function + static_cast<uint32_t>(found - begin) + kTailJmp;
    // The 5-byte jmp has to sit inside one aligned 8-byte word to go in in one write.
    if ((at & 7) > 3) {
        err = std::string(name) + "'s return at " + hex(at) + " cannot be replaced in one write";
        return false;
    }
    const int64_t rel = static_cast<int64_t>(target) - (static_cast<int64_t>(at) + 5);
    if (rel < INT32_MIN || rel > INT32_MAX) {
        err = std::string(name) + " is too far from the stubs";
        return false;
    }
    uint8_t word[8];
    const uint32_t aligned = at & ~7u;
    if (!read(aligned, word, sizeof word)) {
        err = std::string("cannot read ") + name;
        return false;
    }
    out.addr = aligned;
    out.before = rd64(word);
    uint8_t* jmp = word + (at - aligned);
    jmp[0] = 0xe9;
    wr32(jmp + 1, static_cast<uint32_t>(static_cast<int32_t>(rel)));
    out.after = rd64(word);
    return true;
}

} // namespace

Plan plan(uint32_t thunk, const ReadFn& read) {
    if (!thunk) return unknown("no WoW64 thunk (not Wine's new WoW64 mode)");
    if (thunk % kPage) return unknown("the WoW64 thunk at " + hex(thunk) + " does not start a page");
    std::vector<uint8_t> page(kPage);
    if (!read(thunk, page.data(), kPage)) return unknown("cannot read the WoW64 thunks at " + hex(thunk));
    const uint8_t* pg = page.data();
    const uint32_t code = thunk + kCode;

    if (far_branch(pg, 0x1d, code + kFarSyscall) && far_branch(pg + 0x0c, 0x1d, code + kFarUnix)) {
        Plan p;
        p.state = State::Patched;
        return p;
    }
    if (far_branch(pg, 0x1d, thunk + 0x06)) {
        Plan p;
        p.state = State::OtherFix;
        p.detail = "Wine's wow64cpu.dll already enters 64-bit code with lcall";
        return p;
    }
    if (!far_branch(pg, 0x2d, thunk + 0x06) || !far_branch(pg + 0x0c, 0x2d, thunk + 0x12) ||
        rd16(pg + 0x0a) != rd16(pg + 0x16)) {
        return unknown("unknown WoW64 thunks at " + hex(thunk) + ": " + hex_bytes(pg, 0x18));
    }
    for (uint32_t i = 0x18; i < kPage; ++i) {
        if (pg[i]) return unknown("the WoW64 thunk page at " + hex(thunk) + " holds more than Wine's thunks");
    }
    const uint32_t syscall_fn = rd32(pg + 0x06);
    const uint32_t unix_fn = rd32(pg + 0x12);
    const uint16_t cs64 = rd16(pg + 0x0a);

    Plan p;
    p.code_addr = code;
    p.code.assign(kCodeSize, 0xcc);
    uint8_t* c = p.code.data();
    wr32(c + kFarSyscall, code + kEnterSyscall);
    wr16(c + kFarSyscall + 4, cs64);
    wr16(c + kFarSyscall + 6, 0);
    wr32(c + kFarUnix, code + kEnterUnix);
    wr16(c + kFarUnix + 4, cs64);
    wr16(c + kFarUnix + 6, 0);
    std::memcpy(c + kEnterSyscall, kEnter, sizeof kEnter);
    wr64(c + kEnterSyscall + sizeof kEnter, syscall_fn);
    std::memcpy(c + kEnterUnix, kEnter, sizeof kEnter);
    wr64(c + kEnterUnix + sizeof kEnter, unix_fn);
    std::memcpy(c + kReturn, kReturnCode, sizeof kReturnCode);

    // The returns first, then the entries: each switch keeps both paths working.
    std::string err;
    Swap tail{};
    if (!plan_tail(syscall_fn, "syscall_32to64", code + kReturn, read, tail, err)) return unknown(err);
    p.swaps.push_back(tail);
    if (!plan_tail(unix_fn, "unix_call_32to64", code + kReturn, read, tail, err)) return unknown(err);
    if (tail.addr == p.swaps[0].addr) return unknown("syscall_32to64 and unix_call_32to64 share their return");
    p.swaps.push_back(tail);

    // ljmp -> lcall, through the new far pointers. The thunk at +0x0c runs
    // into the next word: only the low half of its operand changes, as the
    // old and the new far pointer are in the same page.
    uint8_t word[8];
    std::memcpy(word, pg, 8);
    word[1] = 0x1d;
    wr16(word + 2, code + kFarSyscall);
    p.swaps.push_back({thunk, rd64(pg), rd64(word)});
    std::memcpy(word, pg + 8, 8);
    word[5] = 0x1d;
    wr16(word + 6, code + kFarUnix);
    p.swaps.push_back({thunk + 8, rd64(pg + 8), rd64(word)});

    p.state = State::Unpatched;
    return p;
}

} // namespace vnhook::rosetta_wow64
