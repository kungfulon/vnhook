#include "mono.h"

#include <type_traits>

#include "platform.h"

namespace vnhook::mono {

namespace {

// Unity's legacy runtime, and the newer one (2017+, "Mono 2.0" option).
const char* const kModules[] = {"mono.dll", "mono-2.0-bdwgc.dll"};

// 32-bit object layouts: an object header (vtable, sync block), then the
// String's length and UTF-16 characters, or the array's bounds, length and
// elements.
constexpr size_t kStringLength = 8;
constexpr size_t kStringChars = 12;
constexpr size_t kArrayLength = 12;
constexpr size_t kArrayItems = 16;
constexpr int32_t kMaxStringLength = 1 << 20;

void* runtime_module() {
    for (const char* m : kModules) {
        if (void* h = plat::loaded_module(m)) return h;
    }
    return nullptr;
}

} // namespace

bool is_unity_player() {
    return plat::loaded_module("UnityPlayer.dll") || runtime_module();
}

bool runtime_loaded() {
    return runtime_module() != nullptr;
}

bool Runtime::load(std::string& err) {
    void* module = runtime_module();
    if (!module) {
        err = "the Mono runtime (mono.dll) is not loaded";
        return false;
    }
    bool ok = true;
    auto get = [&](auto& fn, const char* name) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(plat::module_symbol(module, name));
        if (!fn && ok) {
            err = std::string("Mono does not export ") + name;
            ok = false;
        }
    };
    get(image_loaded_, "mono_image_loaded");
    get(class_from_name_, "mono_class_from_name");
    get(method_from_name_, "mono_class_get_method_from_name");
    get(compile_method_, "mono_compile_method");
    get(field_from_name_, "mono_class_get_field_from_name");
    get(field_offset_, "mono_field_get_offset");
    get(domain_get_, "mono_domain_get");
    get(class_vtable_, "mono_class_vtable");
    get(static_data_, "mono_vtable_get_static_field_data");
    get(object_class_, "mono_object_get_class");
    get(string_class_, "mono_get_string_class");
    get(array_addr_, "mono_array_addr_with_size");
    return ok;
}

void* Runtime::image(const char* assembly) const {
    return image_loaded_(assembly);
}

void* Runtime::find_class(void* image, const char* ns, const char* name) const {
    return image ? class_from_name_(image, ns, name) : nullptr;
}

uint8_t* Runtime::compile(void* klass, const char* method, int argc, std::string& err) const {
    void* m = method_from_name_(klass, method, argc);
    if (!m) {
        err = std::string("method ") + method + " not found";
        return nullptr;
    }
    auto* code = static_cast<uint8_t*>(compile_method_(m));
    if (!code) err = std::string("method ") + method + " could not be compiled";
    return code;
}

int32_t Runtime::field_offset(void* klass, const char* field) const {
    void* f = klass ? field_from_name_(klass, field) : nullptr;
    return f ? static_cast<int32_t>(field_offset_(f)) : -1;
}

uint8_t* Runtime::static_data(void* klass) const {
    void* vtable = class_vtable_(domain_get_(), klass);
    return vtable ? static_cast<uint8_t*>(static_data_(vtable)) : nullptr;
}

int32_t Runtime::object_field_offset(const void* object, const char* field) const {
    return object ? field_offset(object_class_(object), field) : -1;
}

std::u16string Runtime::string_value(const void* str) const {
    if (!str || object_class_(str) != string_class_()) return {};
    const auto* p = static_cast<const uint8_t*>(str);
    const int32_t n = *reinterpret_cast<const int32_t*>(p + kStringLength);
    if (n <= 0 || n > kMaxStringLength) return {};
    return std::u16string(reinterpret_cast<const char16_t*>(p + kStringChars), static_cast<size_t>(n));
}

void* const* Runtime::array_items(const void* array, uint32_t& length) const {
    length = 0;
    if (!array) return nullptr;
    const auto* p = static_cast<const uint8_t*>(array);
    const char* items = array_addr_(array, sizeof(void*), 0);
    if (items != reinterpret_cast<const char*>(p + kArrayItems)) return nullptr;  // not the layout we know
    length = *reinterpret_cast<const uint32_t*>(p + kArrayLength);
    return reinterpret_cast<void* const*>(items);
}

} // namespace vnhook::mono
