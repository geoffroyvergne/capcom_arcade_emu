#include "machines/cps1/tile_renderer.hpp"

#include "common/imachine.hpp"

#include <algorithm>
#include <stdexcept>

namespace emu::cps1 {
namespace {

constexpr uint8_t kTransparentPen = 15;
constexpr std::size_t kBackgroundColor = 0xBFF; // the last palette entry
constexpr uint32_t kMapTiles = 64;              // tilemaps are 64 x 64
constexpr uint32_t kPixelsPerUnit = 2 * GfxMapper::kUnitBytes;

struct ScrollLayer {
    CpsA base;
    CpsA scrollX;
    CpsA scrollY;
    uint32_t tileShift; // log2 of the tile size
    uint32_t rowPixels; // from one line of a tile to the next in the graphics ROM
    uint32_t codeMask;
};

// Indexed by Layer, without Object. An 8x8 tile is one half of 8 lines of 16 pixels.
constexpr ScrollLayer kScrollLayers[] = {
    {CpsA::Scroll1Base, CpsA::Scroll1X, CpsA::Scroll1Y, 3, 16, 0xFFFF},
    {CpsA::Scroll2Base, CpsA::Scroll2X, CpsA::Scroll2Y, 4, 16, 0xFFFF},
    {CpsA::Scroll3Base, CpsA::Scroll3X, CpsA::Scroll3Y, 5, 32, 0x3FFF},
};

// 4 bytes hold 8 pixels, leftmost in bit 7; byte n gives bit n of each pixel.
std::vector<uint8_t> decodeGraphics(std::span<const uint8_t> graphics) {
    constexpr std::size_t kLargestTile = 0x200; // 32x32
    if (graphics.size() % kLargestTile != 0) {
        throw std::invalid_argument("Graphics ROM is not a whole number of tiles");
    }
    std::vector<uint8_t> pixels(graphics.size() * 2);
    std::size_t next = 0;
    for (std::size_t at = 0; at < graphics.size(); at += 4) {
        for (int bit = 7; bit >= 0; --bit) {
            uint32_t pen = 0;
            for (std::size_t plane = 0; plane < 4; ++plane) {
                pen |= ((uint32_t{graphics[at + plane]} >> bit) & 1U) << plane;
            }
            pixels[next++] = static_cast<uint8_t>(pen);
        }
    }
    return pixels;
}

// 4 bits each of brightness, red, green and blue. Brightness 0 still gives 1/3 of the
// full level.
uint32_t decodeColor(uint16_t color) {
    const uint32_t brightness = 0x0F + ((color >> 12) * 2U);
    const auto level = [&](uint32_t shift) {
        return static_cast<uint8_t>(((color >> shift) & 0x0FU) * 0x11 * brightness / 0x2D);
    };
    return packRgba8888(level(8), level(4), level(0));
}

} // namespace

TileRenderer::TileRenderer(const GfxMapper& mapper, std::span<const uint8_t> graphics,
                           const VideoRegisters& registers)
    : mapper_(mapper), registers_(registers), pixels_(decodeGraphics(graphics)) {
    reset();
}

void TileRenderer::reset() {
    palette_.fill(packRgba8888(0, 0, 0));
    framebuffer_.fill(packRgba8888(0, 0, 0));
}

// --- Graphics RAM ---

uint32_t TileRenderer::tableOffset(CpsA reg, uint32_t alignment) const {
    return (uint32_t{registers_.cpsA(reg)} << 8) & 0x3FFFF & ~(alignment - 1);
}

uint16_t TileRenderer::gfxRamWord(uint32_t offset) const {
    const auto ram = registers_.gfxRam();
    if (offset + 1 >= ram.size()) {
        return 0; // the base registers can point past the end
    }
    return static_cast<uint16_t>((ram[offset] << 8) | ram[offset + 1]);
}

void TileRenderer::copyPalette() {
    const uint32_t control = registers_.cpsB(registers_.layout().paletteControl);
    uint32_t source = tableOffset(CpsA::PaletteBase, 0x400);
    bool hasCopied = false;
    for (std::size_t page = 0; page < kPalettePages; ++page) {
        const bool isSelected = ((control >> page) & 1U) != 0;
        if (isSelected) {
            for (std::size_t i = 0; i < kColorsPerPage; ++i) {
                const uint32_t offset = source + static_cast<uint32_t>(i * 2);
                palette_[page * kColorsPerPage + i] = decodeColor(gfxRamWord(offset));
            }
            hasCopied = true;
        }
        // Pages skipped before the first copied one take no space in graphics RAM.
        if (hasCopied) {
            source += kColorsPerPage * 2;
        }
    }
}

// --- Lines ---

void TileRenderer::renderLines(uint32_t first, uint32_t last) {
    if (first >= last || last > kHeight) {
        return;
    }
    // Flipping reverses both axes, so the picture is drawn upright and copied backwards.
    constexpr uint32_t kFlipScreen = 0x8000;
    const bool isFlipped = (registers_.cpsA(CpsA::VideoControl) & kFlipScreen) != 0;
    firstLine_ = isFlipped ? kHeight - last : first;
    lastLine_ = isFlipped ? kHeight - first : last;

    const std::size_t start = std::size_t{firstLine_} * kWidth;
    const std::size_t count = std::size_t{last - first} * kWidth;
    const auto canvas = std::span(canvas_).subspan(start, count);
    std::ranges::fill(canvas, palette_[kBackgroundColor]);
    std::ranges::fill(std::span(priority_).subspan(start, count), uint8_t{0});
    if (!pixels_.empty()) {
        drawLayers();
    }

    const auto target = framebuffer_.begin() + static_cast<std::ptrdiff_t>(first * kWidth);
    if (isFlipped) {
        std::ranges::reverse_copy(canvas, target);
    } else {
        std::ranges::copy(canvas, target);
    }
}

bool TileRenderer::isEnabled(Layer layer) const {
    const uint32_t videoControl = registers_.cpsA(CpsA::VideoControl);
    if ((layer == Layer::Scroll2 && (videoControl & 0x04) == 0) ||
        (layer == Layer::Scroll3 && (videoControl & 0x08) == 0)) {
        return false;
    }
    const uint32_t mask = registers_.layout().scrollEnable[static_cast<std::size_t>(layer) - 1];
    return (registers_.cpsB(registers_.layout().layerControl) & mask) != 0;
}

// A tilemap entry is a tile code, then its attributes:
//   bits 0-4: palette    bit 5: flip X    bit 6: flip Y    bits 7-8: priority group
void TileRenderer::drawScroll(Layer layer, const std::array<uint16_t, 4>& penMasks,
                              uint8_t priority) {
    if (!isEnabled(layer)) {
        return;
    }
    const ScrollLayer& info = kScrollLayers[static_cast<std::size_t>(layer) - 1];
    const uint32_t tileSize = 1U << info.tileShift;
    const uint32_t mapMask = kMapTiles * tileSize - 1;
    const uint32_t rowsPerBlock = 256U >> info.tileShift;
    const uint32_t map = tableOffset(info.base, 0x4000);
    const uint32_t* layerColors = &palette_[static_cast<std::size_t>(layer) * kColorsPerPage];

    const bool hasRowScroll =
        layer == Layer::Scroll2 && (registers_.cpsA(CpsA::VideoControl) & 0x01) != 0;
    const uint32_t rowScrollTable = tableOffset(CpsA::RowScrollBase, 0x800);

    for (uint32_t y = firstLine_; y < lastLine_; ++y) {
        const uint32_t line = y + kFirstLine;
        const uint32_t mapY = (line + registers_.cpsA(info.scrollY)) & mapMask;
        uint32_t mapX = kFirstColumn + registers_.cpsA(info.scrollX);
        if (hasRowScroll) {
            const uint32_t entry = (line + registers_.cpsA(CpsA::RowScrollOffset)) & 0x3FF;
            mapX += gfxRamWord(rowScrollTable + entry * 2);
        }

        // The map is stored in blocks 256 pixels high, column by column.
        const uint32_t row = mapY >> info.tileShift;
        const uint32_t rowIndex =
            (row % rowsPerBlock) + (row / rowsPerBlock) * rowsPerBlock * kMapTiles;

        for (uint32_t x = 0; x < kWidth;) {
            const uint32_t column = ((mapX + x) & mapMask) >> info.tileShift;
            const uint32_t firstPixel = (mapX + x) & (tileSize - 1);
            const uint32_t count = std::min(tileSize - firstPixel, kWidth - x);

            const uint32_t entry = map + (rowIndex + column * rowsPerBlock) * 4;
            const uint32_t code = gfxRamWord(entry) & info.codeMask;
            const uint32_t attributes = gfxRamWord(entry + 2);
            const uint32_t flipX = (attributes & 0x20) != 0 ? tileSize - 1 : 0;
            const uint32_t flipY = (attributes & 0x40) != 0 ? tileSize - 1 : 0;
            const uint32_t* colors = layerColors + (attributes & 0x1F) * 16;
            const uint32_t penMask = penMasks[(attributes >> 7) & 3];

            const uint8_t* source = nullptr;
            if (const auto unit = mapper_.map(layer, code)) {
                const uint32_t tileY = (mapY & (tileSize - 1)) ^ flipY;
                const std::size_t start = std::size_t{*unit} * kPixelsPerUnit;
                source = &pixels_[start % pixels_.size() + tileY * info.rowPixels];
                if (layer == Layer::Scroll1 && column % 2 != 0) {
                    source += tileSize; // odd columns use the right half
                }
            }

            const std::size_t target = std::size_t{y} * kWidth + x;
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t pen =
                    source != nullptr ? source[(firstPixel + i) ^ flipX] : kTransparentPen;
                if (pen != kTransparentPen) {
                    canvas_[target + i] = colors[pen];
                }
                if (((penMask >> pen) & 1U) != 0) {
                    priority_[target + i] |= priority;
                }
            }
            x += count;
        }
    }
}

