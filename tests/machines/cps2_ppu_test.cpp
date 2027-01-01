#include "common/imachine.hpp"
#include "machines/cps2/cps2_bus.hpp"
#include "machines/cps2/cps2_ppu.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <vector>

namespace emu::cps2 {
namespace {

using cps1::Layer;

constexpr uint32_t kSprites = 0x700000;
constexpr uint32_t kScrollMaps[] = {0x904000, 0x908000, 0x90C000};
constexpr uint32_t kRowScroll = 0x910000;
constexpr uint32_t kPalette = 0x914000;
// Index of the tile at the top left of the screen in each map.
constexpr uint32_t kOrigins[] = {8 * 32 + 2, 4 * 16 + 1, 2 * 8};
constexpr uint32_t kBlack = packRgba8888(0, 0, 0);

// The graphics ROM is small, so tile codes wrap: scroll layers and sprites can use the same
// tiles. 16x16 tile n is filled with pen n, up to the transparent pen 15, and the
// next 16 are transparent.
class Cps2PpuTest : public ::testing::Test {
protected:
    Cps2PpuTest() {
        for (uint32_t tile = 0; tile < 16; ++tile) {
            for (uint32_t i = 0; i < 0x80; ++i) {
                graphics[tile * 0x80 + i] = ((tile >> (i % 4)) & 1U) != 0 ? 0xFF : 0x00;
            }
        }
        reg(0x804102, 0x9040);
        reg(0x804104, 0x9080);
        reg(0x804106, 0x90C0);
        reg(0x804108, 0x9100);
        reg(0x80410A, 0x9140);
        reg(0x804122, 0x000E);
        reg(0x804170, 0x003F);
        setLayers(Layer::Scroll3, Layer::Scroll2, Layer::Scroll1);
        setPriorities(0, 0, 0);
        reg(0x400008, 0x0040);
        reg(0x40000A, 0x0010);
        for (uint32_t i = 0; i < 0xC00; ++i) {
            reg(kPalette + i * 2, static_cast<uint16_t>(0xF000 | i));
        }
        reg(kPalette + 0xBFF * 2, 0xF000);
        for (const uint32_t map : kScrollMaps) {
            for (uint32_t i = 0; i < 0x4000; i += 4) {
                reg(map + i, 0x001F); // blank in every layer
            }
        }
        reg(kSprites + 2, 0x8000);
        ppu = std::make_unique<Ppu>(graphics, *bus);
        bus->video().setPaletteBaseWritten([this] { ppu->copyPalette(); });
    }

    void reg(uint32_t address, uint16_t value) { bus->write16(address, value); }

    void setLayers(Layer back, Layer middle, Layer front) {
        reg(0x804166, static_cast<uint16_t>(0x0E | (static_cast<uint32_t>(back) << 6) |
                                            (static_cast<uint32_t>(middle) << 8) |
                                            (static_cast<uint32_t>(front) << 10)));
    }
    void setPriorities(uint32_t scroll1, uint32_t scroll2, uint32_t scroll3) {
        reg(0x400004, static_cast<uint16_t>((scroll1 << 4) | (scroll2 << 8) | (scroll3 << 12)));
    }

    // Covers the 16x16 pixels at the top left of the screen with `pen`.
    void coverCorner(Layer layer, uint16_t pen) {
        const auto map = static_cast<std::size_t>(layer) - 1;
        // Codes are in units of the tile size: 8x8 tiles come in pairs in a 16x16 one. The
        // 32x32 tile starts 16 lines above the screen, and is made of 8 tiles.
        const uint32_t entry = kScrollMaps[map] + kOrigins[map] * 4;
        if (layer == Layer::Scroll1) {
            for (const uint32_t tile : {0U, 1U, 32U, 33U}) {
                reg(entry + tile * 4, static_cast<uint16_t>(pen * 2));
            }
        } else {
            reg(entry, layer == Layer::Scroll2 ? pen : static_cast<uint16_t>(pen / 8));
        }
    }

    // Position in visible coordinates.
    void putSprite(uint32_t index, uint32_t x, uint32_t y, uint32_t code, uint32_t attributes,
                   uint32_t priority = 7) {
        const uint32_t entry = kSprites + index * 8;
        if ((attributes & 0x80) == 0) { // relative to the values of the offset registers
            x += 0x40;
            y += 0x10;
        }
        reg(entry, static_cast<uint16_t>((x & 0x3FF) | (priority << 13)));
        reg(entry + 2, static_cast<uint16_t>((y & 0x3FF) | ((code >> 16) << 13)));
        reg(entry + 4, static_cast<uint16_t>(code));
        reg(entry + 6, static_cast<uint16_t>(attributes));
        reg(entry + 10, 0x8000);
    }

