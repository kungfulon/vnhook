// vnhook-inject: loads vnhook.dll into a running (or freshly launched) game
// with CreateRemoteThread + LoadLibraryW. Works the same under Wine.
//
// Exit codes: 0 injected (or already loaded; with --watch, once the game has
// exited), 1 failed, 2 bad arguments, 3 the game has the other bitness (the
// message names its pid, so the other build's injector can take over).
#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>

#include <cstdio>
#include <string>
#include <vector>

#include "../common/config.h"
#include "../common/utf.h"
#if !defined(_WIN64)
#  include "../common/rosetta_wow64.h"
#endif

namespace {

using vnhook::utf16_to_utf8;

std::string u8(const std::wstring& w) {
    return utf16_to_utf8(reinterpret_cast<const char16_t*>(w.data()), w.size());
}

void say(const std::string& s) {
    std::fwrite(s.data(), 1, s.size(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

std::string last_error_text(DWORD code = GetLastError()) {
    wchar_t* buf = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, code, 0, reinterpret_cast<LPWSTR>(&buf), 0, nullptr);
    std::wstring msg = buf ? buf : L"";
    if (buf) LocalFree(buf);
    while (!msg.empty() && (msg.back() == L'\n' || msg.back() == L'\r')) msg.pop_back();
    return "error " + std::to_string(code) + (msg.empty() ? "" : " (" + u8(msg) + ")");
}

std::wstring self_dir() {
    std::wstring buf(MAX_PATH, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, &buf[0], static_cast<DWORD>(buf.size()));
    buf.resize(n);
    size_t slash = buf.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"" : buf.substr(0, slash + 1);
}

std::wstring full_path(const std::wstring& p) {
    DWORD n = GetFullPathNameW(p.c_str(), 0, nullptr, nullptr);
    if (n == 0) return p;
    std::wstring out(n, L'\0');
    n = GetFullPathNameW(p.c_str(), n, &out[0], nullptr);
    out.resize(n);
    return out;
}

std::wstring base_name(const std::wstring& p) {
    size_t slash = p.find_last_of(L"\\/");
    return slash == std::wstring::npos ? p : p.substr(slash + 1);
}

std::vector<DWORD> find_processes(const std::wstring& exe) {
    std::vector<DWORD> pids;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return pids;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (lstrcmpiW(pe.szExeFile, exe.c_str()) == 0) pids.push_back(pe.th32ProcessID);
    }
    CloseHandle(snap);
    return pids;
}

bool module_loaded(DWORD pid, const std::wstring& dll_path) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) return false;
    MODULEENTRY32W me{};
    me.dwSize = sizeof(me);
    bool found = false;
    for (BOOL ok = Module32FirstW(snap, &me); ok && !found; ok = Module32NextW(snap, &me)) {
        found = lstrcmpiW(me.szExePath, dll_path.c_str()) == 0;
    }
    CloseHandle(snap);
    return found;
}

enum class Injected { Ok, Failed, WrongBitness };

