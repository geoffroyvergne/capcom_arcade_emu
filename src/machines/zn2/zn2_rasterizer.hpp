#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace emu::zn2 {

// Drawing unit of the GPU, and its video memory: 1024 x 1024 pixels of 16 bits, which hold the
// pictures on display, the textures and their palettes. A pixel has 5 bits of red (lowest),
// green and blue, then a mask bit.
//
// It follows the algorithm of the chip, so that every pixel is the same as on the board.
// Coordinates wrap around at the edges of the memory.
class Rasterizer {
public:
    static constexpr uint32_t kWidth = 1024;
    static constexpr uint32_t kHeight = 1024;

    struct Color {
        uint8_t r = 0;
        uint8_t g = 0;
        uint8_t b = 0;
    };

    struct Vertex {
        int32_t x = 0;
        int32_t y = 0;
        Color color;
        uint8_t u = 0; // position in the texture page
        uint8_t v = 0;
    };

    enum class Depth : uint8_t { Palette16, Palette256, Direct };

    enum class Blend : uint8_t { Average, Add, Subtract, AddQuarter };

    // Settings that stay from one drawing to the next.
    struct Environment {
        // Pixels outside are not drawn. Both corners are inside.
        int32_t left = 0;
        int32_t top = 0;
        int32_t right = 0;
        int32_t bottom = 0;

        uint32_t pageX = 0;
        uint32_t pageY = 0;
        Depth depth = Depth::Palette16;
        // Texture coordinates become (u & ~mask) | offset.
        uint8_t windowMaskU = 0;
        uint8_t windowMaskV = 0;
        uint8_t windowOffsetU = 0;
        uint8_t windowOffsetV = 0;

        Blend blend = Blend::Average;
        bool isDithered = false;
        bool setsMask = false;   // in every pixel drawn
        bool checksMask = false; // leaves the pixels that have it

        // In interlaced modes, the lines on display can be left alone.
        bool skipsLines = false;
        uint32_t skippedParity = 0;
    };

    struct Style {
        bool isTextured = false;
        bool isRaw = false; // the texture is not multiplied by the color
        bool isShaded = false;
        bool isTransparent = false;
        uint16_t palette = 0; // position: X / 16 in bits 0-5, then Y
    };

    Rasterizer();

    void reset(); // also clears the memory

    Environment& environment() { return env_; }
    const Environment& environment() const { return env_; }

    void drawTriangle(const std::array<Vertex, 3>& vertices, const Style& style);
    void drawLine(Vertex from, Vertex to, const Style& style);
    // From the top left corner. The texture can be read backwards.
    void drawRectangle(const Vertex& corner, int32_t width, int32_t height, const Style& style,
                       bool flipsU, bool flipsV);

    // Ignores the environment, except for the lines to skip.
    void fill(uint32_t x, uint32_t y, uint32_t width, uint32_t height, Color color);
    void copy(uint32_t fromX, uint32_t fromY, uint32_t toX, uint32_t toY, uint32_t width,
              uint32_t height);
    // With the mask settings.
    void store(uint32_t x, uint32_t y, uint16_t pixel);

    uint16_t pixel(uint32_t x, uint32_t y) const {
        return memory_[(y % kHeight) * kWidth + x % kWidth];
    }
    std::span<const uint16_t> memory() const { return memory_; }

    void forgetPalette() { paletteSize_ = 0; }

private:
    // Color and texture position, in fixed point with 24 fraction bits.
    struct Gradient {
        uint32_t r = 0;
        uint32_t g = 0;
        uint32_t b = 0;
        uint32_t u = 0;
        uint32_t v = 0;

        void add(const Gradient& step, int32_t count);
    };

    struct Slopes {
        Gradient perX;
        Gradient perY;
    };

    uint16_t& at(uint32_t x, uint32_t y) {
        return memory_[(y % kHeight) * kWidth + x % kWidth];
    }
    bool isSkipped(int32_t y) const {
        return env_.skipsLines && (static_cast<uint32_t>(y) & 1) == env_.skippedParity;
    }

    static bool findSlopes(const std::array<Vertex, 3>& vertices, Slopes& slopes);
    template <bool IsTextured, bool IsShaded>
    void drawSpan(int32_t y, int32_t start, int32_t end, Gradient value, const Slopes& slopes,
                  const Style& style, bool isDithered);

    void loadPalette(uint16_t position);
    uint16_t texel(uint32_t u, uint32_t v) const;
    void plot(uint16_t& target, uint16_t color, bool isTransparent, bool keepsMask);

    std::vector<uint16_t> memory_;
    Environment env_;

    // The chip only reads a palette again when its position changes or when it needs more
    // colors.
    std::array<uint16_t, 256> palette_{};
    uint16_t palettePosition_ = 0;
    uint32_t paletteSize_ = 0; // 0: none
};

} // namespace emu::zn2
