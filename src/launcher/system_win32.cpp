// Windows implementation of system.h.
#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>
#include <thread>

#include "../common/utf.h"
#include "fs.h"
#include "line_splitter.h"
#include "system.h"

namespace vnhook::launcher::sys {

namespace {

std::wstring wide(const std::string& s) {
    std::u16string w = utf8_to_utf16(s);
    return std::wstring(w.begin(), w.end());
}

std::string narrow(const wchar_t* s, size_t n) {
    return utf16_to_utf8(reinterpret_cast<const char16_t*>(s), n);
}

std::string narrow(const std::wstring& s) {
    return narrow(s.data(), s.size());
}

std::string error_text(DWORD code) {
    wchar_t* buf = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, code, 0, reinterpret_cast<LPWSTR>(&buf), 0, nullptr);
    std::wstring msg = buf ? buf : L"";
    if (buf) LocalFree(buf);
    while (!msg.empty() && (msg.back() == L'\n' || msg.back() == L'\r' || msg.back() == L'.')) msg.pop_back();
    return msg.empty() ? "error " + std::to_string(code) : narrow(msg);
}

std::string env_var(const wchar_t* name) {
    DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
    if (n == 0) return {};
    std::wstring buf(n, L'\0');
    n = GetEnvironmentVariableW(name, &buf[0], n);
    buf.resize(n);
    return narrow(buf);
}

std::string known_folder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::string out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p) out = narrow(std::wstring(p));
    CoTaskMemFree(p);
    return out;
}

std::string registry_string(HKEY root, const wchar_t* key, const wchar_t* value) {
    wchar_t buf[MAX_PATH * 2];
    DWORD size = sizeof(buf);
    if (RegGetValueW(root, key, value, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS) return {};
    return narrow(std::wstring(buf));
}

// One argument quoted the way CommandLineToArgvW and the C runtime read it.
void append_quoted(std::wstring& out, const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        out += arg;
        return;
    }
    out += L'"';
    for (size_t i = 0;; ++i) {
        size_t slashes = 0;
        while (i < arg.size() && arg[i] == L'\\') {
            ++i;
            ++slashes;
        }
        if (i == arg.size()) {
            out.append(slashes * 2, L'\\');
            break;
        }
        if (arg[i] == L'"') {
            out.append(slashes * 2 + 1, L'\\');
        } else {
            out.append(slashes, L'\\');
        }
        out += arg[i];
    }
    out += L'"';
}

std::wstring command_line(const std::vector<std::string>& argv) {
    std::wstring out;
    for (size_t i = 0; i < argv.size(); ++i) {
        if (i) out += L' ';
        append_quoted(out, wide(argv[i]));
    }
    return out;
}

// The launcher's environment with `changes` applied, as a CreateProcessW block.
std::wstring environment_block(const std::vector<std::pair<std::string, std::string>>& changes) {
    struct Less {
        bool operator()(const std::wstring& a, const std::wstring& b) const { return _wcsicmp(a.c_str(), b.c_str()) < 0; }
    };
    std::map<std::wstring, std::wstring, Less> vars;
    if (wchar_t* env = GetEnvironmentStringsW()) {
        for (const wchar_t* p = env; *p; p += wcslen(p) + 1) {
            std::wstring entry = p;
            size_t eq = entry.find(L'=', 1);  // "=C:=C:\..." entries start with '='
            if (eq == std::wstring::npos) continue;
            vars[entry.substr(0, eq)] = entry.substr(eq + 1);
        }
        FreeEnvironmentStringsW(env);
    }
    for (const auto& kv : changes) vars[wide(kv.first)] = wide(kv.second);
    std::wstring block;
    for (const auto& kv : vars) {
        block += kv.first;
        block += L'=';
        block += kv.second;
        block += L'\0';
    }
    block += L'\0';
    return block;
}

std::string resolve_program(const std::string& name) {
    if (name.find_first_of("/\\") != std::string::npos) return name;
    std::string found = find_program(name);
    return found.empty() ? name : found;
}

} // namespace

std::string program_dir() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, &buf[0], static_cast<DWORD>(buf.size()));
        if (n == 0) return {};
        if (n < buf.size()) {
            buf.resize(n);
            break;
        }
        buf.resize(buf.size() * 2);
    }
    return fs::parent(narrow(buf));
}

std::string home_dir() {
    std::string h = env_var(L"USERPROFILE");
    return h.empty() ? known_folder(FOLDERID_Profile) : h;
}

