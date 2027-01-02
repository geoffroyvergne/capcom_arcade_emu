#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>

namespace emu::frontend {

// Remembers the frames that took too long, and which step delayed them, to explain slowdowns
// that happen at random.
class SlowdownReport {
public:
    using Duration = std::chrono::steady_clock::duration;

    enum Step : std::size_t { Events, Game, Display, Wait, StepCount };
    using Steps = std::array<Duration, StepCount>;

    explicit SlowdownReport(Duration period) : period_(period) {}

    void add(const Steps& steps);
    void addSkippedPicture() { ++skippedPictures_; }

    // Empty if there is nothing to report. `missingSound` is in milliseconds.
    std::string text(uint64_t missingSound) const;

private:
    Duration period_;
    uint64_t frames_ = 0;
    uint64_t slowFrames_ = 0;
    uint64_t skippedPictures_ = 0;
    std::array<uint64_t, StepCount> causes_{};
    Duration longest_{};
    uint64_t longestFrame_ = 0;
};

} // namespace emu::frontend
