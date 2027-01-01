#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace emu::cps1 {

// Converts a mono signal to another sample rate. A windowed-sinc low-pass filter removes what
// the lower of the two rates cannot carry, which would otherwise fold back as noise.
class Resampler {
public:
    // Rates are given as fractions of a common unit.
    Resampler(uint64_t inputRate, uint64_t outputRate);

    void reset();

    // Adds an input sample, and calls `output(int32_t)` for each output sample that is due.
    template <typename Output>
    void push(int32_t sample, Output&& output) {
        next_ = (next_ + 1) % kTaps;
        history_[next_] = sample;
        history_[next_ + kTaps] = sample;
        position_ += outputRate_;
        while (position_ >= inputRate_) {
            position_ -= inputRate_;
            output(filter());
        }
    }

private:
    static constexpr std::size_t kTaps = 48;
    static constexpr std::size_t kPhases = 512; // positions between two input samples
    static constexpr int32_t kUnity = 1 << 15;

    int32_t filter() const;

    uint64_t inputRate_;
    uint64_t outputRate_;
    std::vector<int32_t> coefficients_; // kPhases rows of kTaps, each with a sum of kUnity

    std::array<int32_t, kTaps * 2> history_{}; // written twice, to read it without wrapping
    std::size_t next_ = 0;
    uint64_t position_ = 0;
};

} // namespace emu::cps1
