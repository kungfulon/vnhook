#include "json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "utf.h"

namespace vnhook {

void json_escape(std::string& out, const std::string& utf8) {
    static const char hex[] = "0123456789abcdef";
    out += '"';
    for (unsigned char c : utf8) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                out += "\\u00";
                out += hex[c >> 4];
                out += hex[c & 0xF];
            } else {
                out += static_cast<char>(c);
            }
        }
    }
    out += '"';
}

void JsonObjectWriter::key(const char* k) {
    buf_ += buf_.empty() ? '{' : ',';
    json_escape(buf_, k);
    buf_ += ':';
}

JsonObjectWriter& JsonObjectWriter::str(const char* k, const std::string& utf8) {
    key(k);
    json_escape(buf_, utf8);
    return *this;
}

JsonObjectWriter& JsonObjectWriter::num(const char* k, int64_t v) {
    key(k);
    buf_ += std::to_string(v);
    return *this;
}

JsonObjectWriter& JsonObjectWriter::real(const char* k, double v) {
    key(k);
    char tmp[32];
    std::snprintf(tmp, sizeof(tmp), "%.6g", v);
    buf_ += tmp;
    return *this;
}

JsonObjectWriter& JsonObjectWriter::boolean(const char* k, bool v) {
    key(k);
    buf_ += v ? "true" : "false";
    return *this;
}

JsonObjectWriter& JsonObjectWriter::raw(const char* k, const std::string& json) {
    key(k);
    buf_ += json;
    return *this;
}

std::string JsonObjectWriter::text() const {
    return (buf_.empty() ? std::string("{") : buf_) + "}";
}

const Json* Json::get(const std::string& key) const {
    if (kind != Object) return nullptr;
    for (const auto& m : members) {
        if (m.first == key) return &m.second;
    }
    return nullptr;
}

std::string Json::get_string(const std::string& key, const std::string& def) const {
    const Json* v = get(key);
    return v && v->kind == String ? v->s : def;
}

double Json::get_number(const std::string& key, double def) const {
    const Json* v = get(key);
    return v && v->kind == Number ? v->n : def;
}

bool Json::get_bool(const std::string& key, bool def) const {
    const Json* v = get(key);
    return v && v->kind == Bool ? v->b : def;
}

Json Json::make_string(std::string utf8) {
    Json j;
    j.kind = String;
    j.s = std::move(utf8);
    return j;
}

Json Json::make_number(double v) {
    Json j;
    j.kind = Number;
    j.n = v;
    return j;
}

Json Json::make_bool(bool v) {
    Json j;
    j.kind = Bool;
    j.b = v;
    return j;
}

Json Json::make_array() {
    Json j;
    j.kind = Array;
    return j;
}

Json Json::make_object() {
    Json j;
    j.kind = Object;
    return j;
}

Json& Json::set(const std::string& key, Json v) {
    kind = Object;
    for (auto& m : members) {
        if (m.first == key) {
            m.second = std::move(v);
            return m.second;
        }
    }
    members.emplace_back(key, std::move(v));
    return members.back().second;
}

namespace {

void serialize(const Json& v, int indent, int level, std::string& out) {
    auto newline = [&](int lvl) {
        if (indent <= 0) return;
        out += '\n';
        out.append(static_cast<size_t>(indent * lvl), ' ');
    };
    switch (v.kind) {
    case Json::Null: out += "null"; break;
    case Json::Bool: out += v.b ? "true" : "false"; break;
    case Json::Number: {
        char tmp[32];
        if (v.n == std::floor(v.n) && std::fabs(v.n) < 9007199254740992.0)
            std::snprintf(tmp, sizeof(tmp), "%.0f", v.n);
        else if (std::isfinite(v.n))
            std::snprintf(tmp, sizeof(tmp), "%.17g", v.n);
        else
            std::snprintf(tmp, sizeof(tmp), "null");
        out += tmp;
        break;
    }
    case Json::String: json_escape(out, v.s); break;
    case Json::Array:
        out += '[';
        for (size_t i = 0; i < v.items.size(); ++i) {
            if (i) out += ',';
            newline(level + 1);
            serialize(v.items[i], indent, level + 1, out);
        }
        if (!v.items.empty()) newline(level);
        out += ']';
        break;
    case Json::Object:
        out += '{';
        for (size_t i = 0; i < v.members.size(); ++i) {
            if (i) out += ',';
            newline(level + 1);
            json_escape(out, v.members[i].first);
            out += indent > 0 ? ": " : ":";
            serialize(v.members[i].second, indent, level + 1, out);
        }
        if (!v.members.empty()) newline(level);
        out += '}';
        break;
    }
}

struct Parser {
    const std::string& t;
    size_t i = 0;
    int depth = 0;

