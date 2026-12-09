// Everything the hook needs from the OS. Only platform_win32.cpp implements
// this; the rest of the hook is plain C++ on top of it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace vnhook::plat {

struct Range {
    uint8_t* base = nullptr;
    size_t size = 0;
};

// Executable sections of the host program image (not of this DLL).
std::vector<Range> main_code_ranges(std::string& err);
// Executable sections of a loaded module (from loaded_module()).
std::vector<Range> module_code_ranges(void* module, std::string& err);
// The whole mapped image of the host program (headers and all sections).
Range main_image();
// File name (UTF-8) of the host program, e.g. "SiglusEngine.exe".
std::string main_module_name();
// Directory (UTF-8, trailing separator) of the module containing this code.
std::string self_dir();
std::string get_env(const char* name);
// Where vnhook-inject --config leaves this process's settings (see
// session_config_name()); the file may not exist.
std::string session_config_path();
bool remove_file(const std::string& utf8_path);
// A module already loaded into this process, by file name ("mono.dll"), or nullptr.
void* loaded_module(const char* name);
// An exported function or variable of a loaded module, or nullptr.
void* module_symbol(void* module, const char* name);

// The system's code page for programs that aren't Unicode (1252, 932, ...).
unsigned ansi_code_page();
// Text in a code page (932 for Shift-JIS) as UTF-16; "" if it isn't valid.
std::u16string decode_code_page(const char* s, size_t n, unsigned code_page);

void* alloc_exec(size_t size);
// Executable memory within 2 GB of `target` (reachable by a rel32 jump from
// it), or nullptr. For 64-bit processes; a 32-bit address space is that
// close anyway.
void* alloc_exec_near(const void* target, size_t size);
// Writes `n` bytes over existing code, handling page protection and caches.
bool patch_code(void* dst, const void* src, size_t n);
// Replaces the 8 bytes at `dst` (8-byte aligned) in one atomic write, if they
// still hold `expected`, so another thread running that code sees either.
bool patch_code_atomic(void* dst, uint64_t expected, uint64_t desired);
void flush_code(void* p, size_t n);
// True when [p, p+n) is committed, readable memory.
bool readable(const void* p, size_t n);
// True when p is in committed, executable memory.
bool executable(const void* p);

void debug_output(const std::string& utf8);

struct Window {
    uintptr_t handle = 0;
    std::string cls;  // window class name (UTF-8)
};
// Top-level windows owned by this process.
std::vector<Window> process_windows();
// Runs fn(ctx) on the thread that owns `window` and waits for it to return.
// False if the window is gone or its thread did not run it.
bool call_on_window_thread(uintptr_t window, void (*fn)(void*), void* ctx);

} // namespace vnhook::plat
