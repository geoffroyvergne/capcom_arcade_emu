#include "machines/zn2/zn2_timers.hpp"

#include <algorithm>
#include <utility>

namespace emu::zn2 {
namespace {

// Bits of the mode register.
constexpr uint32_t kFollowBlank = 1U << 0;
constexpr uint32_t kStopsAtTarget = 1U << 3; // starts again from 0
constexpr uint32_t kInterruptAtTarget = 1U << 4;
constexpr uint32_t kInterruptAtEnd = 1U << 5;
constexpr uint32_t kRepeats = 1U << 6;
constexpr uint32_t kToggles = 1U << 7;
constexpr uint32_t kOtherClock = 1U << 8;  // timers 0 and 1
constexpr uint32_t kSlowClock = 1U << 9;   // timer 2
constexpr uint32_t kNoRequest = 1U << 10;  // active low
constexpr uint32_t kReachedTarget = 1U << 11;
constexpr uint32_t kReachedEnd = 1U << 12;
constexpr uint32_t kWritable = 0x3FF;

constexpr uint32_t kCounterRange = 0x10000;

uint32_t blankMode(uint32_t mode) { return (mode >> 1) & 3; }

} // namespace

void Timers::reset() {
    timers_ = {};
    for (Timer& timer : timers_) {
        timer.mode = kNoRequest;
    }
    dotProgress_ = 0;
    eighths_ = 0;
    interrupts_ = 0;
}

uint32_t Timers::read(uint32_t offset) {
    const std::size_t index = offset / 16;
    if (index >= kCount) {
        return 0;
    }
    Timer& timer = timers_[index];
    switch (offset / 4 % 4) {
    case 0: return timer.counter;
    case 1: {
        const uint32_t mode = timer.mode;
        timer.mode &= ~(kReachedTarget | kReachedEnd);
        return mode;
    }
    case 2: return timer.target;
    default: return 0;
    }
}

void Timers::write(uint32_t offset, uint32_t value) {
    const std::size_t index = offset / 16;
    if (index >= kCount) {
        return;
    }
    Timer& timer = timers_[index];
    switch (offset / 4 % 4) {
    case 0: timer.counter = value & 0xFFFF; break;
    case 1:
        timer.mode = (timer.mode & (kReachedTarget | kReachedEnd)) | (value & kWritable) |
                     kNoRequest;
        timer.counter = 0;
        timer.isWaiting = (value & kFollowBlank) != 0 && blankMode(value) == 3;
        timer.hasFired = false;
        break;
    case 2: timer.target = value & 0xFFFF; break;
    default: break;
    }
}

bool Timers::countsSystemClocks(std::size_t index) const {
    return index == 2 || (timers_[index].mode & kOtherClock) == 0;
}

bool Timers::isRunning(std::size_t index) const {
    const Timer& timer = timers_[index];
    if ((timer.mode & kFollowBlank) == 0) {
        return true;
    }
    const uint32_t mode = blankMode(timer.mode);
    if (index == 2) {
        return mode == 1 || mode == 2;
    }
    switch (mode) {
    case 0: return !timer.isBlank;
    case 1: return true;
    case 2: return timer.isBlank;
    default: return !timer.isWaiting;
    }
}

void Timers::setBlank(std::size_t index, bool isBlank) {
    Timer& timer = timers_[index];
    const bool starts = isBlank && !timer.isBlank;
    timer.isBlank = isBlank;
    if (!starts || (timer.mode & kFollowBlank) == 0) {
        return;
    }
    const uint32_t mode = blankMode(timer.mode);
    if (mode == 1 || mode == 2) {
        timer.counter = 0;
    }
    timer.isWaiting = false;
}

void Timers::setHorizontalBlank(bool isBlank) {
    if (isBlank && !timers_[0].isBlank && !countsSystemClocks(1) && isRunning(1)) {
        count(1, 1);
    }
    setBlank(0, isBlank);
}

void Timers::run(uint32_t clocks) {
    for (std::size_t index = 0; index < 2; ++index) {
        if (countsSystemClocks(index) && isRunning(index)) {
            count(index, clocks);
        }
    }
    if (!countsSystemClocks(0)) {
        const uint64_t period = uint64_t{clockHz_} * dotClocks_;
        dotProgress_ += uint64_t{clocks} * videoClockHz_;
        const auto dots = static_cast<uint32_t>(dotProgress_ / period);
        dotProgress_ %= period;
        if (isRunning(0)) {
            count(0, dots);
        }
    }
    uint32_t ticks = clocks;
    if ((timers_[2].mode & kSlowClock) != 0) {
        eighths_ += clocks;
        ticks = eighths_ / 8;
        eighths_ %= 8;
    }
    if (isRunning(2)) {
        count(2, ticks);
    }
}

void Timers::count(std::size_t index, uint32_t ticks) {
    Timer& timer = timers_[index];
    while (ticks > 0) {
        // One step to the target, or to the end of the range.
        const bool isBelowTarget = timer.counter < timer.target;
        const uint32_t goal = isBelowTarget ? timer.target : kCounterRange;
        const uint32_t step = std::min(ticks, goal - timer.counter);
        timer.counter += step;
        ticks -= step;
        if (timer.counter < goal) {
            return;
        }
        if (isBelowTarget) {
            timer.mode |= kReachedTarget;
            if ((timer.mode & kInterruptAtTarget) != 0) {
                fire(index);
            }
            if ((timer.mode & kStopsAtTarget) != 0) {
                timer.counter = 0;
            }
        } else {
            timer.counter = 0;
            timer.mode |= kReachedEnd;
            if ((timer.mode & kInterruptAtEnd) != 0) {
                fire(index);
            }
        }
    }
}

void Timers::fire(std::size_t index) {
    Timer& timer = timers_[index];
    if (timer.hasFired && (timer.mode & kRepeats) == 0) {
        return;
    }
    timer.hasFired = true;
    if ((timer.mode & kToggles) != 0) {
        timer.mode ^= kNoRequest;
        if ((timer.mode & kNoRequest) != 0) {
            return;
        }
    }
    interrupts_ |= 1U << index;
}

uint32_t Timers::clocksToInterrupt() const {
    uint32_t least = kNever;
    for (std::size_t index = 0; index < kCount; ++index) {
        const Timer& timer = timers_[index];
        const bool canFire = (timer.mode & (kInterruptAtTarget | kInterruptAtEnd)) != 0 &&
                             (!timer.hasFired || (timer.mode & kRepeats) != 0);
        if (!canFire || !isRunning(index) || (index == 1 && !countsSystemClocks(1))) {
            continue; // lines are counted by setHorizontalBlank()
        }
        const uint32_t goal = timer.counter < timer.target ? timer.target : kCounterRange;
        // A pixel or 8 clocks last more than one clock: this is early, but never late.
        least = std::min(least, goal - timer.counter);
    }
    return least;
}

uint32_t Timers::takeInterrupts() { return std::exchange(interrupts_, 0); }

} // namespace emu::zn2
