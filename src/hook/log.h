// Append-only log file next to the hook DLL (vnhook.log).
#pragma once

#include <string>

namespace vnhook {

void log_open(const std::string& path_utf8);
void log_line(const std::string& utf8);

} // namespace vnhook
