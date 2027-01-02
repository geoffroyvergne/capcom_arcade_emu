#include "frontend/slowdown_report.hpp"

#include <gtest/gtest.h>

namespace emu::frontend {
namespace {

using namespace std::chrono_literals;

// Events, game, display, wait.
constexpr SlowdownReport::Steps kNormal{0ms, 2ms, 1ms, 13ms};

SlowdownReport startedReport() {
    SlowdownReport report(16ms);
    report.add({400ms, 2ms, 1ms, 0ms}); // opening a gamepad at startup does not count
    for (int i = 1; i < 60; ++i) {
        report.add(kNormal);
    }
    return report;
}

TEST(SlowdownReport, IsEmptyWhenAllIsWell) {
    SlowdownReport report = startedReport();
    report.add(kNormal);
    EXPECT_EQ(report.text(0), "");
}

TEST(SlowdownReport, NamesTheCauses) {
    SlowdownReport report = startedReport();
    report.add({0ms, 40ms, 1ms, 0ms});
    report.add({0ms, 2ms, 90ms, 0ms});
    report.add({0ms, 2ms, 1ms, 30ms});
    EXPECT_EQ(report.text(7),
              "Slow frames: 3 of 63. Sound missing: 7 ms. Pictures skipped: 0. "
              "Longest frame: 92 ms (frame 62). "
              "Causes: emulation 1; display 1; late wake-up by the system 1.");
}

} // namespace
} // namespace emu::frontend
