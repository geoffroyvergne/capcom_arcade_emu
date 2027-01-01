#pragma once

#include "common/input_state.hpp"

#include <cstdint>
#include <span>
#include <string_view>

namespace emu {

struct VideoSpec {
    uint32_t width = 0;
    uint32_t height = 0;
    double refreshHz = 60.0; // e.g. 59.63 for CPS-1 / CPS-2
    uint32_t rotation = 0;   // of the monitor, in degrees clockwise: 0, 90, 180 or 270
    bool prefersOpenGl = false; // to show the picture, if the system has it
};

// Packs a pixel as RGBA8888: 0xRRGGBBAA in a host-order uint32_t.
constexpr uint32_t packRgba8888(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 0xFF) {
    return (uint32_t{r} << 24) | (uint32_t{g} << 16) | (uint32_t{b} << 8) | uint32_t{a};
}

// A complete arcade board. All mutable state lives in the instance, and the same
// inputs from the same state must always give the same output.
class IMachine {
public:
    virtual ~IMachine() = default;

    virtual std::string_view name() const = 0;

    // Both are constant for the lifetime of the machine.
    virtual VideoSpec videoSpec() const = 0;
    virtual uint32_t audioSampleRate() const = 0;

    virtual void reset() = 0;

    // Emulates exactly one video frame. Must not allocate.
    virtual void runFrame(const InputState& input) = 0;

    // Output of the last runFrame(), valid until the next runFrame() or reset().
    // framebuffer(): width * height RGBA8888 pixels, row-major, no padding.
    // audioSamples(): interleaved stereo (L, R, ...). The length may vary by frame.
    virtual std::span<const uint32_t> framebuffer() const = 0;
    virtual std::span<const int16_t> audioSamples() const = 0;

protected:
    IMachine() = default;
    IMachine(const IMachine&) = default;
    IMachine& operator=(const IMachine&) = default;
};

} // namespace emu
