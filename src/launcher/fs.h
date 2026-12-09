// File-system helpers for the launcher. Every path is UTF-8 in a std::string;
// these convert at the edge so the rest of the code never sees wide strings.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace vnhook::fs {

std::filesystem::path to_path(const std::string& utf8);
std::string from_path(const std::filesystem::path& p);

// `a` joined with `b`, using '/' unless `a` already ends with a separator.
std::string join(const std::string& a, const std::string& b);
std::string parent(const std::string& path);    // "" for a bare name
std::string file_name(const std::string& path);  // last component
std::string stem(const std::string& path);       // file name without extension
std::string extension(const std::string& path);  // ".exe", lower-cased
// The path with '/' or '\\' (whichever it uses) and redundant separators tidied, no trailing separator.
std::string normalize(const std::string& path);

bool exists(const std::string& path);
bool is_dir(const std::string& path);
bool is_file(const std::string& path);
uint64_t file_size(const std::string& path);

// Names (not paths) of the entries in `dir`, sorted; files, directories or both.
enum class Entries { Files, Dirs, All };
std::vector<std::string> list(const std::string& dir, Entries which = Entries::All);

bool read_file(const std::string& path, std::string& out);
// Writes through a temporary file and a rename, so a crash never leaves half a file.
bool write_file_atomic(const std::string& path, const std::string& data, std::string& err);
bool make_dirs(const std::string& dir);

// ASCII case-insensitive comparison, for Windows file names.
bool iequals(const std::string& a, const std::string& b);
std::string lower(std::string s);

} // namespace vnhook::fs