std::string default_data_dir() {
    std::string base = known_folder(FOLDERID_LocalAppData);
    if (base.empty()) base = env_var(L"LOCALAPPDATA");
    return fs::join(base, "vnhook");
}

std::string steam_root_from_os() {
    std::string p = registry_string(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath");
    if (p.empty()) p = registry_string(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath");
    if (p.empty()) p = registry_string(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Valve\\Steam", L"InstallPath");
    for (char& c : p) {
        if (c == '/') c = '\\';
    }
    // SteamPath is stored lower-cased ("f:\games\steam"): ask the file system for
    // the folder's own spelling, which is what the user sees in Explorer.
    if (!p.empty()) {
        HANDLE h = CreateFileW(wide(p).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                               OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            wchar_t buf[MAX_PATH * 2];
            DWORD n = GetFinalPathNameByHandleW(h, buf, static_cast<DWORD>(sizeof(buf) / sizeof(buf[0])),
                                                FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
            CloseHandle(h);
            if (n > 0 && n < sizeof(buf) / sizeof(buf[0])) {
                std::string real = narrow(buf, n);
                if (real.rfind("\\\\?\\UNC\\", 0) == 0) real = "\\\\" + real.substr(8);
                else if (real.rfind("\\\\?\\", 0) == 0) real = real.substr(4);
                if (fs::iequals(real, p)) p = real;
            }
        }
    }
    if (p.size() >= 2 && p[1] == ':' && p[0] >= 'a' && p[0] <= 'z') p[0] = static_cast<char>(p[0] - 'a' + 'A');
    return p;
}

std::string find_program(const std::string& name) {
    std::wstring w = wide(name);
    wchar_t buf[MAX_PATH * 2];
    DWORD n = SearchPathW(nullptr, w.c_str(), L".exe", static_cast<DWORD>(sizeof(buf) / sizeof(buf[0])), buf, nullptr);
    if (n == 0 || n >= sizeof(buf) / sizeof(buf[0])) return {};
    std::string path = narrow(buf, n);
    // The Microsoft Store's python.exe stand-in opens the Store instead of running Python.
    if (fs::lower(path).find("\\microsoft\\windowsapps\\") != std::string::npos) return {};
    return path;
}

int64_t unix_time() {
    return static_cast<int64_t>(std::time(nullptr));
}

long current_pid() {
    return static_cast<long>(GetCurrentProcessId());
}

LocalPipe::LocalPipe() : h_(-1) {}
LocalPipe::~LocalPipe() { close(); }

bool LocalPipe::connect(const std::string& path) {
    close();
    HANDLE h = CreateFileW(wide(path).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    h_ = reinterpret_cast<intptr_t>(h);
    return true;
}

bool LocalPipe::is_open() const { return h_ != -1; }

bool LocalPipe::write_all(const std::string& data) {
    if (h_ == -1) return false;
    size_t off = 0;
    while (off < data.size()) {
        DWORD n = 0;
        if (!WriteFile(reinterpret_cast<HANDLE>(h_), data.data() + off, static_cast<DWORD>(data.size() - off), &n,
                       nullptr) ||
            n == 0) {
            close();
            return false;
        }
        off += n;
    }
    return true;
}

int LocalPipe::read(char* buf, size_t len, int timeout_ms) {
    if (h_ == -1) return -1;
    HANDLE h = reinterpret_cast<HANDLE>(h_);
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    for (;;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(h, nullptr, 0, nullptr, &avail, nullptr)) {
            close();
            return -1;
        }
        if (avail > 0) {
            DWORD n = 0;
            if (!ReadFile(h, buf, static_cast<DWORD>(std::min<size_t>(len, avail)), &n, nullptr) || n == 0) {
                close();
                return -1;
            }
            return static_cast<int>(n);
        }
        if (std::chrono::steady_clock::now() >= until) return 0;
        Sleep(10);
    }
}

void LocalPipe::close() {
    if (h_ != -1) CloseHandle(reinterpret_cast<HANDLE>(h_));
    h_ = -1;
}

bool open_url(const std::string& url) {
    auto r = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", wide(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    return r > 32;
}

bool open_folder(const std::string& dir) {
    auto r = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", wide(dir).c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    return r > 32;
}

namespace {

Dialog run_dialog(bool folders, const std::string& title, const std::string& start_dir,
                  const std::vector<FileFilter>& filters, std::string& out) {
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileOpenDialog* dlg = nullptr;
    Dialog result = Dialog::Unavailable;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        opts |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST;
        if (folders) opts |= FOS_PICKFOLDERS;
        else opts |= FOS_FILEMUSTEXIST;
        dlg->SetOptions(opts);
        dlg->SetTitle(wide(title).c_str());

        std::vector<std::wstring> names, specs;
        for (const auto& f : filters) {
            names.push_back(wide(f.name));
            specs.push_back(wide(f.patterns));
        }
        if (!folders && !filters.empty()) {
            names.push_back(L"All files");
            specs.push_back(L"*.*");
            std::vector<COMDLG_FILTERSPEC> fs_specs;
            for (size_t i = 0; i < names.size(); ++i) fs_specs.push_back({names[i].c_str(), specs[i].c_str()});
            dlg->SetFileTypes(static_cast<UINT>(fs_specs.size()), fs_specs.data());
        }
        if (!start_dir.empty()) {
            IShellItem* folder = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(wide(fs::normalize(start_dir)).c_str(), nullptr,
                                                      IID_PPV_ARGS(&folder)))) {
                dlg->SetFolder(folder);
                folder->Release();
            }
        }
        const HRESULT hr = dlg->Show(GetActiveWindow());
        result = Dialog::Cancelled;
        IShellItem* item = nullptr;
        if (SUCCEEDED(hr) && SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                out = narrow(std::wstring(path));
                result = Dialog::Ok;
            }
            CoTaskMemFree(path);
            item->Release();
        }
        dlg->Release();
    }
    if (SUCCEEDED(init)) CoUninitialize();
    return result;
}

} // namespace

