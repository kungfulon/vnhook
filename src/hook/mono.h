// The Mono runtime of Unity games (Unity's mono.dll), through the embedding
// API it exports. Methods are found by class and name, and compiled to native
// code if the game has not run them yet, so hooks don't depend on addresses.
//
// Mono generates code per application domain and expects its callers to be
// threads it knows, so everything here except the object readers runs on the
// game's main thread.
#pragma once

#include <cstdint>
#include <string>

namespace vnhook::mono {

// True when this process is a Unity player (the engine's DLL is loaded; its
// scripting runtime may still be starting).
bool is_unity_player();
// True once the game has loaded its Mono runtime. Games built with IL2CPP
// have none.
bool runtime_loaded();

class Runtime {
public:
    // Resolves the embedding API of the loaded runtime.
    bool load(std::string& err);

    // The image of a loaded assembly ("Assembly-CSharp"), or nullptr.
    void* image(const char* assembly) const;
    // The class `ns`.`name` of an image, or nullptr.
    void* find_class(void* image, const char* ns, const char* name) const;
    // Native code of a method of `klass` taking `argc` arguments, compiled now
    // if needed; nullptr with `err` set if there is no such method.
    uint8_t* compile(void* klass, const char* method, int argc, std::string& err) const;
    // Byte offset of a field within an object of `klass` (including the
    // object header), or of a static field within static_data(); -1 if absent.
    int32_t field_offset(void* klass, const char* field) const;
    // Storage of `klass`'s static fields in the current domain.
    uint8_t* static_data(void* klass) const;
    // Offset of a field within objects of `object`'s actual class (e.g. a
    // generic List<string>); -1 if absent.
    int32_t object_field_offset(const void* object, const char* field) const;

    // Contents of a System.String; empty for null or any other object.
    std::u16string string_value(const void* str) const;
    // Elements of a reference-type array (T[]); nullptr when `array` is null.
    void* const* array_items(const void* array, uint32_t& length) const;

private:
    using ImageLoaded = void* (*)(const char*);
    using ClassFromName = void* (*)(void*, const char*, const char*);
    using MethodFromName = void* (*)(void*, const char*, int);
    using CompileMethod = void* (*)(void*);
    using FieldFromName = void* (*)(void*, const char*);
    using FieldOffset = uint32_t (*)(void*);
    using DomainGet = void* (*)();
    using ClassVtable = void* (*)(void*, void*);
    using StaticData = void* (*)(void*);
    using ObjectClass = void* (*)(const void*);
    using StringClass = void* (*)();
    using ArrayAddr = char* (*)(const void*, int, uintptr_t);

    ImageLoaded image_loaded_ = nullptr;
    ClassFromName class_from_name_ = nullptr;
    MethodFromName method_from_name_ = nullptr;
    CompileMethod compile_method_ = nullptr;
    FieldFromName field_from_name_ = nullptr;
    FieldOffset field_offset_ = nullptr;
    DomainGet domain_get_ = nullptr;
    ClassVtable class_vtable_ = nullptr;
    StaticData static_data_ = nullptr;
    ObjectClass object_class_ = nullptr;
    StringClass string_class_ = nullptr;
    ArrayAddr array_addr_ = nullptr;
};

} // namespace vnhook::mono
