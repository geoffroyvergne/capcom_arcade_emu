#include "machines/cps1/cps1_ppu.hpp"

namespace emu::cps1 {
namespace {

constexpr uint8_t kInFrontOfSprites = 1; // pixel priority
constexpr std::size_t kStarsSize = 0x8000;

} // namespace

Ppu::Ppu(const Game& game, std::span<const uint8_t> graphics, const VideoRegisters& registers)
    : TileRenderer(game.gfxMapper, graphics, registers) {
    if (game.starsOffset < graphics.size() && graphics.size() - game.starsOffset >= kStarsSize) {
        const auto stars = graphics.subspan(game.starsOffset, kStarsSize);
        stars_.assign(stars.begin(), stars.end());
    }
}

void Ppu::reset() {
    TileRenderer::reset();
    sprites_.fill(0);
    frame_ = 0;
}

void Ppu::latchSprites() {
    const uint32_t table = tableOffset(CpsA::ObjectBase, kSpriteTableWords * 2);
    for (std::size_t i = 0; i < sprites_.size(); ++i) {
        sprites_[i] = gfxRamWord(table + static_cast<uint32_t>(i * 2));
    }
}

// Two star fields, behind everything. Each has one star at most in a cell of 32 x 1 pixels,
// given by a byte of ROM: position in bits 0-4 ($0F for no star), palette in bits 5-7. Stars
// go through the colors of their palette, and one half of the palettes has 15 of them.
void Ppu::drawStars() {
    struct Field {
        std::size_t romByte;
        CpsA scrollX;
        CpsA scrollY;
        std::size_t palettePage;
    };
    constexpr std::array<Field, 2> kFields{{{4, CpsA::Stars2X, CpsA::Stars2Y, 5},
                                            {0, CpsA::Stars1X, CpsA::Stars1Y, 4}}};
    const CpsBLayout& layout = registers().layout();
    const uint32_t control = registers().cpsB(layout.layerControl);
    for (std::size_t i = 0; i < kFields.size(); ++i) {
        const Field& field = kFields[i];
        if ((control & layout.starEnable[i]) == 0) {
            continue;
        }
        for (std::size_t cell = 0; cell < stars_.size() / 8; ++cell) {
            const uint32_t star = stars_[cell * 8 + field.romByte];
            if ((star & 0x1F) == 0x0F) {
                continue;
            }
            const auto column = static_cast<uint32_t>(cell / 256 * 32) + (star & 0x1F);
            const uint32_t x = (column - registers().cpsA(field.scrollX)) & 0x1FF;
            const uint32_t y =
                (static_cast<uint32_t>(cell % 256) - registers().cpsA(field.scrollY)) & 0xFF;
            const uint32_t phase = frame_ / 16 % ((star & 0x80) != 0 ? 15 : 16);
            drawPixel(static_cast<int32_t>(x) - static_cast<int32_t>(kFirstColumn),
                      static_cast<int32_t>(y) - static_cast<int32_t>(kFirstLine),
                      field.palettePage * kColorsPerPage + ((star & 0xE0) >> 1) + phase);
        }
    }
}

void Ppu::drawLayers() {
    drawStars();
    // Four 2-bit fields from bit 6 give the layers from back to front.
    const CpsBLayout& layout = registers().layout();
    const uint32_t control = registers().cpsB(layout.layerControl);
    const auto layerAt = [&](uint32_t depth) {
        return static_cast<Layer>((control >> (6 + depth * 2)) & 3U);
    };
    for (uint32_t depth = 0; depth < 4; ++depth) {
        if (layerAt(depth) == Layer::Object) {
            drawSprites();
            continue;
        }
        // The layer just below the sprites can have pens in front of them, listed by the
        // CPS-B priority masks.
        std::array<uint16_t, 4> frontPens{};
        if (depth < 3 && layerAt(depth + 1) == Layer::Object) {
            for (std::size_t i = 0; i < frontPens.size(); ++i) {
                if (layout.priorityMasks[i] != CpsBLayout::kNone) {
                    frontPens[i] = registers().cpsB(layout.priorityMasks[i]);
                }
            }
        }
        drawScroll(layerAt(depth), frontPens, kInFrontOfSprites);
    }
}

// A sprite is 4 words: X, Y, tile code and attributes:
//   bits 0-4: palette    bit 5: flip X    bit 6: flip Y
//   bits 8-11: width in tiles - 1         bits 12-15: height in tiles - 1
// An attribute of $FFxx ends the table. The first sprites are in front.
void Ppu::drawSprites() {
    constexpr uint32_t kHiddenBy = 1U << kInFrontOfSprites;
    for (std::size_t i = 0; i < sprites_.size(); i += 4) {
        const uint16_t attributes = sprites_[i + 3];
        if ((attributes & 0xFF00) == 0xFF00) {
            break;
        }
        const auto unit = mapper().map(Layer::Object, sprites_[i + 2]);
        if (!unit) {
            continue;
        }
        const uint32_t code = *unit / 2; // 16x16 tiles
        const uint32_t columns = ((attributes >> 8) & 0x0FU) + 1;
        const uint32_t rows = (attributes >> 12) + 1U;
        const bool flipX = (attributes & 0x20) != 0;
        const bool flipY = (attributes & 0x40) != 0;

        for (uint32_t row = 0; row < rows; ++row) {
            for (uint32_t column = 0; column < columns; ++column) {
                // The ROM is laid out as pages of 16 tiles per row; columns wrap in a row.
                const uint32_t tileX = flipX ? columns - 1 - column : column;
                const uint32_t tileY = flipY ? rows - 1 - row : row;
                const uint32_t tile = (code & ~0xFU) + ((code + tileX) & 0xF) + tileY * 16;
                const uint32_t x = (sprites_[i] + column * 16) & 0x1FF;
                const uint32_t y = (sprites_[i + 1] + row * 16) & 0x1FF;
                drawSpriteTile(tile, attributes,
                               static_cast<int32_t>(x) - static_cast<int32_t>(kFirstColumn),
                               static_cast<int32_t>(y) - static_cast<int32_t>(kFirstLine),
                               kHiddenBy);
            }
        }
    }
}

} // namespace emu::cps1
