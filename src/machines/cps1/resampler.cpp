#include "machines/cps1/resampler.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace emu::cps1 {

Resampler::Resampler(uint64_t inputRate, uint64_t outputRate)
    : inputRate_(inputRate), outputRate_(outputRate), coefficients_(kPhases * kTaps) {
    if (inputRate == 0 || outputRate == 0) {
        throw std::invalid_argument("Resampler rates cannot be zero");
    }
    using std::numbers::pi;
    const double bandwidth =
        std::min(1.0, static_cast<double>(outputRate) / static_cast<double>(inputRate));
    constexpr double kCenter = static_cast<double>(kTaps) / 2;
    for (std::size_t phase = 0; phase < kPhases; ++phase) {
        std::array<double, kTaps> row{};
        double sum = 0;
        for (std::size_t tap = 0; tap < kTaps; ++tap) {
            // Tap 0 is the newest sample; the output is `phase` before it.
            const double x = static_cast<double>(tap) - kCenter +
                             1 - (static_cast<double>(phase) + 0.5) / kPhases;
            const double angle = pi * x * bandwidth;
            const double sinc = std::abs(angle) < 1e-9 ? 1.0 : std::sin(angle) / angle;
            const double turn = 2 * pi * x / static_cast<double>(kTaps);
            const double blackman = 0.42 + 0.5 * std::cos(turn) + 0.08 * std::cos(2 * turn);
            row[tap] = sinc * blackman;
            sum += row[tap];
        }
        // Integers, so that the output is the same on every platform.
        int32_t* output = &coefficients_[phase * kTaps];
        int32_t total = 0;
        for (std::size_t tap = 0; tap < kTaps; ++tap) {
            output[tap] = static_cast<int32_t>(std::lround(row[tap] / sum * kUnity));
            total += output[tap];
        }
        output[kTaps / 2] += kUnity - total;
    }
}

void Resampler::reset() {
    history_.fill(0);
    next_ = 0;
    position_ = 0;
}

int32_t Resampler::filter() const {
    // The output is due position / outputRate input samples before the newest one.
    const std::size_t phase =
        std::min(static_cast<std::size_t>(position_ * kPhases / outputRate_), kPhases - 1);
    const int32_t* coefficients = &coefficients_[phase * kTaps];
    const int32_t* newest = &history_[next_ + kTaps];
    int64_t sum = 0;
    for (std::size_t tap = 0; tap < kTaps; ++tap) {
        sum += int64_t{coefficients[tap]} * *(newest - tap);
    }
    return static_cast<int32_t>(sum / kUnity);
}

} // namespace emu::cps1
