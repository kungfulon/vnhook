// Small JSON library: a writer for objects and a DOM parser.
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace vnhook {

void json_escape(std::string& out, const std::string& utf8);

class JsonObjectWriter {
public:
    JsonObjectWriter& str(const char* key, const std::string& utf8);
    JsonObjectWriter& num(const char* key, int64_t v);
    JsonObjectWriter& real(const char* key, double v);
    JsonObjectWriter& boolean(const char* key, bool v);
    // `json` is inserted verbatim (for arrays / nested objects).
    JsonObjectWriter& raw(const char* key, const std::string& json);
    // The finished object, without / with a trailing '\n'.
    std::string text() const;
    std::string line() const { return text() + "\n"; }

private:
    void key(const char* k);
    std::string buf_;
};

struct Json {
    enum Kind { Null, Bool, Number, String, Array, Object };
    Kind kind = Null;
    bool b = false;
    double n = 0;
    std::string s;                                    // String (UTF-8)
    std::vector<Json> items;                          // Array
    std::vector<std::pair<std::string, Json>> members;  // Object, in document order

    // Object member lookup; nullptr if absent or not an object.
    const Json* get(const std::string& key) const;
    std::string get_string(const std::string& key, const std::string& def = std::string()) const;
    double get_number(const std::string& key, double def = 0) const;
    bool get_bool(const std::string& key, bool def = false) const;

    // Builders, for documents written with json_serialize().
    static Json make_string(std::string utf8);
    static Json make_number(double v);
    static Json make_bool(bool v);
    static Json make_array();
    static Json make_object();
    // Sets an object member (replacing one with the same key) and returns it.
    Json& set(const std::string& key, Json v);
};

// Parses a complete JSON document. Returns false on malformed input.
bool json_parse(const std::string& text, Json& out);

// Writes `v` as JSON text; indent > 0 puts each member and item on its own
// line, indented by that many spaces per level. Integral numbers are written
// without a fraction.
std::string json_serialize(const Json& v, int indent = 0);

} // namespace vnhook
