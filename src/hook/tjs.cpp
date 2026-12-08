// Layouts and calling conventions below are the KiriKiri plugin ABI
// (tp_stub.h), checked against KiriKiri Z 1.3.3.7 ("Re:LieF"):
//
// * Exported functions are __stdcall stubs; member functions take `this`
//   as their first argument.
// * Interface methods (iTJSDispatch2, iTVPFunctionExporter) are __cdecl
//   with `this` as the first stack argument (TJS_INTF_METHOD).
// * tTJSVariant: 8-byte value union, then the type at +8.
// * tTJSVariantString: refcount, heap pointer (+4) or inline buffer (+8),
//   length at +0x34.
#include "tjs.h"

#include <algorithm>

#include "../common/sigscan.h"
#include "callhook.h"
#include "platform.h"

#define VNHOOK_STDCALL __stdcall

namespace vnhook::tjs {

namespace {

enum VariantType : uint32_t { kVoid = 0, kObject = 1, kString = 2, kOctet = 3, kInteger = 4, kReal = 5 };

struct Variant {
    union {
        struct {
            void* object;
            void* objthis;
        } closure;
        int64_t integer;
        const uint8_t* string;
    };
    uint32_t type;
};

constexpr uint32_t kMemberEnsure = 0x200;  // TJS_MEMBERENSURE: create the member if missing
constexpr int32_t kOk = 0;
constexpr uint32_t kMaxChars = 0x100000;

// iTJSDispatch2 vtable slots.
constexpr int kRelease = 1;
constexpr int kPropSet = 6;
// iTVPFunctionExporter vtable slot of QueryFunctionsByNarrowString.
constexpr int kQueryByNarrowString = 1;

using QueryFn = bool(VNHOOK_CDECL*)(void* self, const char** names, void** funcs, uint32_t count);
using ReleaseFn = int32_t(VNHOOK_CDECL*)(void* self);
using PropSetFn = int32_t(VNHOOK_CDECL*)(void* self, uint32_t flag, const char16_t* name, uint32_t* hint,
                                         const Variant* value, void* objthis);
using GetScriptDispatchFn = void*(VNHOOK_STDCALL*)();
using ExecuteScriptFn = void(VNHOOK_STDCALL*)(void* const* script, Variant* result);
using StringCtorFn = void(VNHOOK_STDCALL*)(void** self, const char16_t* s);
using StringDtorFn = void(VNHOOK_STDCALL*)(void** self);
using CallbackFn = int32_t(VNHOOK_CDECL*)(Variant* result, int32_t count, Variant** params, void* objthis);
using CreateNativeMethodFn = void*(VNHOOK_STDCALL*)(CallbackFn callback);

NativeFn g_native = nullptr;

template <typename Fn>
Fn vslot(void* obj, int slot) {
    return reinterpret_cast<Fn>((*reinterpret_cast<void***>(obj))[slot]);
}

const uint8_t* ptr(uint32_t a) { return reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(a)); }
uint32_t addr(const void* p) { return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p)); }

bool in_ranges(const std::vector<plat::Range>& ranges, uint32_t a) {
    for (const auto& r : ranges) {
        if (a >= addr(r.base) && a - addr(r.base) < r.size) return true;
    }
    return false;
}

// An object in the image whose vtable starts with two methods in code.
bool looks_like_exporter(uint32_t obj, const plat::Range& image, const std::vector<plat::Range>& code) {
    if (!in_ranges({image}, obj) || in_ranges(code, obj) || !plat::readable(ptr(obj), 4)) return false;
    const uint32_t vt = read_u32(ptr(obj));
    if (!in_ranges({image}, vt) || !plat::readable(ptr(vt), 8)) return false;
    return in_ranges(code, read_u32(ptr(vt))) && in_ranges(code, read_u32(ptr(vt) + 4));
}

