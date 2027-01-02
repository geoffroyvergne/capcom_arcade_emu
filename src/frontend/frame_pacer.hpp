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

    // False if the next picture should be skipped because the last frame ended late. A slow
    // screen, such as a TV at 30 Hz, then shows fewer pictures without slowing the game down.
    // At least one picture in kMaxSkipped + 1 is shown.
    bool shouldDisplay();
    static constexpr int kMaxSkipped = 3;

    // Blocks until the next frame is due.
    void waitForNextFrame();

    Clock::duration period() const { return period_; }

private:
    Clock::duration period_;
    Clock::duration step_; // the period at the current speed
    Clock::time_point deadline_;
    bool isLate_ = false;
    int skipped_ = 0;
};

} // namespace emu::frontend