Dialog pick_file(const std::string& title, const std::string& start_dir, const std::vector<FileFilter>& filters,
                 std::string& out) {
    return run_dialog(false, title, start_dir, filters, out);
}

Dialog pick_folder(const std::string& title, const std::string& start_dir, std::string& out) {
    return run_dialog(true, title, start_dir, {}, out);
}

std::string describe(const Command& cmd) {
    return narrow(command_line(cmd.argv));
}

// --- child processes ---------------------------------------------------------

namespace {

struct Reader {
    std::mutex mu;
    std::condition_variable cv;
    Process::LineHandler handler;
    bool done = false;

    void line(const std::string& s) {
        std::lock_guard<std::mutex> lock(mu);
        if (handler) handler(s);
    }
};

} // namespace

struct Process::Impl {
    HANDLE process = nullptr;
    HANDLE job = nullptr;
    DWORD pid = 0;
    int exit = -1;
    std::shared_ptr<Reader> reader;

    ~Impl() {
        if (reader) {
            std::lock_guard<std::mutex> lock(reader->mu);
            reader->handler = nullptr;
        }
        if (process) CloseHandle(process);
        // The job kills whatever of the program still runs when its last handle closes.
        if (job) CloseHandle(job);
    }
};

Process::Process() : impl_(new Impl) {}

Process::~Process() {
    stop();
}

