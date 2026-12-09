// What the launcher can tell about a game from its files alone.
#pragma once

#include <string>
#include <vector>

namespace vnhook::launcher {

// 32 or 64 for a Windows x86 / x64 program (read from its PE header), 0 otherwise.
int pe_bits(const std::string& exe_path);

// The engine the files in `dir` belong to, as the hook names it
// ("SiglusEngine", "KiriKiri", "Unity", "PAL", "LUCA System"), or "".
std::string guess_engine(const std::string& dir);

// Programs (.exe file names) in `dir`, the likeliest game first: installers,
// crash handlers and runtimes last.
std::vector<std::string> candidate_programs(const std::string& dir);

} // namespace vnhook::launcher
