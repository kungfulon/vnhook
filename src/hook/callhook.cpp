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
