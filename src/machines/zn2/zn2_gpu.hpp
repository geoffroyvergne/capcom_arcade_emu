#pragma once

#include "machines/zn2/zn2_rasterizer.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace emu::zn2 {

// CXD8654Q, the second type of PlayStation GPU, with the 2 MB of video memory of the ZN-2.
// The CPU sends drawing commands to one port (GP0) and display commands to the other (GP1).
//
// Commands take no time: the GPU is always ready for the next one.
class Gpu {
public:
    // The output has the resolution of the largest mode. Smaller ones are stretched, as they
    // are on a monitor.
    static constexpr uint32_t kOutputWidth = 640;
    static constexpr uint32_t kOutputHeight = 480;

    static constexpr uint32_t kVideoClockHz = 53'693'175;
    static constexpr uint32_t kClocksPerLine = 3413;
    static constexpr uint32_t kLinesPerFrame = 263;

    Gpu();

    void reset(); // also clears the video memory

    void writeCommand(uint32_t word); // GP0
    void writeControl(uint32_t word); // GP1
    uint32_t readData();
    uint32_t readStatus() const;

    // Moves the beam to the next line. Returns true when it leaves the picture (vertical
    // blanking).
    bool nextLine();
    uint32_t line() const { return line_; }
    bool isVerticalBlank() const { return !isLineVisible(line_); }
    uint32_t linesInField() const;

    // Video clocks per pixel.
    uint32_t dotClocks() const;

    // Requested by command $1F.
    bool interruptRequested() const { return hasInterrupt_; }

    // Copies the picture on display to framebuffer().
    void renderFrame();
    std::span<const uint32_t> framebuffer() const { return framebuffer_; }

    const Rasterizer& rasterizer() const { return rasterizer_; }

private:
    enum class Transfer : uint8_t { None, Upload, Download, LineStrip };

    static constexpr std::size_t kMaxCommandWords = 12;

    // An area of the video memory, copied to or from the CPU.
    struct Area {
        uint32_t x = 0;
        uint32_t y = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t column = 0; // of the next pixel
        uint32_t row = 0;

        bool isFinished() const { return row >= height; }
        void advance();
    };

    static std::size_t commandLength(uint32_t opcode);
    void execute();
    void setEnvironment(uint32_t opcode, uint32_t word);
    void setTexturePage(uint32_t value, uint32_t mask);
    void updateLineSkipping();

    Rasterizer::Vertex vertexAt(uint32_t word) const;
    void drawPolygon();
    void drawLine();
    void continueLine(uint32_t word);
    void drawRectangle();
    void fill();
    void copy();
    void startTransfer(Transfer transfer);
    void upload(uint32_t word);
    uint16_t download();

    bool isLineVisible(uint32_t line) const { return line >= firstLine_ && line < lastLine_; }
    bool isInterlaced() const { return (displayMode_ & 0x20) != 0; }
    bool hasDoubleHeight() const { return (displayMode_ & 0x24) == 0x24; }
    uint32_t displayedPixel(uint32_t x, uint32_t y) const;

    Rasterizer rasterizer_;

    std::array<uint32_t, kMaxCommandWords> command_{};
    std::size_t commandSize_ = 0;
    Transfer transfer_ = Transfer::None;
    Area area_;

    // Line strip in progress.
    Rasterizer::Vertex lineEnd_;
    Rasterizer::Style lineStyle_;
    Rasterizer::Color lineColor_;
    bool expectsColor_ = false;

    uint32_t texturePage_ = 0; // command $E1
    uint32_t textureWindow_ = 0;
    uint32_t clipStart_ = 0;
    uint32_t clipEnd_ = 0;
    uint32_t offset_ = 0;
    int32_t offsetX_ = 0;
    int32_t offsetY_ = 0;
    uint32_t reply_ = 0; // to the last question, when no download is in progress

    bool allowsUpperPages_ = false; // textures in the second megabyte
    bool isDisplayOff_ = true;
    uint32_t dmaDirection_ = 0;
    uint32_t displayX_ = 0;
    uint32_t displayY_ = 0;
    uint32_t firstClock_ = 0; // part of the line that shows the picture
    uint32_t lastClock_ = 0;
    uint32_t firstLine_ = 0;
    uint32_t lastLine_ = 0;
    uint32_t displayMode_ = 0;
    bool hasInterrupt_ = false;

    uint32_t line_ = 0;
    bool isOddField_ = false;

    std::vector<uint32_t> framebuffer_;
};

} // namespace emu::zn2
