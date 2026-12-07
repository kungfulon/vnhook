// Small desktop helpers shared by the command-line tools.
#pragma once

#include <string>

namespace vnhook {

// Writes UTF-8 to stdout; uses WriteConsoleW on a Windows console so
// Japanese renders regardless of the console code page.
void console_write(const std::string& utf8);

// Copies text to the system clipboard. Windows only; returns false elsewhere.
bool clipboard_set(const std::string& utf8);

// Directory (UTF-8, trailing separator) of the running executable.
std::string executable_dir(const char* argv0);

} // namespace vnhook
