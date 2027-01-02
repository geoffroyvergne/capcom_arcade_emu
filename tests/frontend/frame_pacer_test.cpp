#include "frontend/frame_pacer.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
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

// The time taken by 10 s of a 60 Hz game, whose pictures wait for one of the 3 buffers of a
// screen with another rate.
std::chrono::duration<double> playOnScreen(double screenHz, int& pictures) {
    const auto refresh = std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(1 / screenHz));
    const Clock::time_point start{};
    FramePacer pacer(60.0, start);
    Clock::time_point now = start;
    std::array<Clock::time_point, 3> freeAt{};
    Clock::time_point lastShown = start;
    for (int i = 0; i < 600; ++i) {
        now += 2ms; // emulation
        if (pacer.shouldDisplay()) {
            auto& buffer = freeAt[static_cast<std::size_t>(pictures++) % freeAt.size()];
            now = std::max(now, buffer);
            lastShown = std::max(lastShown + refresh, now);
            buffer = lastShown;
        }
        now = std::max(now, pacer.advance(now));
    }
    return now - start;
}

TEST(FramePacer, SlowScreenDoesNotSlowTheGame) {
    for (const double screenHz : {24.0, 30.0, 50.0}) {
        int pictures = 0;
        EXPECT_NEAR(playOnScreen(screenHz, pictures).count(), 10.0, 0.06) << screenHz;
        EXPECT_GT(pictures, screenHz * 10 * 0.8) << screenHz;
    }
}

TEST(FramePacer, FastScreenShowsEveryPicture) {
    int pictures = 0;
    playOnScreen(120.0, pictures);
    EXPECT_EQ(pictures, 600);
}

TEST(FramePacer, AlwaysShowsSomePictures) {
    const Clock::time_point start{};
    FramePacer pacer(60.0, start);
    Clock::time_point now = start;
    int pictures = 0;
    for (int i = 0; i < 40; ++i) {
        now += 50ms; // the computer is much too slow
        pacer.advance(now);
        pictures += pacer.shouldDisplay() ? 1 : 0;
    }
    EXPECT_GE(pictures, 10);
}

TEST(FramePacer, RejectsInvalidRates) {
    EXPECT_THROW(FramePacer(0.0, {}), std::invalid_argument);
    EXPECT_THROW(FramePacer(-60.0, {}), std::invalid_argument);
    EXPECT_THROW(FramePacer(std::numeric_limits<double>::quiet_NaN(), {}), std::invalid_argument);
}

} // namespace
} // namespace emu::frontend
