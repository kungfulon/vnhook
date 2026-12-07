#include "console.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <thread>

#include "utf.h"

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#elif defined(__linux__)
#  include <unistd.h>
#endif

namespace vnhook {

void console_write(const std::string& utf8) {
#ifdef _WIN32
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode;
    if (GetConsoleMode(h, &mode)) {
        std::u16string w = utf8_to_utf16(utf8);
        DWORD written;
        WriteConsoleW(h, w.data(), static_cast<DWORD>(w.size()), &written, nullptr);
        return;
    }
#endif
    std::fwrite(utf8.data(), 1, utf8.size(), stdout);
    std::fflush(stdout);
}

bool clipboard_set(const std::string& utf8) {
#ifdef _WIN32
    std::u16string w = utf8_to_utf16(utf8);
    const size_t bytes = (w.size() + 1) * sizeof(char16_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) return false;
    std::memcpy(GlobalLock(mem), w.c_str(), bytes);
    GlobalUnlock(mem);
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (OpenClipboard(nullptr)) {
            EmptyClipboard();
            bool ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
            CloseClipboard();
            if (!ok) GlobalFree(mem);
            return ok;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    GlobalFree(mem);
    return false;
#else
    (void)utf8;
    return false;
#endif
}

std::string executable_dir(const char* argv0) {
    std::filesystem::path p;
#ifdef _WIN32
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(sizeof(buf) / sizeof(buf[0])));
    if (n > 0) p = std::filesystem::path(std::wstring(buf, n));
#elif defined(__linux__)
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf));
    if (n > 0) p = std::filesystem::path(std::string(buf, static_cast<size_t>(n)));
#endif
    if (p.empty() && argv0) p = std::filesystem::absolute(std::filesystem::u8path(argv0));
    std::string dir = p.parent_path().u8string();
    if (!dir.empty() && dir.back() != '/' && dir.back() != '\\') dir += '/';
    return dir;
}

} // namespace vnhook
