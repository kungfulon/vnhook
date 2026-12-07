// Fallback for non-Windows builds without libcurl: https:// URLs fail with a
// message saying how to get support, plain http:// keeps working.
#include "https_backend.h"

namespace vnhook {

bool https_available() { return false; }

bool https_request(const HttpRequest&, int& status, const std::function<void(const char*, size_t)>&,
                   const std::function<bool()>&, std::string& err) {
    status = 0;
    err = "this build has no https support (libcurl was not found when it was built); "
          "install the libcurl development package and rebuild, or use a plain http:// server";
    return false;
}

} // namespace vnhook
