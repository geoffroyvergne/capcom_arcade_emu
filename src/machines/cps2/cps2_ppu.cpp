#include "machines/cps2/cps2_ppu.hpp"

#include <bit>

namespace emu::cps2 {

using cps1::Layer;

Ppu::Ppu(std::span<const uint8_t> graphics, const Bus& bus)
    : TileRenderer(gfxMapper(), graphics, bus.video()), bus_(bus) {}

void Ppu::reset() {
    TileRenderer::reset();
    sprites_.fill(0);
    layerPriorities_ = 0;
    nextLine_ = 0;
}

void Ppu::renderUntil(uint32_t end) {
    if (end > nextLine_) {
        renderLines(nextLine_, end);
        nextLine_ = end;
    }
}

void Ppu::finishFrame() {
    renderUntil(kHeight);
    nextLine_ = 0;
    latchSprites();
}

void Ppu::latchSprites() {
    const auto ram = bus_.objectRam();
    for (std::size_t i = 0; i < sprites_.size(); ++i) {
        sprites_[i] = static_cast<uint16_t>((ram[i * 2] << 8) | ram[i * 2 + 1]);
    }
    layerPriorities_ = bus_.objectRegister(ObjectReg::LayerPriority);
}

// The three scroll layers are drawn first, and leave in each pixel the set of layers that
// are opaque there: bit 0 for the back one to bit 2 for the front one. Then each sprite
// compares its own priority with those of the layers.
void Ppu::drawLayers() {
    // Four 2-bit fields from bit 6 give the layers from back to front. The sprite layer in
    // this list has no effect on CPS-2.
    const uint32_t control = registers().cpsB(registers().layout().layerControl);
    std::array<Layer, kScrollLayers> layers{};
    std::size_t count = 0;
    for (uint32_t depth = 0; depth < 4 && count < layers.size(); ++depth) {
        const auto layer = static_cast<Layer>((control >> (6 + depth * 2)) & 3U);
        if (layer != Layer::Object) {
            layers[count++] = layer;
        }
    }

    constexpr uint16_t kOpaquePens = 0x7FFF;
    constexpr std::array<uint16_t, 4> kPenMasks{kOpaquePens, kOpaquePens, kOpaquePens,
                                                kOpaquePens};
    std::array<uint32_t, kScrollLayers> priorities{}; // 0 for a missing layer
    for (std::size_t i = 0; i < count; ++i) {
        drawScroll(layers[i], kPenMasks, static_cast<uint8_t>(1U << i));
        priorities[i] = (layerPriorities_ >> (4 * static_cast<uint32_t>(layers[i]))) & 0xFU;
    }

    // Bit s of hiddenBy[p] is set if a sprite of priority p is behind the set of layers s.
    // Only the front layer of the set matters, and a sprite of equal priority is behind it.
    std::array<uint32_t, 8> hiddenBy{};
    hiddenBy[0] = 0xFF; // never shown, even over the background
    for (uint32_t priority = 1; priority < hiddenBy.size(); ++priority) {
        for (uint32_t set = 1; set < 8; ++set) {
            const auto front = static_cast<std::size_t>(std::bit_width(set) - 1);
            if (priority <= priorities[front]) {
                hiddenBy[priority] |= 1U << set;
            }
        }
    }
    drawSprites(hiddenBy);
}

// A sprite is 4 words:
//   X:          bits 0-9: position    bits 13-15: priority
//   Y:          bits 0-9: position    bits 13-14: bits 16-17 of the tile code
//   tile code
//   attributes: bits 0-4: palette     bit 5: flip X    bit 6: flip Y
//               bit 7: position relative to the screen, not to the offset registers
//               bits 8-11: width in tiles - 1    bits 12-15: height in tiles - 1
// Bit 15 of Y or an attribute of $FFxx ends the table. The last sprites are in front.
void Ppu::drawSprites(const std::array<uint32_t, 8>& hiddenBy) {
    const auto word = [&](std::size_t sprite, std::size_t i) -> uint32_t {
        return sprites_[sprite * 4 + i];
    };
    std::size_t count = 0;
    while (count < sprites_.size() / 4 && word(count, 1) < 0x8000 && word(count, 3) < 0xFF00) {
        ++count;
    }

    // Position of the first visible pixel in the coordinates of the other sprites.
    const uint32_t offsetX = bus_.objectRegister(ObjectReg::OffsetX);
    const uint32_t offsetY = bus_.objectRegister(ObjectReg::OffsetY);
    for (std::size_t sprite = count; sprite-- > 0;) {
        const uint32_t attributes = word(sprite, 3);
        const uint32_t priority = word(sprite, 0) >> 13;
        const uint32_t code = word(sprite, 2) | ((word(sprite, 1) & 0x6000) << 3);
        const bool isAbsolute = (attributes & 0x80) != 0;
        const uint32_t left = word(sprite, 0) + kFirstColumn - (isAbsolute ? 0 : offsetX);
        const uint32_t top = word(sprite, 1) + kFirstLine - (isAbsolute ? 0 : offsetY);

        const uint32_t columns = ((attributes >> 8) & 0x0FU) + 1;
        const uint32_t rows = (attributes >> 12) + 1;
        const bool flipX = (attributes & 0x20) != 0;
        const bool flipY = (attributes & 0x40) != 0;
        for (uint32_t row = 0; row < rows; ++row) {
            for (uint32_t column = 0; column < columns; ++column) {
                const uint32_t tileX = flipX ? columns - 1 - column : column;
                const uint32_t tileY = flipY ? rows - 1 - row : row;
                uint32_t tile = code + tileX;
                if (!flipX && !flipY) {
                    // Columns wrap in a page of 16 tiles, as on CPS-1. MAME only does it
                    // for upright sprites (needed by Armored Warriors).
                    tile = (code & ~0xFU) | (tile & 0xFU);
                }
                const uint32_t x = (left + column * 16) & 0x3FF;
                const uint32_t y = (top + row * 16) & 0x3FF;
                drawSpriteTile(tile + tileY * 16, static_cast<uint16_t>(attributes),
                               static_cast<int32_t>(x) - static_cast<int32_t>(kFirstColumn),
                               static_cast<int32_t>(y) - static_cast<int32_t>(kFirstLine),
                               hiddenBy[priority]);
            }
        }
    }
}

} // namespace emu::cps2
