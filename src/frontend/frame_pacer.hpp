#pragma once

#include <chrono>

namespace emu::frontend {

// Spaces frames evenly at a fractional refresh rate, independently of the display.
// Deadlines advance by a fixed period, so sleep errors do not accumulate.
class FramePacer {
public:
    using Clock = std::chrono::steady_clock;

    // Throws std::invalid_argument unless refreshHz is a sensible positive rate.
    FramePacer(double refreshHz, Clock::time_point start);

    // Runs slightly faster (above 1) or slower than the refresh rate.
    void setSpeed(double speed);

    // Returns when the next frame is due. Short delays are caught up; after a long
    // stall (debugger, system sleep) the schedule restarts from now instead.
    Clock::time_point advance(Clock::time_point now);

    // Blocks until the next frame is due.
    void waitForNextFrame();

    Clock::duration period() const { return period_; }

private:
    Clock::duration period_;
    Clock::duration step_; // the period at the current speed
    Clock::time_point deadline_;
};

} // namespace emu::frontend