bool Process::start(const Command& cmd, LineHandler on_line, std::string& err) {
    if (impl_->process) {
        err = "already started";
        return false;
    }
    if (cmd.argv.empty()) {
        err = "no program";
        return false;
    }
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE read_end = nullptr, write_end = nullptr;
    if (!CreatePipe(&read_end, &write_end, &sa, 0)) {
        err = "CreatePipe: " + error_text(GetLastError());
        return false;
    }
    SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);
    HANDLE null_in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);

    // Only these two handles go to the child, even if another thread is
    // starting a program at the same time with its own pipe.
    HANDLE inherit[2] = {write_end, null_in};
    SIZE_T attr_size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
    std::vector<unsigned char> attr_buf(attr_size);
    auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.data());
    InitializeProcThreadAttributeList(attrs, 1, 0, &attr_size);
    UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit,
                              null_in != INVALID_HANDLE_VALUE ? sizeof(inherit) : sizeof(HANDLE), nullptr, nullptr);

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = null_in != INVALID_HANDLE_VALUE ? null_in : nullptr;
    si.StartupInfo.hStdOutput = write_end;
    si.StartupInfo.hStdError = write_end;
    si.lpAttributeList = attrs;

    const std::string program = resolve_program(cmd.argv[0]);
    std::vector<std::string> argv = cmd.argv;
    argv[0] = program;
    std::wstring line = command_line(argv);
    std::wstring env = environment_block(cmd.env);
    std::wstring cwd = wide(cmd.cwd);
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(wide(program).c_str(), &line[0], nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT |
                                       EXTENDED_STARTUPINFO_PRESENT,
                                   &env[0], cwd.empty() ? nullptr : cwd.c_str(), &si.StartupInfo, &pi);
    const DWORD create_error = GetLastError();
    DeleteProcThreadAttributeList(attrs);
    CloseHandle(write_end);
    if (null_in != INVALID_HANDLE_VALUE) CloseHandle(null_in);
    if (!ok) {
        CloseHandle(read_end);
        err = program + ": " + error_text(create_error);
        return false;
    }

    // A job ties the program's lifetime (and its children's, unless they
    // break away) to this object, and to the launcher should it crash.
    impl_->job = CreateJobObjectW(nullptr, nullptr);
    if (impl_->job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!cmd.stop_children) info.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK;
        SetInformationJobObject(impl_->job, JobObjectExtendedLimitInformation, &info, sizeof(info));
        if (!AssignProcessToJobObject(impl_->job, pi.hProcess)) {
            CloseHandle(impl_->job);
            impl_->job = nullptr;
        }
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    impl_->process = pi.hProcess;
    impl_->pid = pi.dwProcessId;

    auto reader = std::make_shared<Reader>();
    reader->handler = std::move(on_line);
    impl_->reader = reader;
    std::thread([reader, read_end] {
        LineSplitter split([&](const std::string& s) { reader->line(s); });
        char buf[4096];
        DWORD n = 0;
        while (ReadFile(read_end, buf, sizeof(buf), &n, nullptr) && n > 0) split.feed(buf, n);
        split.finish();
        CloseHandle(read_end);
        std::lock_guard<std::mutex> lock(reader->mu);
        reader->done = true;
        reader->cv.notify_all();
    }).detach();
    return true;
}

bool Process::running() {
    return impl_->process && WaitForSingleObject(impl_->process, 0) == WAIT_TIMEOUT;
}

int Process::exit_code() {
    if (!impl_->process || running()) return -1;
    DWORD code = 0;
    GetExitCodeProcess(impl_->process, &code);
    return static_cast<int>(code);
}

void Process::stop() {
    if (!impl_->process) return;
    if (running()) {
        if (impl_->job) TerminateJobObject(impl_->job, 1);
        else TerminateProcess(impl_->process, 1);
        WaitForSingleObject(impl_->process, 2000);
    }
}

bool Process::wait(int ms) {
    if (!impl_->process) return true;
    const DWORD start = GetTickCount();
    if (WaitForSingleObject(impl_->process, static_cast<DWORD>(ms)) != WAIT_OBJECT_0) return false;
    // The rest of the output arrives once the pipe closes.
    const DWORD spent = GetTickCount() - start;
    const DWORD left = spent < static_cast<DWORD>(ms) ? static_cast<DWORD>(ms) - spent : 0;
    std::unique_lock<std::mutex> lock(impl_->reader->mu);
    return impl_->reader->cv.wait_for(lock, std::chrono::milliseconds(left + 200), [&] { return impl_->reader->done; });
}

long Process::pid() const {
    return static_cast<long>(impl_->pid);
}

bool spawn_detached(const Command& cmd, std::string& err) {
    if (cmd.argv.empty()) {
        err = "no program";
        return false;
    }
    const std::string program = resolve_program(cmd.argv[0]);
    std::vector<std::string> argv = cmd.argv;
    argv[0] = program;
    std::wstring line = command_line(argv);
    std::wstring env = environment_block(cmd.env);
    std::wstring cwd = wide(cmd.cwd.empty() ? fs::parent(program) : cmd.cwd);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(wide(program).c_str(), &line[0], nullptr, nullptr, FALSE,
                        CREATE_UNICODE_ENVIRONMENT | CREATE_BREAKAWAY_FROM_JOB, &env[0],
                        cwd.empty() ? nullptr : cwd.c_str(), &si, &pi)) {
        // Not allowed to leave the launcher's own job (if it runs in one): start it inside.
        if (GetLastError() != ERROR_ACCESS_DENIED ||
            !CreateProcessW(wide(program).c_str(), &line[0], nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT,
                            &env[0], cwd.empty() ? nullptr : cwd.c_str(), &si, &pi)) {
            err = program + ": " + error_text(GetLastError());
            return false;
        }
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

} // namespace vnhook::launcher::sys
