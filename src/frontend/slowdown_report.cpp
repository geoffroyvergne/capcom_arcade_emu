#include "frontend/slowdown_report.hpp"

#include <algorithm>
#include <numeric>

namespace emu::frontend {
namespace {

constexpr uint64_t kStartupFrames = 60; // opening the window and the gamepads takes time
constexpr std::array<const char*, SlowdownReport::StepCount> kNames{
    "window and gamepad events", "emulation", "display", "late wake-up by the system"};

} // namespace

void SlowdownReport::add(const Steps& steps) {
    if (++frames_ <= kStartupFrames) {
        return;
    }
    const Duration total = std::accumulate(steps.begin(), steps.end(), Duration{});
    if (total <= period_ * 3 / 2) {
        return;
    }
    ++slowFrames_;
    // Waiting is normal: only what exceeds the rest of the period is a delay.
    Steps delays = steps;
    const Duration work = total - steps[Wait];
    delays[Wait] = total - std::max(work, period_);
    const auto worst = std::ranges::max_element(delays) - delays.begin();
    ++causes_[static_cast<std::size_t>(worst)];
    if (total > longest_) {
        longest_ = total;
        longestFrame_ = frames_;
    }
}

std::string SlowdownReport::text(uint64_t missingSound) const {
    if (slowFrames_ == 0 && missingSound == 0 && skippedPictures_ <= kStartupFrames) {
        return {};
    }
    std::string result = "Slow frames: " + std::to_string(slowFrames_) + " of " +
                         std::to_string(frames_) + ". Sound missing: " +
                         std::to_string(missingSound) + " ms. Pictures skipped: " +
                         std::to_string(skippedPictures_) + ".";
    if (slowFrames_ > 0) {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(longest_).count();
        result += " Longest frame: " + std::to_string(ms) + " ms (frame " +
                  std::to_string(longestFrame_) + "). Causes:";
        for (std::size_t i = 0; i < causes_.size(); ++i) {
            if (causes_[i] > 0) {
                result += std::string(" ") + kNames[i] + " " + std::to_string(causes_[i]) + ";";
            }
        }
        result.back() = '.';
    }
    return result;
}

} // namespace emu::frontend
