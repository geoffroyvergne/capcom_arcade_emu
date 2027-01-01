#pragma once

#include "common/imachine.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace emu {

// Not real hardware: exercises the frontend until a board exists. Draws scrolling
// colour bars, a cursor moved by player 1, and one lamp per control; any player 1
// action button plays a square wave.
class TestPatternMachine final : public IMachine {
public:
    static constexpr uint32_t kWidth = 384;
    static constexpr uint32_t kHeight = 224;
    static constexpr uint32_t kRefreshHz = 60;
    static constexpr uint32_t kSampleRate = 48000;

    TestPatternMachine();

    std::string_view name() const override { return "Test pattern"; }
    VideoSpec videoSpec() const override { return {kWidth, kHeight, kRefreshHz}; }
    uint32_t audioSampleRate() const override { return kSampleRate; }
    void reset() override;
    void runFrame(const InputState& input) override;
    std::span<const uint32_t> framebuffer() const override { return framebuffer_; }
    std::span<const int16_t> audioSamples() const override { return audio_; }

private:
    static constexpr std::size_t kSamplesPerFrame = kSampleRate / kRefreshHz;

    void renderVideo(const InputState& input);
    void renderAudio(const PlayerInput& player);
    void fillRect(uint32_t x, uint32_t y, uint32_t width, uint32_t height, uint32_t color);

    uint32_t frameCount_ = 0;
    uint32_t cursorX_ = 0;
    uint32_t cursorY_ = 0;
    uint32_t tonePhase_ = 0;
    std::array<uint32_t, std::size_t{kWidth} * kHeight> framebuffer_{};
    std::array<int16_t, kSamplesPerFrame * 2> audio_{};
};

} // namespace emu
