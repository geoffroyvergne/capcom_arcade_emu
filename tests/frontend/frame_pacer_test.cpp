#include "frontend/frame_pacer.hpp"

#include <gtest/gtest.h>

#include <limits>
#include <stdexcept>

namespace emu::frontend {
namespace {

using namespace std::chrono_literals;
using Clock = FramePacer::Clock;

TEST(FramePacer, KeepsFractionalRateWithoutDrift) {
    const Clock::time_point start{};
    FramePacer pacer(59.63, start);
    Clock::time_point now = start;
    for (int i = 0; i < 5963; ++i) {
        now = pacer.advance(now) + 300us; // every wake-up is late
    }
    const std::chrono::duration<double> elapsed = now - start;
    EXPECT_NEAR(elapsed.count(), 100.0, 0.001);
}

TEST(FramePacer, ChangesSpeed) {
    const Clock::time_point start{};
    FramePacer pacer(50.0, start); // 20 ms
    pacer.setSpeed(1.25);
    EXPECT_EQ(pacer.advance(start), start + 16ms);
    pacer.setSpeed(1.0);
    EXPECT_EQ(pacer.advance(start), start + 36ms);
}

TEST(FramePacer, CatchesUpAfterShortDelay) {
    const Clock::time_point start{};
    FramePacer pacer(60.0, start);
    EXPECT_EQ(pacer.advance(start + pacer.period() * 3), start + pacer.period());
    EXPECT_EQ(pacer.advance(start + pacer.period() * 3), start + pacer.period() * 2);
}

TEST(FramePacer, RestartsAfterLongStall) {
    const Clock::time_point start{};
    FramePacer pacer(60.0, start);
    const Clock::time_point late = start + 10s;
    EXPECT_EQ(pacer.advance(late), late);
    EXPECT_EQ(pacer.advance(late), late + pacer.period());
}

TEST(FramePacer, RejectsInvalidRates) {
    EXPECT_THROW(FramePacer(0.0, {}), std::invalid_argument);
    EXPECT_THROW(FramePacer(-60.0, {}), std::invalid_argument);
    EXPECT_THROW(FramePacer(std::numeric_limits<double>::quiet_NaN(), {}), std::invalid_argument);
}

} // namespace
} // namespace emu::frontend
