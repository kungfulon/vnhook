// Minimal test harness: CHECK() records failures, TEST() registers a case.
#pragma once

#include <cstdio>
#include <functional>
#include <vector>

namespace vnhook_test {

struct Case {
    const char* name;
    std::function<void()> fn;
};

inline std::vector<Case>& cases() {
    static std::vector<Case> c;
    return c;
}

inline int& failures() {
    static int n = 0;
    return n;
}

struct Register {
    Register(const char* name, std::function<void()> fn) { cases().push_back({name, std::move(fn)}); }
};

} // namespace vnhook_test

#define VNHOOK_CAT2(a, b) a##b
#define VNHOOK_CAT(a, b) VNHOOK_CAT2(a, b)
#define TEST(name)                                                                   \
    static void name();                                                              \
    static vnhook_test::Register VNHOOK_CAT(reg_, name)(#name, name);                \
    static void name()

#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (!(cond)) {                                                               \
            std::printf("  FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++vnhook_test::failures();                                               \
        }                                                                            \
    } while (0)