// The object an accessor returns: `mov eax, offset exporter`, then `ret`,
// possibly after a `pop`. Re:LieF's is just those two instructions;
// Senren＊Banka's first runs a one-time initialization.
uint32_t accessor_result(uint32_t fn, const plat::Range& image, const std::vector<plat::Range>& code) {
    constexpr uint32_t kScan = 0x30;
    if (!in_ranges(code, fn) || !plat::readable(ptr(fn), kScan + 7)) return 0;
    for (const uint8_t* p = ptr(fn); p < ptr(fn) + kScan; ++p) {
        if (p[0] != 0xB8) continue;
        const uint8_t* after = p + 5;
        if (after[0] >= 0x58 && after[0] <= 0x5F) ++after;  // pop reg
        if (after[0] == 0xC3 && looks_like_exporter(read_u32(p + 1), image, code)) return read_u32(p + 1);
    }
    return 0;
}

// After `push "V2Link"`, the core stores GetProcAddress's result and calls it
// with its exporter: `push offset exporter` (KiriKiri Z), or the address
// returned by an accessor.
uint32_t exporter_after(const uint8_t* site, const uint8_t* end, const plat::Range& image,
                        const std::vector<plat::Range>& code) {
    for (const uint8_t* p = site + 5; p + 5 <= end; ++p) {
        if (p[0] == 0x68 && looks_like_exporter(read_u32(p + 1), image, code)) return read_u32(p + 1);
        if (p[0] == 0xE8) {
            if (const uint32_t obj = accessor_result(addr(p) + 5 + read_u32(p + 1), image, code)) return obj;
        }
    }
    return 0;
}

std::u16string read_string(const uint8_t* s) {
    if (!s || !plat::readable(s, 0x38)) return {};
    uint32_t len = read_u32(s + 0x34);
    const uint32_t heap = read_u32(s + 4);
    const auto* chars = reinterpret_cast<const char16_t*>(heap ? ptr(heap) : s + 8);
    if (len > kMaxChars || !plat::readable(chars, len * sizeof(char16_t))) return {};
    return std::u16string(chars, len);
}

Value to_value(const Variant* v) {
    Value out;
    if (!v || !plat::readable(v, sizeof(Variant))) return out;
    switch (v->type) {
    case kVoid:
        break;
    case kString:
        out.type = Value::String;
        out.str = read_string(v->string);
        break;
    case kInteger:
        out.type = Value::Integer;
        out.num = v->integer;
        break;
    default:
        out.type = Value::Other;
        break;
    }
    return out;
}

// Called by the engine for every script call of the native function.
int32_t VNHOOK_HANDLER native_trampoline(Variant*, int32_t count, Variant** params, void*) {
    try {
        std::vector<Value> args;
        for (int32_t i = 0; i < count && params; ++i) args.push_back(to_value(params[i]));
        if (g_native) g_native(args);
    } catch (...) {
        // Never let an exception unwind into the engine.
    }
    return kOk;
}

// Calls on_hit(address) for matches of `p` in the readable parts of the
// program image, until it returns true.
template <typename F>
bool scan_image(const plat::Range& image, const Pattern& p, F on_hit) {
    constexpr size_t kChunk = 0x10000;
    for (size_t off = 0; off < image.size; off += kChunk) {
        const size_t len = std::min(kChunk + p.size() - 1, image.size - off);
        if (!plat::readable(image.base + off, len)) continue;
        for (size_t hit : find_pattern(image.base + off, len, p, 8)) {
            if (on_hit(image.base + off + hit)) return true;
        }
    }
    return false;
}

// A ttstr built by the engine, released on scope exit (also when the engine
// throws through us).
class EngineString {
public:
    EngineString(void* ctor, void* dtor, const char16_t* s) : dtor_(dtor) {
        reinterpret_cast<StringCtorFn>(ctor)(&str_, s);
    }
    ~EngineString() { reinterpret_cast<StringDtorFn>(dtor_)(&str_); }
    EngineString(const EngineString&) = delete;
    EngineString& operator=(const EngineString&) = delete;
    void* const* get() const { return &str_; }

private:
    void* str_ = nullptr;
    void* dtor_;
};

} // namespace

