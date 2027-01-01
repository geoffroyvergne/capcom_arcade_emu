#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace emu::zn2 {

// The 3 timers of the CPU chip: 16-bit counters that can request an interrupt. They count
// system clocks, or else pixels (timer 0), lines (timer 1) or 8 system clocks (timer 2).
// Timers 0 and 1 can also follow the horizontal and the vertical blanking.
class Timers {
public:
    static constexpr std::size_t kCount = 3;
    static constexpr uint32_t kNever = ~0U;

    // `clockHz` is the system clock, and `videoClockHz` the one that pixels are made of.
    Timers(uint32_t clockHz, uint32_t videoClockHz)
        : clockHz_(clockHz), videoClockHz_(videoClockHz) {}

    void reset();

    // `offset` is relative to $1F801100: 16 bytes per timer.
    uint32_t read(uint32_t offset);
    void write(uint32_t offset, uint32_t value);

    void setDotClocks(uint32_t videoClocks) { dotClocks_ = videoClocks; }
    void setHorizontalBlank(bool isBlank);
    void setVerticalBlank(bool isBlank) { setBlank(1, isBlank); }

    void run(uint32_t clocks);
    // Clocks before the next interrupt at the earliest, or kNever.
    uint32_t clocksToInterrupt() const;

    // Interrupts requested since the last call, one bit per timer.
    uint32_t takeInterrupts();

private:
    struct Timer {
        uint32_t counter = 0;
        uint32_t mode = 0;
        uint32_t target = 0;
        bool isBlank = false;
        bool isWaiting = false; // for the first blanking
        bool hasFired = false;
    };

    bool countsSystemClocks(std::size_t index) const;
    bool isRunning(std::size_t index) const;
    void setBlank(std::size_t index, bool isBlank);
    void count(std::size_t index, uint32_t ticks);
    void fire(std::size_t index);

    uint32_t clockHz_;
    uint32_t videoClockHz_;
    std::array<Timer, kCount> timers_{};
    uint32_t dotClocks_ = 8;
    uint64_t dotProgress_ = 0; // towards the next pixel
    uint32_t eighths_ = 0;
    uint32_t interrupts_ = 0;
};

} // namespace emu::zn2