    void ws() {
        while (i < t.size() && (t[i] == ' ' || t[i] == '\t' || t[i] == '\n' || t[i] == '\r')) ++i;
    }

    bool lit(const char* word) {
        size_t n = 0;
        while (word[n]) ++n;
        if (t.compare(i, n, word) != 0) return false;
        i += n;
        return true;
    }

    bool hex4(unsigned& v) {
        if (i + 4 > t.size()) return false;
        v = 0;
        for (int k = 0; k < 4; ++k) {
            char c = t[i++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else return false;
        }
        return true;
    }

    bool string(std::string& out) {
        if (i >= t.size() || t[i] != '"') return false;
        ++i;
        while (i < t.size()) {
            char c = t[i++];
            if (c == '"') return true;
            if (c != '\\') { out += c; continue; }
            if (i >= t.size()) return false;
            char e = t[i++];
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                unsigned u;
                if (!hex4(u)) return false;
                char32_t cp = u;
                if (u >= 0xD800 && u <= 0xDBFF && i + 6 <= t.size() && t[i] == '\\' && t[i + 1] == 'u') {
                    size_t save = i;
                    i += 2;
                    unsigned lo;
                    if (hex4(lo) && lo >= 0xDC00 && lo <= 0xDFFF)
                        cp = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                    else
                        i = save;
                }
                append_utf8(out, cp);
                break;
            }
            default: return false;
            }
        }
        return false;
    }

    bool value(Json& v) {
        ws();
        if (i >= t.size() || ++depth > 200) return false;
        bool ok = value_inner(v);
        --depth;
        return ok;
    }

    bool value_inner(Json& v) {
        char c = t[i];
        if (c == '"') {
            v.kind = Json::String;
            return string(v.s);
        }
        if (c == '{') {
            v.kind = Json::Object;
            ++i;
            ws();
            if (i < t.size() && t[i] == '}') { ++i; return true; }
            for (;;) {
                std::string k;
                ws();
                if (!string(k)) return false;
                ws();
                if (i >= t.size() || t[i++] != ':') return false;
                Json m;
                if (!value(m)) return false;
                v.members.emplace_back(std::move(k), std::move(m));
                ws();
                if (i >= t.size()) return false;
                if (t[i] == ',') { ++i; continue; }
                if (t[i] == '}') { ++i; return true; }
                return false;
            }
        }
        if (c == '[') {
            v.kind = Json::Array;
            ++i;
            ws();
            if (i < t.size() && t[i] == ']') { ++i; return true; }
            for (;;) {
                Json item;
                if (!value(item)) return false;
                v.items.push_back(std::move(item));
                ws();
                if (i >= t.size()) return false;
                if (t[i] == ',') { ++i; continue; }
                if (t[i] == ']') { ++i; return true; }
                return false;
            }
        }
        if (lit("true")) { v.kind = Json::Bool; v.b = true; return true; }
        if (lit("false")) { v.kind = Json::Bool; v.b = false; return true; }
        if (lit("null")) { v.kind = Json::Null; return true; }
        const char* start = t.c_str() + i;
        char* end = nullptr;
        v.n = std::strtod(start, &end);
        if (end == start) return false;
        v.kind = Json::Number;
        i += static_cast<size_t>(end - start);
        return true;
    }
};

} // namespace

bool json_parse(const std::string& text, Json& out) {
    Parser p{text};
    out = Json();
    if (!p.value(out)) return false;
    p.ws();
    return p.i == text.size();
}

std::string json_serialize(const Json& v, int indent) {
    std::string out;
    serialize(v, indent, 0, out);
    return out;
}

} // namespace vnhook
