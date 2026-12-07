#include <cstring>

#include "check.h"

// Optional argument: run only the tests whose name contains it.
int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const char* filter = argc > 1 ? argv[1] : nullptr;
    for (const auto& c : vnhook_test::cases()) {
        if (filter && !std::strstr(c.name, filter)) continue;
        int before = vnhook_test::failures();
        std::printf("...  %s\r", c.name);
        c.fn();
        std::printf("%s %s\n", vnhook_test::failures() == before ? "ok  " : "FAIL", c.name);
    }
    std::printf("%d failure(s)\n", vnhook_test::failures());
    return vnhook_test::failures() == 0 ? 0 : 1;
}
