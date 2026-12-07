#include "frame_limit.h"

#include <cstdlib>
#include <string>

namespace vnhook {

FramePacer::FramePacer(int fps) {
    if (fps > 0) period_ = std::chrono::duration_cast<clock::duration>(std::chrono::nanoseconds(1000000000LL / fps));
}

FramePacer::clock::duration FramePacer::before_present(clock::time_point now) {
    if (!enabled()) return clock::duration::zero();
    if (!started_ || now > next_ + period_) {
        started_ = true;
        next_ = now;
    }
    const clock::duration wait = next_ > now ? next_ - now : clock::duration::zero();
    next_ += period_;
    return wait;
}

int parse_frame_limit(const std::string& value) {
    if (value.empty() || value == "off") return 0;
    const int fps = std::atoi(value.c_str());
    if (fps <= 0) return 0;
    return fps < 10 ? 10 : fps > 1000 ? 1000 : fps;
}

} // namespace vnhook
