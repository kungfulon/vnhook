#include <cstring>

#include "../src/common/json.h"
#include "../src/common/sigscan.h"
#include "../src/common/utf.h"
#include "check.h"

using namespace vnhook;

TEST(utf16_to_utf8_japanese_and_surrogates) {
    const char16_t in[] = u"「風子」\U0001F600";
    std::string out = utf16_to_utf8(in, sizeof(in) / sizeof(in[0]) - 1);
    CHECK(out == "\xE3\x80\x8C\xE9\xA2\xA8\xE5\xAD\x90\xE3\x80\x8D\xF0\x9F\x98\x80");
    CHECK(utf8_to_utf16(out) == std::u16string(in));
}

TEST(utf16_lone_surrogate_is_replaced) {
    const char16_t in[] = {u'a', 0xD800, u'b'};
    CHECK(utf16_to_utf8(in, 3) == "a\xEF\xBF\xBD" "b");
}

TEST(utf8_truncated_sequence_is_replaced) {
    CHECK(utf8_to_utf16("a\xE3\x80") == std::u16string(u"a��"));
}

TEST(json_roundtrip) {
    std::string text = "line \"one\"\n\t\\ \x01 \xE3\x80\x8C";
    std::string line = JsonObjectWriter().str("type", "text").num("seq", -5).str("text", text)
                           .raw("hooks", "[\"a\",{\"b\":[1,2]}]").boolean("ok", true).real("t", 0.25).line();
    CHECK(line.back() == '\n');
    Json doc;
    CHECK(json_parse(line, doc));
    CHECK(doc.get_string("type") == "text");
    CHECK(doc.get_number("seq") == -5);
    CHECK(doc.get_string("text") == text);
    CHECK(doc.get_bool("ok"));
    CHECK(doc.get_number("t") == 0.25);
    const Json* hooks = doc.get("hooks");
    CHECK(hooks && hooks->kind == Json::Array && hooks->items.size() == 2);
    if (hooks && hooks->items.size() == 2) {
        CHECK(hooks->items[0].s == "a");
        const Json* b = hooks->items[1].get("b");
        CHECK(b && b->items.size() == 2 && b->items[1].n == 2);
    }
    CHECK(doc.get("missing") == nullptr);
    CHECK(doc.get_string("seq", "x") == "x");  // wrong type falls back
}

TEST(json_unicode_escapes_and_errors) {
    Json doc;
    CHECK(json_parse("{\"t\":\"\\u98a8\\ud83d\\ude00\"}", doc));
    CHECK(doc.get_string("t") == "\xE9\xA2\xA8\xF0\x9F\x98\x80");
    CHECK(!json_parse("{\"t\":", doc));
    CHECK(!json_parse("{} trailing", doc));
    CHECK(json_parse(" [1, true, null, \"x\"] ", doc) && doc.kind == Json::Array && doc.items.size() == 4);
}

TEST(sigscan_wildcards) {
    const uint8_t data[] = {0x90, 0x8D, 0x4B, 0x10, 0xE8, 1, 2, 3, 4, 0x8D, 0x4B, 0x10, 0xE8, 0x8D, 0x4B, 0x10, 0xE8};
    Pattern p;
    CHECK(parse_pattern("8D 4B 10 E8 ?? ? ?? ?? 8D 4B 10 E8", p));
    CHECK(p.size() == 12);
    auto hits = find_pattern(data, sizeof(data), p);
    CHECK(hits.size() == 1 && hits[0] == 1);
    CHECK(!parse_pattern("?? 8D", p));
    CHECK(!parse_pattern("8G", p));
    CHECK(read_u32(data + 5) == 0x04030201);
}
