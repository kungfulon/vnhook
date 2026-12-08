// Calls into the TJS2 script engine of a KiriKiri (TVP) game the way a
// KiriKiri plugin does: through the core's function exporter
// (iTVPFunctionExporter), the object the core hands to every plugin's V2Link.
// The exporter resolves functions by their C++ signature, e.g.
// "iTJSDispatch2 * ::TVPGetScriptDispatch()", so nothing here depends on
// where a particular build put them.
//
// TJS is single-threaded: everything except locate() must run on the game's
// main thread (see plat::call_on_window_thread).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace vnhook::tjs {

// A script value as received by a native function. Strings and integers are
// converted; anything else arrives as Other.
struct Value {
    enum Type { Void, String, Integer, Other } type = Void;
    std::u16string str;
    int64_t num = 0;
};

using NativeFn = void (*)(const std::vector<Value>& args);

// True when the host program is a KiriKiri core ("TVP(KIRIKIRI)" in its
// version resource, which stays readable while Steam's DRM unpacks the code).
bool is_tvp_core();

class Engine {
public:
    // Finds the exporter in the host program. Only reads memory; any thread.
    bool locate(std::string& err);
    const void* exporter() const { return exporter_; }

    // Main thread from here on. Resolves the engine functions used below.
    bool resolve(std::string& err);
    // Makes `fn` callable from scripts as the global function `name`. Only
    // one native function is supported; defining another replaces it.
    bool define_function(const char16_t* name, NativeFn fn, std::string& err);
    // Runs `script` in the global context. A script error is raised as a C++
    // exception by the engine, so scripts must catch their own errors.
    void execute(const std::u16string& script);

private:
    void* exporter_ = nullptr;
    void* get_script_dispatch_ = nullptr;
    void* execute_script_ = nullptr;
    void* string_ctor_ = nullptr;
    void* string_dtor_ = nullptr;
    void* create_native_method_ = nullptr;
};

} // namespace vnhook::tjs
