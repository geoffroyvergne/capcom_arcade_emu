#include "frontend/frame_pacer.hpp"

#include <stdexcept>
#include <thread>

namespace emu::frontend {
namespace {

constexpr std::chrono::milliseconds kLateness{3}; // less is caught up unnoticed
constexpr int kMaxLateFrames = 4;
// The OS may wake us late, so sleep short of the deadline and yield for the rest.
constexpr std::chrono::microseconds kSleepMargin{1500};

FramePacer::Clock::duration periodFor(double refreshHz) {
    if (!(refreshHz >= 1.0 && refreshHz <= 1000.0)) { // also rejects NaN
        throw std::invalid_argument("Refresh rate out of range");
    }
    return std::chrono::duration_cast<FramePacer::Clock::duration>(
        std::chrono::duration<double>(1.0 / refreshHz));
}

} // namespace

FramePacer::FramePacer(double refreshHz, Clock::time_point start)
    : period_(periodFor(refreshHz)), step_(period_), deadline_(start) {}

void FramePacer::setSpeed(double speed) {
    step_ = std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(period_) / speed);
}

FramePacer::Clock::time_point FramePacer::advance(Clock::time_point now) {
    deadline_ += step_;
    isLate_ = now - deadline_ > kLateness;
    if (now - deadline_ > period_ * kMaxLateFrames) {
        deadline_ = now;
    }
    return deadline_;
}

bool FramePacer::shouldDisplay() {
    if (isLate_ && skipped_ < kMaxSkipped) {
        ++skipped_;
        return false;
    }
    skipped_ = 0;
    return true;
}

void FramePacer::waitForNextFrame() {
    const Clock::time_point deadline = advance(Clock::now());
    std::this_thread::sleep_until(deadline - kSleepMargin);
    while (Clock::now() < deadline) {
        std::this_thread::yield();
    }
}

} // namespace emu::frontend
