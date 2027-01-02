#include "frontend/audio_output.hpp"

#include <gtest/gtest.h>

#include <algorithm>

namespace emu::frontend {
namespace {

constexpr std::size_t kTarget = 1323;

TEST(AudioOutput, SpeedKeepsTheBufferAtItsTarget) {
    EXPECT_DOUBLE_EQ(AudioOutput::speedFor(kTarget, kTarget), 1.0);
    EXPECT_DOUBLE_EQ(AudioOutput::speedFor(0, kTarget), 1.01);
    EXPECT_DOUBLE_EQ(AudioOutput::speedFor(kTarget * 2, kTarget), 0.99);
    EXPECT_DOUBLE_EQ(AudioOutput::speedFor(kTarget * 5, kTarget), 0.99);
}

// An interlaced ZN-2 picture gives 0.19% fewer samples than the sound device plays.
TEST(AudioOutput, BufferSettlesWhenTheMachineGivesTooFewSamples) {
    constexpr double kRate = 44100;
    constexpr double kFrameSeconds = 1 / 59.82;
    double waiting = kTarget;
    double lowest = waiting;
    for (int frame = 0; frame < 60 * 600; ++frame) {
        const double speed = AudioOutput::speedFor(static_cast<std::size_t>(waiting), kTarget);
        waiting += kRate * kFrameSeconds * (0.9981 - 1 / speed);
        lowest = std::min(lowest, waiting);
    }
    EXPECT_GT(lowest, kTarget * 0.75);
}

TEST(SoundReserve, GrowsOnlyWhenGapsComeBack) {
    SoundReserve reserve(45, 15, 70, 1000);
    reserve.gapStarted();
    EXPECT_EQ(reserve.target(), 45U);
    reserve.played(5000);
    reserve.gapStarted();
    EXPECT_EQ(reserve.target(), 45U);
    reserve.played(500);
    reserve.gapStarted();
    EXPECT_EQ(reserve.target(), 60U);
    reserve.gapStarted();
    EXPECT_EQ(reserve.target(), 70U);
}

} // namespace
} // namespace emu::frontend
