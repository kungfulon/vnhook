// Frame pacing for the optional frame limiter (vnhook.ini: frame_limit).
//
// SiglusEngine waits for vsync, so on a 120 Hz display (e.g. ProMotion Macs)
// it renders 120 frames a second of a mostly static screen. Under Wine and
// Rosetta that costs well over a core; pacing Present to 60 fps halves it.
#pragma once

#include <chrono>
#include <string>

namespace vnhook {

class FramePacer {
public:
    using clock = std::chrono::steady_clock;

    // 0 fps disables pacing.
    explicit FramePacer(int fps = 0);

    bool enabled() const { return period_.count() > 0; }

    // Called right before a frame is presented at `now`: how long to wait
    // first. Deadlines advance by one period per frame; after a stall longer
    // than a frame the schedule restarts instead of rushing to catch up.
    clock::duration before_present(clock::time_point now);

private:
    clock::duration period_{0};
    clock::time_point next_{};
    bool started_ = false;
};

// Waits `d`: sleeps most of it, then yields until the deadline, because a
// plain sleep can overshoot by a millisecond or more.
void wait_precisely(FramePacer::clock::duration d);

// Reads frame_limit from vnhook.ini ("", "0", "off": disabled). Clamped to 10-1000.
int parse_frame_limit(const std::string& value);

} // namespace vnhook
