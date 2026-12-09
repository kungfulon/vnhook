#include "fs.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <system_error>

namespace vnhook::fs {

namespace stdfs = std::filesystem;

stdfs::path to_path(const std::string& utf8) {
    return stdfs::u8path(utf8);
}

std::string from_path(const stdfs::path& p) {
    return p.u8string();
}

namespace {
bool is_sep(char c) { return c == '/' || c == '\\'; }
}

std::string join(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    // Keep Windows paths looking like Windows paths: "C:\x" + "a/b" -> "C:\x\a\b".
    const bool windows = a.find('\\') != std::string::npos && a.find('/') == std::string::npos;
    std::string tail = b;
    if (windows) {
        for (char& c : tail) {
            if (c == '/') c = '\\';
        }
    }
    if (is_sep(a.back())) return a + tail;
    return a + (windows ? '\\' : '/') + tail;
}

std::string parent(const std::string& path) {
    size_t end = path.size();
    while (end > 1 && is_sep(path[end - 1])) --end;
    size_t slash = path.find_last_of("/\\", end - 1);
    if (slash == std::string::npos) return {};
    if (slash == 0) return path.substr(0, 1);
    // "C:\x" -> "C:\"
    if (slash == 2 && path[1] == ':') return path.substr(0, 3);
    return path.substr(0, slash);
}

std::string file_name(const std::string& path) {
    size_t end = path.size();
    while (end > 0 && is_sep(path[end - 1])) --end;
    size_t slash = path.find_last_of("/\\", end ? end - 1 : 0);
    return slash == std::string::npos ? path.substr(0, end) : path.substr(slash + 1, end - slash - 1);
}

std::string stem(const std::string& path) {
    std::string n = file_name(path);
    size_t dot = n.find_last_of('.');
    return dot == std::string::npos || dot == 0 ? n : n.substr(0, dot);
}

std::string extension(const std::string& path) {
    std::string n = file_name(path);
    size_t dot = n.find_last_of('.');
    return dot == std::string::npos || dot == 0 ? std::string() : lower(n.substr(dot));
}

std::string normalize(const std::string& path) {
    if (path.empty()) return path;
    const bool backslash = path.find('\\') != std::string::npos && path.find('/') == std::string::npos;
    const char sep = backslash ? '\\' : '/';
    std::string out;
    out.reserve(path.size());
    for (size_t i = 0; i < path.size(); ++i) {
        char c = is_sep(path[i]) ? sep : path[i];
        // Keep a leading "\\" (UNC) but collapse doubled separators elsewhere.
        if (c == sep && !out.empty() && out.back() == sep && i > 1) continue;
        out += c;
    }
    while (out.size() > 1 && out.back() == sep && !(out.size() == 3 && out[1] == ':')) out.pop_back();
    return out;
}

bool exists(const std::string& path) {
    std::error_code ec;
    return !path.empty() && stdfs::exists(to_path(path), ec);
}

bool is_dir(const std::string& path) {
    std::error_code ec;
    return !path.empty() && stdfs::is_directory(to_path(path), ec);
}

bool is_file(const std::string& path) {
    std::error_code ec;
    return !path.empty() && stdfs::is_regular_file(to_path(path), ec);
}

uint64_t file_size(const std::string& path) {
    std::error_code ec;
    auto n = stdfs::file_size(to_path(path), ec);
    return ec ? 0 : static_cast<uint64_t>(n);
}

std::vector<std::string> list(const std::string& dir, Entries which) {
    std::vector<std::string> out;
    std::error_code ec;
    stdfs::directory_iterator it(to_path(dir), stdfs::directory_options::skip_permission_denied, ec);
    for (; !ec && it != stdfs::directory_iterator(); it.increment(ec)) {
        std::error_code ec2;
        const bool d = it->is_directory(ec2);
        if ((which == Entries::Files && d) || (which == Entries::Dirs && !d)) continue;
        out.push_back(from_path(it->path().filename()));
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool read_file(const std::string& path, std::string& out) {
    std::ifstream in(to_path(path), std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

bool make_dirs(const std::string& dir) {
    std::error_code ec;
    stdfs::create_directories(to_path(dir), ec);
    return is_dir(dir);
}

bool write_file_atomic(const std::string& path, const std::string& data, std::string& err) {
    const std::string dir = parent(path);
    if (!dir.empty() && !make_dirs(dir)) {
        err = "cannot create " + dir;
        return false;
    }
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(to_path(tmp), std::ios::binary | std::ios::trunc);
        if (!out) {
            err = "cannot write " + tmp;
            return false;
        }
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        if (!out) {
            err = "cannot write " + tmp;
            return false;
        }
    }
    std::error_code ec;
    stdfs::rename(to_path(tmp), to_path(path), ec);
    if (ec) {
        err = "cannot replace " + path + ": " + ec.message();
        return false;
    }
    return true;
}

bool iequals(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    }
    return true;
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

} // namespace vnhook::fs
