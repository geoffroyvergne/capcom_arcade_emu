#pragma once

#include "machines/cps1/cps1_game.hpp"
#include "machines/cps1/cps1_video_registers.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace emu::cps1 {

// The part of the video that CPS-1 and CPS-2 share: tile graphics, palette, scroll layers
// and the drawing of a sprite tile. Derived classes read the sprite table of their board
// and decide which layer is in front.
class TileRenderer {
public:
    static constexpr uint32_t kWidth = 384;
    static constexpr uint32_t kHeight = 224;
    // Position of the first visible pixel in the hardware's 512 x 262 raster, which the
    // scroll registers and sprite positions refer to.
    static constexpr uint32_t kFirstColumn = 64;
    static constexpr uint32_t kFirstLine = 16;

    virtual ~TileRenderer() = default;
    TileRenderer(const TileRenderer&) = delete;
    TileRenderer& operator=(const TileRenderer&) = delete;

    // Copies the pages selected by the CPS-B palette control register from graphics RAM to
    // the palette. The hardware does it when the CPS-A palette base register is written.
    void copyPalette();

    std::span<const uint32_t> framebuffer() const { return framebuffer_; }

protected:
    static constexpr std::size_t kColorsPerPage = 0x200; // 32 palettes of 16 colors
    static constexpr std::size_t kPalettePages = 6;      // objects, scroll 1-3, stars 1-2

    // `graphics` may be empty: only the background color is drawn. Throws
    // std::invalid_argument if it is not a whole number of tiles.
    TileRenderer(const GfxMapper& mapper, std::span<const uint8_t> graphics,
                 const VideoRegisters& registers);

    void reset();

    // Draws the screen lines [first, last) from the current state, by calling drawLayers().
    void renderLines(uint32_t first, uint32_t last);
    // Draws every layer, from back to front.
    virtual void drawLayers() = 0;

    // Each pixel has a priority, which decides if a sprite can be drawn over it. It starts
    // at 0, scroll layers combine it with their own bits, and any sprite sets it to
    // kSpritePriority, even where the sprite is hidden.
    static constexpr uint32_t kSpritePriority = 31;

    // Adds the bits of `priority` to the pixels whose pen is in a mask. There is one mask
    // per priority group, chosen by the tile; pen 15 is the transparent one.
    void drawScroll(Layer layer, const std::array<uint16_t, 4>& penMasks, uint8_t priority);
    // Draws a 16x16 tile. x and y are relative to the visible area. The tile is hidden by
    // pixels whose priority p has bit p set in `hiddenBy`.
    void drawSpriteTile(uint32_t code, uint16_t attributes, int32_t x, int32_t y,
                        uint32_t hiddenBy);

    // x and y are relative to the visible area, and can be outside.
    void drawPixel(int32_t x, int32_t y, std::size_t color);

    bool isEnabled(Layer layer) const;
    const GfxMapper& mapper() const { return mapper_; }
    const VideoRegisters& registers() const { return registers_; }

    // Offset in graphics RAM of a table given by a CPS-A base register.
    uint32_t tableOffset(CpsA reg, uint32_t alignment) const;
    uint16_t gfxRamWord(uint32_t offset) const;

private:
    static constexpr std::size_t kPixels = std::size_t{kWidth} * kHeight;

    GfxMapper mapper_;
    const VideoRegisters& registers_;
    // Graphics ROM with one pixel (0-15) per byte.
    std::vector<uint8_t> pixels_;
    std::array<uint32_t, kPalettePages * kColorsPerPage> palette_{}; // RGBA8888

    // The lines being drawn, before the optional flip of the screen.
    uint32_t firstLine_ = 0;
    uint32_t lastLine_ = 0; // excluded
    std::array<uint32_t, kPixels> canvas_{};
    std::array<uint8_t, kPixels> priority_{};

    std::array<uint32_t, kPixels> framebuffer_{};
};

} // namespace emu::cps1
