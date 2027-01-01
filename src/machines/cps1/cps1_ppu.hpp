#pragma once

#include "machines/cps1/tile_renderer.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace emu::cps1 {

// Video of a CPS-1 board: the CPS-A chip fetches tiles and sprites from graphics RAM and
// ROM, the CPS-B chip mixes the layers and holds the palette.
class Ppu final : public TileRenderer {
public:
    // `graphics` is the content of game.graphics; it may be empty (nothing is drawn).
    // Throws std::invalid_argument if it is not a whole number of tiles.
    Ppu(const Game& game, std::span<const uint8_t> graphics, const VideoRegisters& registers);

    void reset();

    // Copies the sprite table at vertical blank: sprites appear one frame after the
    // tilemaps written at the same time.
    void latchSprites();

    // Draws the frame described by the current registers and graphics RAM.
    void renderFrame() {
        renderLines(0, kHeight);
        ++frame_;
    }

private:
    static constexpr std::size_t kSpriteTableWords = 0x400;

    void drawLayers() override;
    void drawSprites();
    void drawStars();

    std::array<uint16_t, kSpriteTableWords> sprites_{};
    std::vector<uint8_t> stars_; // empty if the board has no star fields
    uint32_t frame_ = 0;         // for the twinkling
};

} // namespace emu::cps1
