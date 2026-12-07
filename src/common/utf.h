// UTF-16 <-> UTF-8 conversion without any OS dependency.
#pragma once

#include <cstddef>
#include <string>

namespace vnhook {

// Invalid sequences (lone surrogates, truncated input) become U+FFFD.
std::string utf16_to_utf8(const char16_t* s, size_t n);
std::string utf16_to_utf8(const std::u16string& s);
std::u16string utf8_to_utf16(const std::string& s);

// Appends one code point encoded as UTF-8.
void append_utf8(std::string& out, char32_t cp);

} // namespace vnhook