Injected inject(DWORD pid, const std::wstring& dll) {
    HANDLE proc = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
                                  PROCESS_VM_WRITE | PROCESS_VM_READ,
                              FALSE, pid);
    if (!proc) {
        say("OpenProcess(" + std::to_string(pid) + ") failed: " + last_error_text());
        return Injected::Failed;
    }

    BOOL self_wow = FALSE, target_wow = FALSE;
    IsWow64Process(GetCurrentProcess(), &self_wow);
    IsWow64Process(proc, &target_wow);
    if (self_wow != target_wow) {
        const std::string which = "the game (pid " + std::to_string(pid) + ") is ";
        say(which + (sizeof(void*) == 8 ? "32-bit: use vnhook-inject and vnhook.dll from the 32-bit build"
                                         : "64-bit: use vnhook-inject and vnhook.dll from the 64-bit build"));
        CloseHandle(proc);
        return Injected::WrongBitness;
    }

    const SIZE_T bytes = (dll.size() + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(proc, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    bool ok = false;
    if (!remote) {
        say("VirtualAllocEx failed: " + last_error_text());
    } else if (!WriteProcessMemory(proc, remote, dll.c_str(), bytes, nullptr)) {
        say("WriteProcessMemory failed: " + last_error_text());
    } else {
        // kernel32 is mapped at the same address in every process of the same bitness.
        auto load = reinterpret_cast<LPTHREAD_START_ROUTINE>(
            GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
        HANDLE th = CreateRemoteThread(proc, nullptr, 0, load, remote, 0, nullptr);
        if (!th) {
            say("CreateRemoteThread failed: " + last_error_text());
        } else {
            WaitForSingleObject(th, 15000);
            DWORD code = 0;
            GetExitCodeThread(th, &code);
            CloseHandle(th);
            ok = code != 0;
            if (!ok) {
                say(std::string("LoadLibraryW failed inside the target (check that the DLL is ") +
                    (sizeof(void*) == 8 ? "64" : "32") + "-bit, like the game, and its path is readable)");
            }
        }
    }
    if (remote) VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
    CloseHandle(proc);
    return ok ? Injected::Ok : Injected::Failed;
}

struct WindowSearch {
    DWORD pid;
    bool found;
};

// EnumWindows callback: a lambda would convert to a cdecl pointer, and the
// 32-bit WNDENUMPROC is stdcall, which only MSVC converts to.
BOOL CALLBACK find_window(HWND w, LPARAM lp) {
    auto* s = reinterpret_cast<WindowSearch*>(lp);
    DWORD owner = 0;
    GetWindowThreadProcessId(w, &owner);
    if (owner == s->pid && IsWindowVisible(w) && !GetWindow(w, GW_OWNER)) {
        s->found = true;
        return FALSE;
    }
    return TRUE;
}

// True once the process shows a top-level window of its own: by then a
// Steam game's DRM has unpacked its code.
bool has_window(DWORD pid) {
    WindowSearch search{pid, false};
    EnumWindows(find_window, reinterpret_cast<LPARAM>(&search));
    return search.found;
}

std::wstring temp_dir() {
    wchar_t buf[MAX_PATH + 1];
    DWORD n = GetTempPathW(MAX_PATH + 1, buf);
    return n == 0 || n > MAX_PATH ? std::wstring() : std::wstring(buf, n);
}

// Copies `config` to where the hook loaded into `pid` looks for its settings.
bool hand_over_config(DWORD pid, const std::wstring& config, std::wstring& written) {
    const std::u16string name = vnhook::utf8_to_utf16(vnhook::session_config_name(pid));
    written = temp_dir() + std::wstring(name.begin(), name.end());
    if (CopyFileW(config.c_str(), written.c_str(), FALSE)) return true;
    say("cannot copy " + u8(config) + " to " + u8(written) + ": " + last_error_text());
    return false;
}

// Blocks until process `pid` exits.
void watch(DWORD pid) {
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!h) return;
    WaitForSingleObject(h, INFINITE);
    CloseHandle(h);
    say("pid " + std::to_string(pid) + " exited");
}

DWORD launch(const std::wstring& exe, const std::vector<std::wstring>& args) {
    std::wstring path = full_path(exe);
    std::wstring cmd = L"\"" + path + L"\"";
    for (const auto& a : args) cmd += L" \"" + a + L"\"";
    std::wstring dir = path.substr(0, path.find_last_of(L"\\/") + 1);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(path.c_str(), &cmd[0], nullptr, nullptr, FALSE, 0, nullptr,
                        dir.empty() ? nullptr : dir.c_str(), &si, &pi)) {
        say("CreateProcess failed: " + last_error_text());
        return 0;
    }
    // Let the game finish initialising before touching it.
    WaitForInputIdle(pi.hProcess, 30000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return pi.dwProcessId;
}

void usage() {
    say("usage: vnhook-inject [--name EXE | --pid PID | --launch EXE [ARGS...]] [options]\n"
        "\n"
        "  --name EXE           inject into the running process named EXE (default: SiglusEngine.exe)\n"
        "  --pid PID            inject into process PID\n"
        "  --launch EXE         start EXE (remaining arguments are passed to it), then inject\n"
        "  --dll PATH           hook DLL to load (default: vnhook.dll next to this program)\n"
        "  --config FILE        settings for the hook, read over the vnhook.ini next to the DLL\n"
        "  --wait               keep looking until the process appears\n"
        "  --wait-window        with --name: inject once the process shows a window (a Steam\n"
        "                       game's DRM has unpacked it by then)\n"
        "  --attach-if-running  with --launch: inject into EXE if it is already running\n"
        "                       instead of starting it again\n"
        "  --watch              stay until the game exits");
}

} // namespace

