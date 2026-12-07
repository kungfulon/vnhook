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
// File name (UTF-8) of the host program, e.g. "SiglusEngine.exe".
std::string main_module_name();
// Directory (UTF-8, trailing separator) of the module containing this code.
std::string self_dir();
std::string get_env(const char* name);

void* alloc_exec(size_t size);
// Writes `n` bytes over existing code, handling page protection and caches.
bool patch_code(void* dst, const void* src, size_t n);
void flush_code(void* p, size_t n);
// True when [p, p+n) is committed, readable memory.
bool readable(const void* p, size_t n);

void debug_output(const std::string& utf8);

} // namespace vnhook::plat