bool Engine::locate(std::string& err) {
    const plat::Range image = plat::main_image();
    const std::vector<plat::Range> code = plat::main_code_ranges(err);
    if (!image.base || code.empty()) {
        if (err.empty()) err = "cannot read the program image";
        return false;
    }
    // The string "V2Link" (with its terminator, as its own literal), then
    // every `push offset <string>` in code.
    Pattern name_pattern;
    parse_pattern("00 56 32 4C 69 6E 6B 00", name_pattern);
    const bool found = scan_image(image, name_pattern, [&](const uint8_t* hit) {
        const uint32_t name = addr(hit + 1);
        Pattern push;
        push.bytes = {0x68, uint8_t(name), uint8_t(name >> 8), uint8_t(name >> 16), uint8_t(name >> 24)};
        push.mask.assign(5, 1);
        for (const auto& r : code) {
            for (size_t site_off : find_pattern(r.base, r.size, push, 8)) {
                const uint8_t* site = r.base + site_off;
                const uint8_t* end = site + std::min<size_t>(0x100, r.size - site_off);
                if (const uint32_t obj = exporter_after(site, end, image, code)) {
                    exporter_ = reinterpret_cast<void*>(static_cast<uintptr_t>(obj));
                    return true;
                }
            }
        }
        return false;
    });
    if (!found) err = "plugin loader (V2Link) not found; not a KiriKiri game, or its code is still packed";
    return found;
}

bool is_tvp_core() {
    Pattern p;  // UTF-16 "TVP(KIRIKIRI)"
    parse_pattern("54 00 56 00 50 00 28 00 4B 00 49 00 52 00 49 00 4B 00 49 00 52 00 49 00 29 00", p);
    return scan_image(plat::main_image(), p, [](const uint8_t*) { return true; });
}

bool Engine::resolve(std::string& err) {
    if (execute_script_) return true;
    if (!exporter_) {
        err = "function exporter not located";
        return false;
    }
    const char* names[] = {
        "iTJSDispatch2 * ::TVPGetScriptDispatch()",
        "void ::TVPExecuteScript(const ttstr &,tTJSVariant *)",
        "tTJSString::tTJSString(const tjs_char *)",
        "tTJSString::~ tTJSString()",
        "tTJSNativeClassMethod * ::TJSCreateNativeClassMethod(tTJSNativeClassMethodCallback)",
    };
    constexpr uint32_t n = sizeof(names) / sizeof(names[0]);
    void* funcs[n] = {};
    vslot<QueryFn>(exporter_, kQueryByNarrowString)(exporter_, names, funcs, n);
    for (uint32_t i = 0; i < n; ++i) {
        if (!funcs[i]) {
            err = std::string("engine function not exported: ") + names[i];
            return false;
        }
    }
    get_script_dispatch_ = funcs[0];
    string_ctor_ = funcs[2];
    string_dtor_ = funcs[3];
    create_native_method_ = funcs[4];
    execute_script_ = funcs[1];
    return true;
}

bool Engine::define_function(const char16_t* name, NativeFn fn, std::string& err) {
    if (!resolve(err)) return false;
    void* global = reinterpret_cast<GetScriptDispatchFn>(get_script_dispatch_)();
    if (!global) {
        err = "script engine not started";
        return false;
    }
    void* method = reinterpret_cast<CreateNativeMethodFn>(create_native_method_)(&native_trampoline);
    g_native = fn;
    Variant v{};
    v.closure.object = method;
    v.closure.objthis = global;  // the method refuses calls without a `this`
    v.type = kObject;
    const int32_t rc = vslot<PropSetFn>(global, kPropSet)(global, kMemberEnsure, name, nullptr, &v, global);
    if (method) vslot<ReleaseFn>(method, kRelease)(method);
    vslot<ReleaseFn>(global, kRelease)(global);
    if (!method || rc < 0) {
        err = "cannot register the native function (error " + std::to_string(rc) + ")";
        return false;
    }
    return true;
}

void Engine::execute(const std::u16string& script) {
    EngineString s(string_ctor_, string_dtor_, script.c_str());
    reinterpret_cast<ExecuteScriptFn>(execute_script_)(s.get(), nullptr);
}

} // namespace vnhook::tjs