int main() {
    SetConsoleOutputCP(CP_UTF8);
#if !defined(_WIN64)
    // This program also runs 32-bit under Wine (src/common/rosetta_wow64.h).
    const auto fix = vnhook::rosetta_wow64::apply();
    if (fix.outcome == vnhook::rosetta_wow64::Outcome::Failed) say("Rosetta 2 fix: " + fix.message);
#endif
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring name = L"SiglusEngine.exe";
    std::wstring dll = self_dir() + L"vnhook.dll";
    std::wstring config;
    std::wstring launch_exe;
    std::vector<std::wstring> launch_args;
    DWORD pid = 0;
    bool wait = false, wait_window = false, attach_if_running = false, keep_watching = false;

    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        bool has_value = i + 1 < argc;
        if (a == L"--name" && has_value) {
            name = argv[++i];
        } else if (a == L"--pid" && has_value) {
            pid = static_cast<DWORD>(wcstoul(argv[++i], nullptr, 10));
        } else if (a == L"--dll" && has_value) {
            dll = argv[++i];
        } else if (a == L"--config" && has_value) {
            config = argv[++i];
        } else if (a == L"--wait") {
            wait = true;
        } else if (a == L"--wait-window") {
            wait_window = true;
        } else if (a == L"--attach-if-running") {
            attach_if_running = true;
        } else if (a == L"--watch") {
            keep_watching = true;
        } else if (a == L"--launch" && has_value) {
            launch_exe = argv[++i];
            while (++i < argc) launch_args.push_back(argv[i]);
        } else {
            usage();
            return a == L"--help" || a == L"-h" ? 0 : 2;
        }
    }
    LocalFree(argv);

    dll = full_path(dll);
    if (GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES) {
        say("hook DLL not found: " + u8(dll));
        return 1;
    }
    if (!config.empty()) {
        config = full_path(config);
        if (GetFileAttributesW(config.c_str()) == INVALID_FILE_ATTRIBUTES) {
            say("settings file not found: " + u8(config));
            return 1;
        }
    }

    if (!launch_exe.empty() && attach_if_running) {
        std::vector<DWORD> pids = find_processes(base_name(launch_exe));
        if (!pids.empty()) {
            pid = pids.front();
            say(u8(base_name(launch_exe)) + " is already running (pid " + std::to_string(pid) + ")");
            launch_exe.clear();
        }
    }
    if (!launch_exe.empty()) {
        pid = launch(launch_exe, launch_args);
        if (!pid) return 1;
        say("launched " + u8(base_name(launch_exe)) + " (pid " + std::to_string(pid) + ")");
    } else if (pid == 0) {
        bool announced = false;
        for (;;) {
            std::vector<DWORD> pids = find_processes(name);
            if (!pids.empty()) {
                pid = pids.front();
                if (!wait_window || has_window(pid)) {
                    if (pids.size() > 1) say("several " + u8(name) + " processes; using pid " + std::to_string(pid));
                    break;
                }
                if (!announced) say("waiting for " + u8(name) + " (pid " + std::to_string(pid) + ") to show its window");
                announced = true;
            } else if (!wait) {
                say(u8(name) + " is not running (use --wait to wait for it)");
                return 1;
            } else if (!announced) {
                say("waiting for " + u8(name) + " to start");
                announced = true;
            }
            Sleep(wait_window ? 500 : 1000);
        }
    }

    if (module_loaded(pid, dll)) {
        say("vnhook is already loaded in pid " + std::to_string(pid));
    } else {
        std::wstring handed_over;
        if (!config.empty() && !hand_over_config(pid, config, handed_over)) return 1;
        const Injected result = inject(pid, dll);
        if (result != Injected::Ok) {
            // Nobody will read the settings: don't leave them to a later process with this pid.
            if (!handed_over.empty()) DeleteFileW(handed_over.c_str());
            return result == Injected::WrongBitness ? 3 : 1;
        }
        say("injected " + u8(base_name(dll)) + " into pid " + std::to_string(pid) +
            "; connect with vnhook-client (log: " + u8(dll.substr(0, dll.find_last_of(L"\\/") + 1)) + "vnhook.log)");
    }
    if (keep_watching) watch(pid);
    return 0;
}
