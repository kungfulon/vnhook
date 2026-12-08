#include "callhook.h"

#include <cstring>
#include <mutex>

#include "../common/sigscan.h"
#include "platform.h"

namespace vnhook {

static_assert(sizeof(void*) == 4, "call-site hooks are implemented for 32-bit x86 only");

namespace {

constexpr size_t kPoolSize = 4096;
constexpr size_t kSlot = 64;

std::mutex g_pool_mu;
uint8_t* g_pool = nullptr;
size_t g_pool_used = 0;

uint8_t* alloc_stub() {
    std::lock_guard<std::mutex> lock(g_pool_mu);
    if (!g_pool || g_pool_used + kSlot > kPoolSize) {
        g_pool = static_cast<uint8_t*>(plat::alloc_exec(kPoolSize));
        g_pool_used = 0;
        if (!g_pool) return nullptr;
    }
    uint8_t* p = g_pool + g_pool_used;
    g_pool_used += kSlot;
    return p;
}

void put_u32(std::vector<uint8_t>& c, uint32_t v) {
    for (int i = 0; i < 4; ++i) c.push_back(static_cast<uint8_t>(v >> (8 * i)));
}

} // namespace

uint32_t call_target(const uint8_t* site) {
    uint32_t next = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(site)) + 5;
    return next + read_u32(site + 1);
}

std::vector<uint8_t> build_after_stub(uint32_t stub_addr, uint32_t target, uint32_t fn, uint32_t user) {
    std::vector<uint8_t> c;
    c.push_back(0x51);                                   // push ecx
    c.push_back(0xE8);                                   // call target
    put_u32(c, target - (stub_addr + static_cast<uint32_t>(c.size()) + 4));
    c.push_back(0x59);                                   // pop ecx      (pre-call ECX)
    c.push_back(0x9C);                                   // pushfd
    c.push_back(0x60);                                   // pushad       -> Regs
    c.push_back(0x54);                                   // push esp     (Regs*)
    c.push_back(0x68); put_u32(c, user);                 // push user
    c.push_back(0xB8); put_u32(c, fn);                   // mov eax, fn
    c.push_back(0xFF); c.push_back(0xD0);                // call eax
    c.push_back(0x83); c.push_back(0xC4); c.push_back(0x08);  // add esp, 8
    c.push_back(0x61);                                   // popad        (EAX = callee result)
    c.push_back(0x9D);                                   // popfd
    c.push_back(0xC3);                                   // ret
    return c;
}

namespace {

// Layout of build_entry_stub(): push user's immediate, mov eax, fn's immediate.
constexpr size_t kEntryUser = 4;
constexpr size_t kEntryFn = 9;
constexpr size_t kMaxDisplaced = 16;

bool is_entry_stub(const uint8_t* p) {
    return plat::readable(p, 15) && p[0] == 0x9C && p[1] == 0x60 && p[2] == 0x54 && p[3] == 0x68 && p[8] == 0xB8 &&
           p[13] == 0xFF && p[14] == 0xD0;
}

std::string hex_bytes(const uint8_t* p, size_t n) {
    static const char digits[] = "0123456789ABCDEF";
    std::string out;
    for (size_t i = 0; i < n; ++i) {
        if (i) out += ' ';
        out += digits[p[i] >> 4];
        out += digits[p[i] & 15];
    }
    return out;
}

} // namespace

Displaced displaced_code(const uint8_t* code, size_t available) {
    Displaced d;
    size_t i = 0;
    while (i < 5) {
        if (i >= available) return {};
        const uint8_t op = code[i];
        const int next = i + 1 < available ? code[i + 1] : -1;
        const int next2 = i + 2 < available ? code[i + 2] : -1;
        size_t len = 0;
        if (op == 0xE9) {
            // Another program's hook. Control leaves here, so it ends the
            // displaced code; the stub jumps on to the same target.
            if (i + 5 > available) return {};
            d.length = i + 5;
            d.jumps = true;
            return d;
        } else if (op >= 0x50 && op <= 0x57) {
            len = 1;  // push r32
        } else if ((op == 0x8B || op == 0x89) && next >= 0xC0) {
            len = 2;  // mov r32, r32 (mov ebp, esp; the hot-patch mov edi, edi)
        } else if (op == 0x83 && (next == 0xEC || next == 0xE4)) {
            len = 3;  // sub/and esp, imm8
        } else if (op == 0x81 && (next == 0xEC || next == 0xE4)) {
            len = 6;  // sub/and esp, imm32
        } else if (op == 0x8B && next >= 0 && (next & 0xC7) == 0x45) {
            len = 3;  // mov r32, [ebp+disp8]
        } else if (op == 0x8B && next >= 0 && (next & 0xC7) == 0x44 && next2 == 0x24) {
            len = 4;  // mov r32, [esp+disp8]
        } else {
            return {};
        }
        if (i + len > available) return {};
        i += len;
    }
    d.length = i;
    return d;
}