    void render() {
        ppu->copyPalette();
        ppu->finishFrame(); // latches the sprites
        ppu->finishFrame();
    }
    uint32_t pixel(uint32_t x, uint32_t y) const {
        return ppu->framebuffer()[y * Ppu::kWidth + x];
    }
    static uint32_t color(Layer layer, uint32_t palette, uint32_t pen) {
        const uint32_t value = static_cast<uint32_t>(layer) * 0x200 + palette * 16 + pen;
        return packRgba8888(static_cast<uint8_t>((value >> 8) * 0x11),
                            static_cast<uint8_t>(((value >> 4) & 0xF) * 0x11),
                            static_cast<uint8_t>((value & 0xF) * 0x11));
    }
    static uint32_t sprite(uint32_t pen, uint32_t palette = 0) {
        return color(Layer::Object, palette, pen);
    }

    std::vector<uint8_t> graphics = std::vector<uint8_t>(32 * 0x80, 0xFF);
    SoundBoard sound{{}};
    std::unique_ptr<Bus> bus =
        std::make_unique<Bus>(findGame("ssf2")->controls, std::vector<uint8_t>{},
                              std::vector<uint8_t>{},
                              sound);
    std::unique_ptr<Ppu> ppu;
};

TEST_F(Cps2PpuTest, SpritesUseOffsetRegisters) {
    putSprite(0, 100, 50, 3, 0x02);
    putSprite(1, 100, 80, 4, 0x82); // relative to the screen
    render();
    EXPECT_EQ(pixel(100, 50), sprite(3, 2));
    EXPECT_EQ(pixel(115, 65), sprite(3, 2));
    EXPECT_EQ(pixel(99, 50), kBlack);
    EXPECT_EQ(pixel(116, 65), kBlack);
    EXPECT_EQ(pixel(100, 80), sprite(4, 2));

    reg(0x400008, 0x0050); // 16 pixels to the left
    reg(0x40000A, 0x0000); // 16 lines down
    render();
    EXPECT_EQ(pixel(84, 66), sprite(3, 2));
    EXPECT_EQ(pixel(100, 80), sprite(4, 2));
}

TEST_F(Cps2PpuTest, LastSpriteIsInFrontUntilEndMarker) {
    putSprite(0, 0, 0, 1, 0);
    putSprite(1, 8, 0, 2, 0);
    putSprite(2, 0, 0, 3, 0xFF00);
    putSprite(3, 0, 0, 4, 0);
    render();
    EXPECT_EQ(pixel(7, 0), sprite(1));
    EXPECT_EQ(pixel(8, 0), sprite(2));
}

TEST_F(Cps2PpuTest, TileCodesHave18Bits) {
    graphics.assign(0x30004 * 0x80, 0xFF); // transparent
    std::fill_n(graphics.begin() + 0x30000 * 0x80, 0x80, uint8_t{0x00});
    ppu = std::make_unique<Ppu>(graphics, *bus);
    putSprite(0, 0, 0, 0x30000, 1);
    putSprite(1, 32, 0, 0x20000, 1);
    render();
    EXPECT_EQ(pixel(0, 0), sprite(0, 1));
    EXPECT_EQ(pixel(32, 0), kBlack);
}

TEST_F(Cps2PpuTest, SpriteBlocksFlipAsAWhole) {
    // Two tiles wide: 13 then 14, or 14 then 13.
    putSprite(0, 0, 0, 13, 0x0100);
    putSprite(1, 0, 32, 13, 0x0120);
    // Only upright blocks wrap in a row of 16 tiles: 14, 15 (transparent), 0.
    putSprite(2, 0, 64, 14, 0x0200);
    render();
    EXPECT_EQ(pixel(0, 0), sprite(13));
    EXPECT_EQ(pixel(16, 0), sprite(14));
    EXPECT_EQ(pixel(0, 32), sprite(14));
    EXPECT_EQ(pixel(16, 32), sprite(13));
    EXPECT_EQ(pixel(0, 64), sprite(14));
    EXPECT_EQ(pixel(16, 64), kBlack);
    EXPECT_EQ(pixel(32, 64), sprite(0));
}

TEST_F(Cps2PpuTest, FrontLayerPriorityDecidesIfSpriteIsVisible) {
    coverCorner(Layer::Scroll1, 1); // in front
    coverCorner(Layer::Scroll2, 2);
    setPriorities(3, 6, 0);
    for (uint32_t priority = 0; priority < 8; ++priority) {
        putSprite(0, 0, 0, 5, 0, priority);
        render();
        // The higher priority of the layer behind does not matter.
        EXPECT_EQ(pixel(0, 0), priority > 3 ? sprite(5) : color(Layer::Scroll1, 0, 1)) << priority;
    }

    setLayers(Layer::Scroll3, Layer::Scroll1, Layer::Scroll2);
    putSprite(0, 0, 0, 5, 0, 6);
    render();
    EXPECT_EQ(pixel(0, 0), color(Layer::Scroll2, 0, 2));
    putSprite(0, 0, 0, 5, 0, 7);
    render();
    EXPECT_EQ(pixel(0, 0), sprite(5));
}

TEST_F(Cps2PpuTest, PriorityZeroSpriteIsAnInvisibleMask) {
    putSprite(0, 0, 0, 5, 0, 7);
    putSprite(1, 8, 0, 6, 0, 0);
    render();
    EXPECT_EQ(pixel(7, 0), sprite(5));
    EXPECT_EQ(pixel(8, 0), kBlack); // hides the sprite behind it
}

TEST_F(Cps2PpuTest, SpriteLayerInLayerControlIsIgnored) {
    coverCorner(Layer::Scroll2, 2);
    reg(0x804166, 0x0E | (3 << 6) | (0 << 8) | (2 << 10) | (1 << 12));
    setPriorities(0, 4, 0);
    putSprite(0, 0, 0, 5, 0, 5);
    putSprite(1, 8, 0, 6, 0, 4);
    render();
    EXPECT_EQ(pixel(0, 0), sprite(5));
    EXPECT_EQ(pixel(8, 0), color(Layer::Scroll2, 0, 2));
}

TEST_F(Cps2PpuTest, SpritesAndPrioritiesAreLatchedTogether) {
    coverCorner(Layer::Scroll1, 1);
    putSprite(0, 0, 0, 5, 0, 2);
    render();
    ASSERT_EQ(pixel(0, 0), sprite(5));

    // The other bank gets a new table; both changes wait for the next frame.
    reg(0x70800A, 0x8000);
    reg(0x708000, 0x4040);
    reg(0x708002, 0x0010);
    reg(0x708004, 6);
    reg(0x8040E0, 1);
    setPriorities(1, 0, 0);
    ppu->finishFrame();
    EXPECT_EQ(pixel(0, 0), sprite(5));
    ppu->finishFrame();
    EXPECT_EQ(pixel(0, 0), sprite(6));
    setPriorities(2, 0, 0);
    ppu->finishFrame();
    ppu->finishFrame();
    EXPECT_EQ(pixel(0, 0), color(Layer::Scroll1, 0, 1));
}

TEST_F(Cps2PpuTest, RowScrollMovesEachLine) {
    coverCorner(Layer::Scroll2, 2);
    reg(0x804122, 0x000F);
    for (uint32_t line = 0; line < 16; ++line) {
        reg(kRowScroll + (16 + line) * 2, static_cast<uint16_t>(0U - line)); // to the right
    }
    render();
    for (uint32_t line = 0; line < 16; ++line) {
        EXPECT_EQ(pixel(line, line), color(Layer::Scroll2, 0, 2)) << line;
        EXPECT_EQ(pixel(line + 15, line), color(Layer::Scroll2, 0, 2)) << line;
        EXPECT_EQ(pixel(line + 16, line), kBlack) << line;
        if (line > 0) {
            EXPECT_EQ(pixel(line - 1, line), kBlack) << line;
        }
    }
}

TEST_F(Cps2PpuTest, PalettePagesAreCopiedSeparately) {
    coverCorner(Layer::Scroll1, 1);
    putSprite(0, 32, 0, 5, 0);
    render();
    for (uint32_t i = 0; i < 0x400; ++i) {
        reg(kPalette + i * 2, 0xFFFF);
    }
    reg(0x804170, 0x0002); // scroll 1 only: its page is now the first one in RAM
    reg(0x80410A, 0x9140);
    ppu->finishFrame();
    EXPECT_EQ(pixel(0, 0), packRgba8888(0xFF, 0xFF, 0xFF));
    EXPECT_EQ(pixel(32, 0), sprite(5));
}

TEST_F(Cps2PpuTest, RegistersCanChangeBetweenLines) {
    for (uint32_t tile = 0; tile < 0x1000; ++tile) {
        reg(kScrollMaps[1] + tile * 4, 2);
        reg(kScrollMaps[1] + tile * 4 + 2, static_cast<uint16_t>(tile / 16 % 2)); // by column
    }
    const uint32_t first = color(Layer::Scroll2, 0, 2); // the first visible column is even...
    const uint32_t second = color(Layer::Scroll2, 1, 2);
    for (const uint16_t flip : {uint16_t{0}, uint16_t{0x8000}}) {
        reg(0x804122, static_cast<uint16_t>(0x000E | flip));
        reg(0x804110, 0);
        ppu->copyPalette();
        ppu->renderUntil(100);
        reg(0x804110, 16);
        ppu->renderUntil(50); // already drawn
        ppu->finishFrame();
        const uint32_t x = flip != 0 ? 383 : 0; // ...and flipping puts it on the right
        EXPECT_EQ(pixel(x, 0), first);
        EXPECT_EQ(pixel(x, 99), first);
        EXPECT_EQ(pixel(x, 100), second);
        EXPECT_EQ(pixel(x, 223), second);
    }
}

} // namespace
} // namespace emu::cps2