void TileRenderer::drawPixel(int32_t x, int32_t y, std::size_t color) {
    if (x >= 0 && x < static_cast<int32_t>(kWidth) && y >= static_cast<int32_t>(firstLine_) &&
        y < static_cast<int32_t>(lastLine_)) {
        canvas_[static_cast<std::size_t>(y) * kWidth + static_cast<std::size_t>(x)] =
            palette_[color];
    }
}

void TileRenderer::drawSpriteTile(uint32_t code, uint16_t attributes, int32_t x, int32_t y,
                                  uint32_t hiddenBy) {
    constexpr int32_t kSize = 16;
    hiddenBy |= 1U << kSpritePriority;
    const int32_t left = std::max(0, -x);
    const int32_t right = std::min(kSize, static_cast<int32_t>(kWidth) - x);
    const int32_t top = std::max(0, static_cast<int32_t>(firstLine_) - y);
    const int32_t bottom = std::min(kSize, static_cast<int32_t>(lastLine_) - y);

    const int32_t flipX = (attributes & 0x20) != 0 ? kSize - 1 : 0;
    const int32_t flipY = (attributes & 0x40) != 0 ? kSize - 1 : 0;
    const uint32_t* colors = &palette_[(attributes & 0x1FU) * 16];
    const uint8_t* tile = &pixels_[std::size_t{code} * kSize * kSize % pixels_.size()];

    for (int32_t row = top; row < bottom; ++row) {
        const uint8_t* source = tile + (row ^ flipY) * kSize;
        for (int32_t column = left; column < right; ++column) {
            const uint8_t pen = source[column ^ flipX];
            if (pen == kTransparentPen) {
                continue;
            }
            const auto target = static_cast<std::size_t>(
                (y + row) * static_cast<int32_t>(kWidth) + x + column);
            // A hidden sprite still hides the ones drawn after it.
            if (((hiddenBy >> priority_[target]) & 1U) == 0) {
                canvas_[target] = colors[pen];
            }
            priority_[target] = kSpritePriority;
        }
    }
}

} // namespace emu::cps1