std::vector<uint8_t> build_entry_stub(uint32_t stub_addr, const uint8_t* code, uint32_t code_addr,
                                      const Displaced& d, uint32_t fn, uint32_t user) {
    std::vector<uint8_t> c;
    c.push_back(0x9C);                                   // pushfd
    c.push_back(0x60);                                   // pushad       -> Regs
    c.push_back(0x54);                                   // push esp     (Regs*)
    c.push_back(0x68); put_u32(c, user);                 // push user
    c.push_back(0xB8); put_u32(c, fn);                   // mov eax, fn
    c.push_back(0xFF); c.push_back(0xD0);                // call eax
    c.push_back(0x83); c.push_back(0xC4); c.push_back(0x08);  // add esp, 8
    c.push_back(0x61);                                   // popad
    c.push_back(0x9D);                                   // popfd
    // The function's first instructions; a trailing jmp keeps its target.
    const size_t copied = d.jumps ? d.length - 5 : d.length;
    c.insert(c.end(), code, code + copied);
    const uint32_t target = d.jumps ? call_target(code + copied) - reinterpret_cast<uintptr_t>(code) + code_addr
                                    : code_addr + static_cast<uint32_t>(d.length);
    c.push_back(0xE9);                                   // jmp on
    put_u32(c, target - (stub_addr + static_cast<uint32_t>(c.size()) + 4));
    return c;
}

bool hook_entry(uint8_t* entry, CallHookFn fn, void* user, bool& took_over, std::string& err) {
    took_over = false;
    if (!plat::readable(entry, kMaxDisplaced)) {
        err = "function entry is not readable";
        return false;
    }
    const auto fn_addr = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(fn));
    const auto user_addr = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(user));
    if (entry[0] == 0xE9) {
        // jmp rel32 is encoded like call rel32.
        auto* old = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(call_target(entry)));
        if (is_entry_stub(old)) {
            if (!plat::patch_code(old + kEntryUser, &user_addr, 4) || !plat::patch_code(old + kEntryFn, &fn_addr, 4)) {
                err = "cannot write to the earlier hook's stub";
                return false;
            }
            took_over = true;
            return true;
        }
    }
    const Displaced d = displaced_code(entry, kMaxDisplaced);
    if (d.length == 0) {
        err = "unexpected instructions at function entry: " + hex_bytes(entry, kMaxDisplaced);
        return false;
    }
    uint8_t* stub = alloc_stub();
    if (!stub) {
        err = "cannot allocate executable memory for stub";
        return false;
    }
    const auto stub_addr = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(stub));
    const auto entry_addr = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(entry));
    std::vector<uint8_t> code = build_entry_stub(stub_addr, entry, entry_addr, d, fn_addr, user_addr);
    if (code.size() > kSlot) {
        err = "stub too large";
        return false;
    }
    // Not a plain memcpy: earlier stubs on this page may already have run, and
    // under Wine on Rosetta 2 a direct write to such a page crashes in
    // wow64cpu. patch_code changes the protection first, which avoids it.
    if (!plat::patch_code(stub, code.data(), code.size())) {
        err = "cannot write the stub";
        return false;
    }

    // Only the jmp is written: the rest of the displaced bytes is never
    // reached again. Function entries are usually aligned, so the jmp fits in
    // one aligned 8-byte write, and a thread entering the function meanwhile
    // runs either the old or the new code.
    uint8_t jump[5] = {0xE9};
    const uint32_t rel = stub_addr - (entry_addr + 5);
    std::memcpy(jump + 1, &rel, 4);
    const size_t offset = entry_addr % 8;
    if (offset <= 3) {
        uint8_t* block = entry - offset;
        uint64_t before = 0, after = 0;
        std::memcpy(&before, block, 8);
        after = before;
        std::memcpy(reinterpret_cast<uint8_t*>(&after) + offset, jump, sizeof(jump));
        if (plat::patch_code_atomic(block, before, after)) return true;
    }
    if (!plat::patch_code(entry, jump, sizeof(jump))) {
        err = "cannot write to code page";
        return false;
    }
    return true;
}

bool hook_call_after(uint8_t* site, CallHookFn fn, void* user, std::string& err) {
    if (!plat::readable(site, 5) || site[0] != 0xE8) {
        err = "hook site is not a call rel32 instruction";
        return false;
    }
    const uint32_t target = call_target(site);
    uint8_t* stub = alloc_stub();
    if (!stub) {
        err = "cannot allocate executable memory for stub";
        return false;
    }
    const auto stub_addr = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(stub));
    std::vector<uint8_t> code = build_after_stub(
        stub_addr, target, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(fn)),
        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(user)));
    if (code.size() > kSlot) {
        err = "stub too large";
        return false;
    }
    std::memcpy(stub, code.data(), code.size());
    plat::flush_code(stub, code.size());

    const uint32_t rel = stub_addr - (static_cast<uint32_t>(reinterpret_cast<uintptr_t>(site)) + 5);
    if (!plat::patch_code(site + 1, &rel, sizeof(rel))) {
        err = "cannot write to code page";
        return false;
    }
    return true;
}

} // namespace vnhook
