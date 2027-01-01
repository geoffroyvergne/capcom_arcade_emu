#include "machines/test_pattern/test_pattern_machine.hpp"

#include <algorithm>

namespace emu {
namespace {

constexpr uint32_t kCursorSize = 8;
constexpr uint32_t kCursorSpeed = 2;
constexpr uint32_t kLampSize = 8;
constexpr uint32_t kLampPitch = 12;
constexpr uint32_t kButtonsPerPlayer = 12;

constexpr uint32_t kWhite = packRgba8888(255, 255, 255);
constexpr uint32_t kLampOn = packRgba8888(255, 64, 64);
constexpr uint32_t kLampOff = packRgba8888(32, 32, 32);

constexpr std::array<uint32_t, 8> kBars{
    packRgba8888(192, 192, 192), packRgba8888(192, 192, 0), packRgba8888(0, 192, 192),
    packRgba8888(0, 192, 0),     packRgba8888(192, 0, 192), packRgba8888(192, 0, 0),
    packRgba8888(0, 0, 192),     packRgba8888(0, 0, 0),
};

constexpr uint32_t kToneHz = 440;
constexpr int16_t kToneAmplitude = 3000;

} // namespace

TestPatternMachine::TestPatternMachine() { reset(); }

void TestPatternMachine::reset() {
    frameCount_ = 0;
    cursorX_ = (kWidth - kCursorSize) / 2;
    cursorY_ = (kHeight - kCursorSize) / 2;
    tonePhase_ = 0;
    framebuffer_.fill(packRgba8888(0, 0, 0));
    audio_.fill(0);
}

void TestPatternMachine::runFrame(const InputState& input) {
    const PlayerInput& player = input.players[0];
    if (player.isPressed(PlayerButton::Left)) {
        cursorX_ -= std::min(cursorX_, kCursorSpeed);
    }
    if (player.isPressed(PlayerButton::Right)) {
        cursorX_ = std::min(cursorX_ + kCursorSpeed, kWidth - kCursorSize);
    }
    if (player.isPressed(PlayerButton::Up)) {
        cursorY_ -= std::min(cursorY_, kCursorSpeed);
    }
    if (player.isPressed(PlayerButton::Down)) {
        cursorY_ = std::min(cursorY_ + kCursorSpeed, kHeight - kCursorSize);
    }

    renderVideo(input);
    renderAudio(player);
    ++frameCount_;
}

void TestPatternMachine::renderVideo(const InputState& input) {
    constexpr uint32_t kBarWidth = kWidth / kBars.size();
    const uint32_t scroll = frameCount_ % kWidth;
    for (uint32_t y = 0; y < kHeight; ++y) {
        for (uint32_t x = 0; x < kWidth; ++x) {
            const uint32_t bar = ((x + scroll) % kWidth) / kBarWidth;
            framebuffer_[std::size_t{y} * kWidth + x] = kBars[bar];
        }
    }

    // One row of lamps per player, in PlayerButton bit order.
    for (uint32_t p = 0; p < kMaxPlayers; ++p) {
        for (uint32_t bit = 0; bit < kButtonsPerPlayer; ++bit) {
            const bool on = ((input.players[p].buttons >> bit) & 1U) != 0;
            fillRect(8 + bit * kLampPitch, 8 + p * kLampPitch, kLampSize, kLampSize,
                     on ? kLampOn : kLampOff);
        }
    }
    const uint32_t systemRow = 8 + static_cast<uint32_t>(kMaxPlayers) * kLampPitch;
    fillRect(8, systemRow, kLampSize, kLampSize, input.service ? kLampOn : kLampOff);
    fillRect(8 + kLampPitch, systemRow, kLampSize, kLampSize, input.test ? kLampOn : kLampOff);

    fillRect(cursorX_, cursorY_, kCursorSize, kCursorSize, kWhite);
}

void TestPatternMachine::renderAudio(const PlayerInput& player) {
    const bool playing =
        player.isPressed(PlayerButton::Button1) || player.isPressed(PlayerButton::Button2) ||
        player.isPressed(PlayerButton::Button3) || player.isPressed(PlayerButton::Button4) ||
        player.isPressed(PlayerButton::Button5) || player.isPressed(PlayerButton::Button6);
    if (!playing) {
        tonePhase_ = 0;
        audio_.fill(0);
        return;
    }
    for (std::size_t i = 0; i < audio_.size(); i += 2) {
        const int16_t sample = tonePhase_ < kSampleRate / 2
                                   ? kToneAmplitude
                                   : static_cast<int16_t>(-kToneAmplitude);
        audio_[i] = sample;
        audio_[i + 1] = sample;
        tonePhase_ = (tonePhase_ + kToneHz) % kSampleRate;
    }
}

void TestPatternMachine::fillRect(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                                  uint32_t color) {
    for (uint32_t row = y; row < y + height; ++row) {
        std::fill_n(framebuffer_.begin() + static_cast<std::ptrdiff_t>(row * kWidth + x), width,
                    color);
    }
}

} // namespace emu
