#pragma once

#include "machines/cps1/tile_renderer.hpp"
#include "machines/cps2/cps2_bus.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace emu::cps2 {

// Video of a CPS-2 board. The scroll layers, their row scroll and the palette are those of
// CPS-1. The differences are the sprites, which have their own RAM, up to 1024 entries, 18
// bits of tile code and a priority each; and pictures drawn in several parts, when the game
// changes registers at a raster interrupt.
class Ppu final : public cps1::TileRenderer {
public:
    // `graphics` is unshuffled; it may be empty (nothing is drawn). Throws
    // std::invalid_argument if it is not a whole number of tiles.
    Ppu(std::span<const uint8_t> graphics, const Bus& bus);

    void reset();

    // Draws the lines that are not drawn yet above screen line `end` (excluded), from the
    // current state.
    void renderUntil(uint32_t end);
    // Completes the picture at vertical blank. The next call to renderUntil() starts a new
    // one, with the sprites and layer priorities that the bus has now.
    void finishFrame();

private:
    static constexpr std::size_t kSpriteTableWords = Bus::kObjectRamSize / 2;
    static constexpr std::size_t kScrollLayers = 3;

    void drawLayers() override;
    void drawSprites(const std::array<uint32_t, 8>& hiddenBy);
    void latchSprites();

    const Bus& bus_;
    std::array<uint16_t, kSpriteTableWords> sprites_{};
    uint16_t layerPriorities_ = 0;
    uint32_t nextLine_ = 0;
};

} // namespace emu::cps2
