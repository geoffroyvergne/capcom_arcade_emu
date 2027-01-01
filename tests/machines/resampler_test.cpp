#include "machines/cps1/resampler.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numbers>
#include <stdexcept>

namespace emu::cps1 {
namespace {

constexpr uint32_t kInput = 55930;
constexpr uint32_t kOutput = 44100;

// Largest output for a sine of amplitude 10000, over one second.
int32_t peakFor(double hertz, uint32_t input = kInput) {
    Resampler resampler(input, kOutput);
    int32_t peak = 0;
    for (uint32_t i = 0; i < input; ++i) {
        const double angle = 2 * std::numbers::pi * hertz * i / input;
        resampler.push(static_cast<int32_t>(std::lround(10000 * std::sin(angle))),
                       [&](int32_t sample) {
                           if (i > 100) {
                               peak = std::max(peak, std::abs(sample));
                           }
                       });
    }
    return peak;
}

TEST(Resampler, GivesExactNumberOfSamples) {
    Resampler resampler(kInput, kOutput);
    uint32_t count = 0;
    for (uint32_t i = 0; i < kInput * 3; ++i) {
        resampler.push(0, [&](int32_t) { ++count; });
    }
    EXPECT_EQ(count, kOutput * 3);
}

TEST(Resampler, KeepsConstantLevel) {
    Resampler resampler(kInput, kOutput);
    for (uint32_t i = 0; i < 1000; ++i) {
        resampler.push(-12345, [&](int32_t sample) {
            if (i > 50) {
                EXPECT_EQ(sample, -12345);
            }
        });
    }
}

TEST(Resampler, KeepsAudibleBandAndRemovesTheRest) {
    for (const double hertz : {100.0, 1000.0, 10000.0, 15000.0}) {
        EXPECT_NEAR(peakFor(hertz), 10000, 200) << hertz;
    }
    EXPECT_LT(peakFor(26500), 100); // would fold back to 17.6 kHz
}

TEST(Resampler, RaisesRate) {
    constexpr uint32_t kLowInput = 24038;
    Resampler resampler(kLowInput, kOutput);
    uint32_t count = 0;
    double largestError = 0;
    for (uint32_t i = 0; i < kLowInput; ++i) {
        const double angle = 2 * std::numbers::pi * 5000 * i / kLowInput;
        resampler.push(static_cast<int32_t>(std::lround(10000 * std::sin(angle))),
                       [&](int32_t sample) {
                           ++count;
                           // The filter delays the signal by half of its 48 taps.
                           const double time =
                               static_cast<double>(count) / kOutput - 24.0 / kLowInput;
                           const double expected =
                               10000 * std::sin(2 * std::numbers::pi * 5000 * time);
                           if (i > 100) {
                               largestError = std::max(largestError, std::abs(sample - expected));
                           }
                       });
    }
    EXPECT_EQ(count, kOutput);
    EXPECT_LT(largestError, 100); // an image of the signal, or a wrong time, would add to it
    EXPECT_NEAR(peakFor(10000, kLowInput), 10000, 300);
}

TEST(Resampler, RejectsZeroRates) {
    EXPECT_THROW(Resampler(0, 100), std::invalid_argument);
    EXPECT_THROW(Resampler(100, 0), std::invalid_argument);
}

} // namespace
} // namespace emu::cps1
