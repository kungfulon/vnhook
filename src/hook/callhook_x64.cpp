#include "callhook.h"

#include <cstring>
#include <mutex>

#include "platform.h"

namespace vnhook {

static_assert(sizeof(void*) == 8, "callhook_x64.cpp is the 64-bit implementation");

namespace {

constexpr size_t kPoolSize = 4096;
constexpr size_t kSlot = 256;
constexpr size_t kMaxDisplaced = 32;

// Stubs must be within reach of a jmp rel32 from the entries they serve, so
// there is one pool per neighbourhood.
struct Pool {
    uint8_t* base;
    size_t used;
};
std::mutex g_pool_mu;
std::vector<Pool> g_pools;

bool rel32_reaches(const uint8_t* from, const uint8_t* to) {
    const int64_t d = reinterpret_cast<intptr_t>(to) - reinterpret_cast<intptr_t>(from);
    return d >= INT32_MIN && d <= INT32_MAX;
}

uint8_t* alloc_stub_near(const uint8_t* entry) {
    std::lock_guard<std::mutex> lock(g_pool_mu);
    for (Pool& pool : g_pools) {
        if (pool.used + kSlot <= kPoolSize && rel32_reaches(entry + 5, pool.base) &&
            rel32_reaches(entry + 5, pool.base + kPoolSize)) {
            uint8_t* p = pool.base + pool.used;
            pool.used += kSlot;
            return p;
        }
    }
    auto* base = static_cast<uint8_t*>(plat::alloc_exec_near(entry, kPoolSize));
    if (!base || !rel32_reaches(entry + 5, base) || !rel32_reaches(entry + 5, base + kPoolSize)) return nullptr;
    g_pools.push_back({base, kSlot});
    return base;
}

void put_u64(std::vector<uint8_t>& c, uint64_t v) {
    for (int i = 0; i < 8; ++i) c.push_back(static_cast<uint8_t>(v >> (8 * i)));
}

int32_t read_i32(const uint8_t* p) {
    int32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

// jmp [rip+0] / dq target: an absolute jump that clobbers nothing.
void put_jump(std::vector<uint8_t>& c, uint64_t target) {
    const uint8_t jmp[] = {0xFF, 0x25, 0x00, 0x00, 0x00, 0x00};
    c.insert(c.end(), jmp, jmp + sizeof(jmp));
    put_u64(c, target);
}

// Everything before the user immediate of build_entry_stub(): saves RFLAGS,
// the general registers and Regs::rsp, aligns the stack, saves XMM0-XMM5.
const uint8_t kSave[] = {
    0x9C,                                            // pushfq
    0x50, 0x51, 0x52, 0x53, 0x55, 0x56, 0x57,        // push rax, rcx, rdx, rbx, rbp, rsi, rdi
    0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53,  // push r8 .. r11
    0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57,  // push r12 .. r15
    0x48, 0x8D, 0x84, 0x24, 0x80, 0x00, 0x00, 0x00,  // lea rax, [rsp+80h]   (rsp at entry)
    0x50,                                            // push rax             -> Regs
    0x48, 0x89, 0xE3,                                // mov rbx, rsp         (Regs*, kept by the callee)
    0x48, 0x83, 0xE4, 0xF0,                          // and rsp, -16
    0x48, 0x81, 0xEC, 0x80, 0x00, 0x00, 0x00,        // sub rsp, 80h         (home area + XMM0-XMM5)
    0x0F, 0x29, 0x44, 0x24, 0x20,                    // movaps [rsp+20h], xmm0
    0x0F, 0x29, 0x4C, 0x24, 0x30,                    // movaps [rsp+30h], xmm1
    0x0F, 0x29, 0x54, 0x24, 0x40,                    // movaps [rsp+40h], xmm2
    0x0F, 0x29, 0x5C, 0x24, 0x50,                    // movaps [rsp+50h], xmm3
    0x0F, 0x29, 0x64, 0x24, 0x60,                    // movaps [rsp+60h], xmm4
    0x0F, 0x29, 0x6C, 0x24, 0x70,                    // movaps [rsp+70h], xmm5
    0x48, 0xB9,                                      // mov rcx, user
};
// Layout of build_entry_stub(): mov rcx, user's and mov rax, fn's immediates.
constexpr size_t kEntryUser = sizeof(kSave);
constexpr size_t kEntryFn = kEntryUser + 8 + 3 + 2;

const uint8_t kCall[] = {
    0x48, 0x89, 0xDA,  // mov rdx, rbx
    0x48, 0xB8,        // mov rax, fn
};

const uint8_t kRestore[] = {
    0xFF, 0xD0,                                      // call rax
    0x0F, 0x28, 0x44, 0x24, 0x20,                    // movaps xmm0, [rsp+20h]
    0x0F, 0x28, 0x4C, 0x24, 0x30,                    // movaps xmm1, [rsp+30h]
    0x0F, 0x28, 0x54, 0x24, 0x40,                    // movaps xmm2, [rsp+40h]
    0x0F, 0x28, 0x5C, 0x24, 0x50,                    // movaps xmm3, [rsp+50h]
    0x0F, 0x28, 0x64, 0x24, 0x60,                    // movaps xmm4, [rsp+60h]
    0x0F, 0x28, 0x6C, 0x24, 0x70,                    // movaps xmm5, [rsp+70h]
    0x48, 0x89, 0xDC,                                // mov rsp, rbx
    0x58,                                            // pop rax              (Regs::rsp)
    0x41, 0x5F, 0x41, 0x5E, 0x41, 0x5D, 0x41, 0x5C,  // pop r15 .. r12
    0x41, 0x5B, 0x41, 0x5A, 0x41, 0x59, 0x41, 0x58,  // pop r11 .. r8
    0x5F, 0x5E, 0x5D, 0x5B, 0x5A, 0x59, 0x58,        // pop rdi, rsi, rbp, rbx, rdx, rcx, rax
    0x9D,                                            // popfq
};

bool is_entry_stub(const uint8_t* p) {
    return plat::readable(p, kEntryFn + 8) && std::memcmp(p, kSave, sizeof(kSave)) == 0 &&
           std::memcmp(p + kEntryUser + 8, kCall, sizeof(kCall)) == 0;
}

// Length of the ModRM operand (ModRM, SIB, displacement) at `p`, or 0 for a
// RIP-relative one, whose displacement would be wrong at another address.
size_t modrm_length(const uint8_t* p, size_t available) {
    if (available < 1) return 0;
    const uint8_t modrm = p[0];
    const int mod = modrm >> 6, rm = modrm & 7;
    if (mod == 3) return 1;
    size_t n = 1;
    if (rm == 4) {
        if (available < 2) return 0;
        ++n;
        if (mod == 0 && (p[1] & 7) == 5) n += 4;  // [index*scale + disp32]
    } else if (mod == 0 && rm == 5) {
        return 0;  // [rip+disp32]
    }
    if (mod == 1) n += 1;
    if (mod == 2) n += 4;
    return n <= available ? n : 0;
}

// Length of one prologue instruction that runs unchanged at another address,
// or 0.
size_t instruction_length(const uint8_t* p, size_t available) {
    size_t i = 0;
    const bool word = i < available && p[i] == 0x66;
    if (i < available && (p[i] == 0x66 || p[i] == 0xF2 || p[i] == 0xF3)) ++i;  // operand size / SSE
    bool rex_w = false;
    if (i < available && (p[i] & 0xF0) == 0x40) rex_w = (p[i++] & 8) != 0;
    if (i >= available) return 0;
    const uint8_t op = p[i++];
    const size_t imm_full = rex_w ? 4 : word ? 2 : 4;  // imm32 is sign-extended for 64-bit operands
    size_t operand = 0;  // ModRM bytes
    size_t imm = 0;
    switch (op) {
    case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:  // push r64
    case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F:  // pop r64
        return i;
    case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD: case 0xBE: case 0xBF:  // mov r, imm
        imm = rex_w ? 8 : imm_full;
        return i + imm <= available ? i + imm : 0;
    case 0x01: case 0x03: case 0x09: case 0x0B: case 0x21: case 0x23: case 0x29: case 0x2B:  // add/or/and/sub
    case 0x31: case 0x33: case 0x39: case 0x3B: case 0x85:                                   // xor/cmp/test
    case 0x88: case 0x89: case 0x8A: case 0x8B: case 0x8D:                                   // mov, lea
        break;
    case 0x83:  // ALU r/m, imm8
        imm = 1;
        break;
    case 0x81:  // ALU r/m, imm32
    case 0xC7:  // mov r/m, imm32
        imm = imm_full;
        break;
    case 0x0F:  // movaps/movups/movsd/movss to or from memory (saving XMM6+)
        if (i >= available || (p[i] != 0x10 && p[i] != 0x11 && p[i] != 0x28 && p[i] != 0x29)) return 0;
        ++i;
        break;
    default:
        return 0;
    }
    operand = modrm_length(p + i, available - i);
    if (operand == 0) return 0;
    i += operand + imm;
    return i <= available ? i : 0;
}

// Another program's jump at `p`: its length, or 0.
size_t foreign_jump_length(const uint8_t* p, size_t available) {
    if (available >= 5 && p[0] == 0xE9) return 5;                     // jmp rel32
    if (available >= 6 && p[0] == 0xFF && p[1] == 0x25) return 6;     // jmp [rip+disp32]
    if (available >= 12 && p[0] == 0x48 && p[1] == 0xB8 && p[10] == 0xFF && p[11] == 0xE0) return 12;  // mov rax, imm64 / jmp rax
    return 0;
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
        if (const size_t jump = foreign_jump_length(code + i, available - i)) {
            // Control leaves here, so the jump ends the displaced code; the
            // stub goes on to the same place.
            d.length = i + jump;
            d.jumps = true;
            d.jump_at = i;
            return d;
        }
        const size_t len = instruction_length(code + i, available - i);
        if (len == 0) return {};
        i += len;
    }
    d.length = i;
    return d;
}

std::vector<uint8_t> build_entry_stub(uint64_t stub_addr, const uint8_t* code, uint64_t code_addr,
                                      const Displaced& d, uint64_t fn, uint64_t user) {
    (void)stub_addr;  // the stub uses absolute addresses only
    std::vector<uint8_t> c(kSave, kSave + sizeof(kSave));
    put_u64(c, user);
    c.insert(c.end(), kCall, kCall + sizeof(kCall));
    put_u64(c, fn);
    c.insert(c.end(), kRestore, kRestore + sizeof(kRestore));

    // The function's first instructions, then on to the rest of it, or to
    // where the displaced jump went.
    if (!d.jumps) {
        c.insert(c.end(), code, code + d.length);
        put_jump(c, code_addr + d.length);
        return c;
    }
    c.insert(c.end(), code, code + d.jump_at);
    const uint8_t* jump = code + d.jump_at;
    const uint64_t jump_addr = code_addr + d.jump_at;
    if (jump[0] == 0xE9) {
        put_jump(c, jump_addr + 5 + static_cast<int64_t>(read_i32(jump + 1)));
    } else if (jump[0] == 0xFF) {
        // Through the same pointer, which its owner may change later:
        // push rax / mov rax, cell / mov rax, [rax] / xchg [rsp], rax / ret
        const uint64_t cell = jump_addr + 6 + static_cast<int64_t>(read_i32(jump + 2));
        c.push_back(0x50);
        c.push_back(0x48);
        c.push_back(0xB8);
        put_u64(c, cell);
        const uint8_t rest[] = {0x48, 0x8B, 0x00, 0x48, 0x87, 0x04, 0x24, 0xC3};
        c.insert(c.end(), rest, rest + sizeof(rest));
    } else {
        // mov rax, imm64 / jmp rax runs anywhere.
        c.insert(c.end(), jump, code + d.length);
    }
    return c;
}

bool hook_entry(uint8_t* entry, CallHookFn fn, void* user, bool& took_over, std::string& err) {
    took_over = false;
    if (!plat::readable(entry, kMaxDisplaced)) {
        err = "function entry is not readable";
        return false;
    }
    const auto fn_addr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(fn));
    const auto user_addr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(user));
    if (entry[0] == 0xE9) {
        uint8_t* old = entry + 5 + read_i32(entry + 1);
        if (is_entry_stub(old)) {
            if (!plat::patch_code(old + kEntryUser, &user_addr, 8) || !plat::patch_code(old + kEntryFn, &fn_addr, 8)) {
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
    uint8_t* stub = alloc_stub_near(entry);
    if (!stub) {
        err = "cannot allocate executable memory for the stub within 2 GB of the function";
        return false;
    }
    const auto entry_addr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(entry));
    std::vector<uint8_t> code =
        build_entry_stub(reinterpret_cast<uintptr_t>(stub), entry, entry_addr, d, fn_addr, user_addr);
    if (code.size() > kSlot) {
        err = "stub too large";
        return false;
    }
    if (!plat::patch_code(stub, code.data(), code.size())) {
        err = "cannot write the stub";
        return false;
    }

    // Only the jmp is written: the rest of the displaced bytes is never
    // reached again. Function entries are usually aligned, so the jmp fits in
    // one aligned 8-byte write, and a thread entering the function meanwhile
    // runs either the old or the new code.
    uint8_t jump[5] = {0xE9};
    const auto rel = static_cast<int32_t>(reinterpret_cast<intptr_t>(stub) - reinterpret_cast<intptr_t>(entry + 5));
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

} // namespace vnhook
