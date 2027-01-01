#include "common/imachine.hpp"
#include "machines/cps1/cps1_bus.hpp"
#include "machines/cps1/cps1_game.hpp"
#include "machines/cps1/cps1_machine.hpp"
#include "machines/cps1/cps1_ppu.hpp"

#include <gtest/gtest.h>

#include <functional>
#include <memory>
#include <set>
#include <stdexcept>
#include <vector>

namespace emu::cps1 {
namespace {

// --- Game data ---

TEST(Cps1GameGraphics, ChipsAndMappingFitRegion) {
    for (const Game& game : games()) {
        uint32_t total = 0;
        std::set<uint32_t> offsets;
        for (const RomFile& file : game.graphics.files) {
            total += file.size;
            offsets.insert(file.segments.at(0).regionOffset);
        }
        EXPECT_LE(total, game.graphics.size) << game.name; // some sockets are empty
        EXPECT_EQ(offsets.size(), game.graphics.files.size()) << game.name;

        std::set<Layer> layers;
        for (const GfxMapper::Range& range : game.gfxMapper.ranges) {
            layers.insert(range.layer);
            EXPECT_NE(game.gfxMapper.bankSizes.at(range.bank), 0U) << game.name;
        }
        EXPECT_EQ(layers.size(), 4U) << game.name;
    }
}

TEST(Cps1GameGraphics, MapperSelectsBankPerLayer) {
    const GfxMapper& sf2 = findGame("sf2")->gfxMapper;
    EXPECT_EQ(sf2.map(Layer::Object, 0x0001), 0x00002U);
    EXPECT_EQ(sf2.map(Layer::Object, 0x4000), 0x08000U);
    EXPECT_EQ(sf2.map(Layer::Object, 0x8FFF), 0x11FFEU);
    EXPECT_EQ(sf2.map(Layer::Object, 0x9000), std::nullopt);
    EXPECT_EQ(sf2.map(Layer::Scroll1, 0x4000), 0x14000U);
    EXPECT_EQ(sf2.map(Layer::Scroll1, 0x3FFF), std::nullopt);
    EXPECT_EQ(sf2.map(Layer::Scroll2, 0x2800), 0x15000U);
    EXPECT_EQ(sf2.map(Layer::Scroll3, 0x0400), 0x12000U);
}

// --- Rendering ---

constexpr uint32_t kObjects = 0x900000;
constexpr uint32_t kScrollMaps[] = {0x904000, 0x908000, 0x90C000};
constexpr uint32_t kRowScroll = 0x910000;
constexpr uint32_t kPalette = 0x914000;
constexpr uint32_t kBlack = packRgba8888(0, 0, 0);
constexpr uint32_t kTileUnits[] = {2, 1, 2, 8}; // by Layer

constexpr uint16_t order(Layer back, Layer second, Layer third, Layer front) {
    return static_cast<uint16_t>(
        (static_cast<uint32_t>(back) << 6) | (static_cast<uint32_t>(second) << 8) |
        (static_cast<uint32_t>(third) << 10) | (static_cast<uint32_t>(front) << 12));
}

class Cps1PpuTest : public ::testing::Test {
protected:
    // Any layer can use any tile, and CPS-B registers are those of Final Fight.
    Cps1PpuTest() : game(*findGame("ffight")), graphics(0x10000, 0xFF) {
        game.gfxMapper = {{0x400}, {}};
        for (const Layer layer :
             {Layer::Object, Layer::Scroll1, Layer::Scroll2, Layer::Scroll3}) {
            game.gfxMapper.ranges.push_back({layer, 0, 0x3FF, 0});
        }
        powerOn();
    }

    void powerOn() {
        bus = std::make_unique<Bus>(game, std::vector<uint8_t>{});
        bus->write16(0x800100, 0x9000);
        bus->write16(0x800102, 0x9040);
        bus->write16(0x800104, 0x9080);
        bus->write16(0x800106, 0x90C0);
        bus->write16(0x800108, 0x9100);
        bus->write16(0x80010A, 0x9140);
        bus->write16(0x800122, 0x000E);
        setCpsB(game.cpsB.paletteControl, 0x3F);
        setLayers(order(Layer::Scroll3, Layer::Scroll2, Layer::Scroll1, Layer::Object));

        // Color n of palette p of a page is unique within the page.
        for (uint32_t i = 0; i < 0xC00; ++i) {
            bus->write16(kPalette + i * 2, static_cast<uint16_t>(0xF000 | (i & 0xFFF)));
        }
        bus->write16(kPalette + 0xBFF * 2, 0xF000);
        // Transparent maps and an empty sprite table.
        for (const uint32_t map : kScrollMaps) {
            for (uint32_t i = 0; i < 0x4000; i += 4) {
                bus->write16(map + i, 0x7F); // left blank by every test
            }
        }
        bus->write16(kObjects + 6, 0xFF00);
    }

    void setCpsB(uint8_t offset, uint16_t value) { bus->write16(0x800140U + offset, value); }
    void setLayers(uint16_t layerOrder, uint16_t enabled = 0x0E) {
        setCpsB(game.cpsB.layerControl, static_cast<uint16_t>(layerOrder | enabled));
    }

    // Draws a tile in ROM, `size` pixels wide and high. An 8x8 tile covers the left half
    // of its space when x < 8 and the right half when x >= 8.
    void drawTile(uint32_t unit, uint32_t width, uint32_t height,
                  const std::function<uint32_t(uint32_t, uint32_t)>& penAt) {
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
                const uint32_t pen = penAt(x, y);
                const std::size_t at = unit * 64U + (y * width + x) / 8 * 4;
                for (uint32_t plane = 0; plane < 4; ++plane) {
                    const uint32_t bit = 0x80U >> (x % 8);
                    uint8_t& byte = graphics.at(at + plane);
                    byte = static_cast<uint8_t>((byte & ~bit) |
                                                (((pen >> plane) & 1U) != 0 ? bit : 0U));
                }
            }
        }
    }
    void fillTile(Layer layer, uint32_t code, uint32_t pen) {
        const uint32_t width = layer == Layer::Scroll3 ? 32 : 16;
        const uint32_t height = layer == Layer::Scroll3 ? 32 : layer == Layer::Scroll1 ? 8 : 16;
        drawTile(code * kTileUnits[static_cast<std::size_t>(layer)], width, height,
                 [pen](uint32_t, uint32_t) { return pen; });
    }

    void putTile(Layer layer, uint32_t index, uint16_t code, uint16_t attributes) {
        const uint32_t entry = kScrollMaps[static_cast<std::size_t>(layer) - 1] + index * 4;
        bus->write16(entry, code);
        bus->write16(entry + 2, attributes);
    }
    // Position in visible coordinates.
    void putSprite(uint32_t index, int x, int y, uint16_t code, uint16_t attributes) {
        const uint32_t entry = kObjects + index * 8;
        bus->write16(entry, static_cast<uint16_t>(x + 64));
        bus->write16(entry + 2, static_cast<uint16_t>(y + 16));
        bus->write16(entry + 4, code);
        bus->write16(entry + 6, attributes);
        bus->write16(entry + 14, 0xFF00);
    }

    void render() {
        ppu = std::make_unique<Ppu>(game, graphics, bus->video());
        ppu->copyPalette();
        ppu->latchSprites();
        ppu->renderFrame();
    }
    uint32_t pixel(uint32_t x, uint32_t y) const {
        return ppu->framebuffer()[y * Ppu::kWidth + x];
    }
    // Full-brightness color set by the constructor.
    static uint32_t color(Layer layer, uint32_t palette, uint32_t pen) {
        const uint32_t value = static_cast<uint32_t>(layer) * 0x200 + palette * 16 + pen;
        return packRgba8888(static_cast<uint8_t>((value >> 8) * 0x11),
                            static_cast<uint8_t>(((value >> 4) & 0xF) * 0x11),
                            static_cast<uint8_t>((value & 0xF) * 0x11));
    }

    Game game;
    std::vector<uint8_t> graphics;
    std::unique_ptr<Bus> bus;
    std::unique_ptr<Ppu> ppu;
};

// The first visible pixel is at (64, 16) in the maps when the scroll registers are 0.
constexpr uint32_t kMap1Origin = 8 * 32 + 2; // tile index in scroll 1
constexpr uint32_t kMap2Origin = 4 * 16 + 1;
constexpr uint32_t kMap3Origin = 2 * 8; // starts 16 pixels above the screen

TEST_F(Cps1PpuTest, PaletteHasFourBitsPerColorAndBrightness) {
    bus->write16(kPalette + 0xBFF * 2, 0xFF80);
    render();
    EXPECT_EQ(pixel(0, 0), packRgba8888(0xFF, 0x88, 0x00));
    bus->write16(kPalette + 0xBFF * 2, 0x0F80); // darkest: one third
    render();
    EXPECT_EQ(pixel(383, 223), packRgba8888(0x55, 0x2D, 0x00));
}

TEST_F(Cps1PpuTest, StarFieldsAreBehindEverything) {
    constexpr std::size_t kStars = 0x10000;
    graphics.resize(kStars + 0x8000, 0x0F); // no star
    game.starsOffset = kStars;
    game.cpsB.starEnable = {0x01, 0x10};
    powerOn();
    // Cells are in columns of 256 lines and 32 pixels. This one is in the top left corner.
    constexpr std::size_t kCell = kStars + (2 * 256 + 16) * 8;
    graphics[kCell + 4] = 0x25;     // field 2: column 5, palette 1
    graphics[kCell + 8] = 0xC7;     // field 1, line 1: column 7, palette 6
    const auto star = [](uint32_t page, uint32_t palette, uint32_t pen) {
        return color(static_cast<Layer>(page), palette, pen);
    };
    const uint16_t layers = order(Layer::Scroll3, Layer::Scroll2, Layer::Scroll1, Layer::Object);

    render();
    EXPECT_EQ(pixel(5, 0), kBlack); // not enabled
    setLayers(layers, 0x0F);
    render();
    EXPECT_EQ(pixel(5, 0), star(5, 1, 0));
    EXPECT_EQ(pixel(7, 1), kBlack);
    setLayers(layers, 0x1E);
    render();
    EXPECT_EQ(pixel(5, 0), kBlack);
    EXPECT_EQ(pixel(7, 1), star(4, 6, 0));

    setLayers(layers, 0x1F);
    bus->write16(0x80011C, 4); // scroll of field 2
    bus->write16(0x80011A, 1); // and of field 1
    render();
    EXPECT_EQ(pixel(1, 0), star(5, 1, 0));
    EXPECT_EQ(pixel(7, 0), star(4, 6, 0));

    // The color changes every 16 frames, among 16 or 15.
    for (int frame = 1; frame <= 15 * 16; ++frame) {
        ppu->renderFrame();
    }
    EXPECT_EQ(pixel(1, 0), star(5, 1, 15));
    EXPECT_EQ(pixel(7, 0), star(4, 6, 0));

    fillTile(Layer::Scroll2, 2, 5);
    putTile(Layer::Scroll2, kMap2Origin, 2, 0);
    render();
    EXPECT_EQ(pixel(1, 0), color(Layer::Scroll2, 0, 5));
}

TEST_F(Cps1PpuTest, PaletteCopySkipsUnselectedPages) {
    // Page 5 (background) is the third page from the first selected one.
    setCpsB(game.cpsB.paletteControl, 0x28); // pages 3 and 5
    bus->write16(kPalette + (2 * 0x200 + 0x1FF) * 2, 0xF0F0);
    render();
    EXPECT_EQ(pixel(0, 0), packRgba8888(0, 0xFF, 0));
    // Without page 5, the background keeps its old color.
    bus->write16(kPalette + 0xBFF * 2, 0xFFFF);
    setCpsB(game.cpsB.paletteControl, 0x1F);
    ppu->copyPalette();
    ppu->renderFrame();
    EXPECT_EQ(pixel(0, 0), packRgba8888(0, 0xFF, 0));
}

TEST_F(Cps1PpuTest, Scroll1UsesHalfTilesByColumn) {
    drawTile(1, 16, 8, [](uint32_t x, uint32_t y) { return x < 8 ? x : y; });
    putTile(Layer::Scroll1, kMap1Origin, 1, 3);           // column 8: left half
    putTile(Layer::Scroll1, kMap1Origin + 32, 1, 0x1F);   // column 9: right half
    putTile(Layer::Scroll1, kMap1Origin + 1, 1, 3 | 0x20); // next row, flipped
    render();
    EXPECT_EQ(pixel(0, 0), color(Layer::Scroll1, 3, 0));
    EXPECT_EQ(pixel(5, 7), color(Layer::Scroll1, 3, 5));
    EXPECT_EQ(pixel(8, 2), color(Layer::Scroll1, 0x1F, 2));
    EXPECT_EQ(pixel(15, 6), color(Layer::Scroll1, 0x1F, 6));
    EXPECT_EQ(pixel(0, 8), color(Layer::Scroll1, 3, 7));
    EXPECT_EQ(pixel(16, 0), kBlack);
    EXPECT_EQ(pixel(0, 16), kBlack);
}

TEST_F(Cps1PpuTest, Scroll2FlipsBothAxes) {
    drawTile(4, 16, 16, [](uint32_t x, uint32_t y) { return x == 1 && y == 2 ? 7U : 15U; });
    putTile(Layer::Scroll2, kMap2Origin, 2, 0);
    putTile(Layer::Scroll2, kMap2Origin + 16, 2, 0x20);
    putTile(Layer::Scroll2, kMap2Origin + 32, 2, 0x40);
    putTile(Layer::Scroll2, kMap2Origin + 48, 2, 0x60);
    render();
    const uint32_t expected = color(Layer::Scroll2, 0, 7);
    EXPECT_EQ(pixel(1, 2), expected);
    EXPECT_EQ(pixel(16 + 14, 2), expected);
    EXPECT_EQ(pixel(32 + 1, 13), expected);
    EXPECT_EQ(pixel(48 + 14, 13), expected);
    std::size_t drawn = 0;
    for (const uint32_t value : ppu->framebuffer()) {
        drawn += value != kBlack ? 1 : 0;
    }
    EXPECT_EQ(drawn, 4U);
}

TEST_F(Cps1PpuTest, Scroll3HasLargeTiles) {
    drawTile(8, 32, 32, [](uint32_t x, uint32_t y) { return (x / 8 + y / 8 * 4) % 15; });
    putTile(Layer::Scroll3, kMap3Origin, 1, 2);
    render();
    EXPECT_EQ(pixel(0, 0), color(Layer::Scroll3, 2, 8)); // line 16 of the tile
    EXPECT_EQ(pixel(31, 7), color(Layer::Scroll3, 2, 11));
    EXPECT_EQ(pixel(8, 15), color(Layer::Scroll3, 2, 13));
    EXPECT_EQ(pixel(32, 0), kBlack);
    EXPECT_EQ(pixel(0, 16), kBlack);
}

TEST_F(Cps1PpuTest, ScrollingMovesAndWrapsMaps) {
    fillTile(Layer::Scroll1, 1, 1);
    fillTile(Layer::Scroll2, 2, 2);
    fillTile(Layer::Scroll3, 3, 3);
    putTile(Layer::Scroll1, 0, 1, 0); // top left of each map
    putTile(Layer::Scroll2, 0, 2, 0);
    putTile(Layer::Scroll3, 0, 3, 0);
    // Put the map origins at (10, 20), (50, 60) and (100, 110).
    const uint32_t positions[3][2] = {{10, 20}, {50, 60}, {100, 110}};
    for (uint32_t i = 0; i < 3; ++i) {
        bus->write16(0x80010C + i * 4, static_cast<uint16_t>(0U - 64 - positions[i][0]));
        bus->write16(0x80010E + i * 4, static_cast<uint16_t>(0U - 16 - positions[i][1]));
    }
    render();
    for (uint32_t i = 0; i < 3; ++i) {
        const auto [x, y] = positions[i];
        const uint32_t size = 8U << i;
        const uint32_t expected = color(static_cast<Layer>(i + 1), 0, i + 1);
        EXPECT_EQ(pixel(x, y), expected);
        EXPECT_EQ(pixel(x + size - 1, y + size - 1), expected);
        EXPECT_EQ(pixel(x - 1, y), kBlack);
        EXPECT_EQ(pixel(x, y - 1), kBlack);
        EXPECT_EQ(pixel(x + size, y), kBlack);
        EXPECT_EQ(pixel(x, y + size), kBlack);
    }
}

TEST_F(Cps1PpuTest, RowScrollShiftsEachLineOfScroll2) {
    fillTile(Layer::Scroll2, 2, 2);
    putTile(Layer::Scroll2, kMap2Origin + 16, 2, 0); // at x = 16
    bus->write16(0x800120, 0x0100);                  // table offset
    for (uint32_t line = 0; line < 256; ++line) {
        bus->write16(kRowScroll + (0x100 + line) * 2, static_cast<uint16_t>(line - 16));
    }
    render();
    EXPECT_EQ(pixel(16, 5), color(Layer::Scroll2, 0, 2)); // not enabled yet
    bus->write16(0x800122, 0x000F);
    ppu->renderFrame();
    for (uint32_t y = 0; y < 16; ++y) {
        EXPECT_EQ(pixel(16 - y, y), color(Layer::Scroll2, 0, 2)) << y;
        EXPECT_EQ(pixel(31 - y, y), color(Layer::Scroll2, 0, 2)) << y;
        EXPECT_EQ(pixel(32 - y, y), kBlack) << y;
    }
}

TEST_F(Cps1PpuTest, LayersAreEnabledAndOrderedByCpsB) {
    fillTile(Layer::Scroll1, 1, 1);
    fillTile(Layer::Scroll2, 2, 2);
    fillTile(Layer::Scroll3, 3, 3);
    putTile(Layer::Scroll1, kMap1Origin, 1, 0);
    putTile(Layer::Scroll2, kMap2Origin, 2, 0);
    putTile(Layer::Scroll3, kMap3Origin, 3, 0);
    render();
    EXPECT_EQ(pixel(0, 0), color(Layer::Scroll1, 0, 1));
    setLayers(order(Layer::Scroll1, Layer::Scroll2, Layer::Scroll3, Layer::Object));
    ppu->renderFrame();
    EXPECT_EQ(pixel(0, 0), color(Layer::Scroll3, 0, 3));
    bus->write16(0x800122, 0x0006); // CPS-A turns scroll 3 off
    ppu->renderFrame();
    EXPECT_EQ(pixel(0, 0), color(Layer::Scroll2, 0, 2));
    setLayers(order(Layer::Scroll1, Layer::Scroll2, Layer::Scroll3, Layer::Object), 0x02);
    ppu->renderFrame();
    EXPECT_EQ(pixel(0, 0), color(Layer::Scroll1, 0, 1));
    setLayers(0, 0);
    ppu->renderFrame();
    EXPECT_EQ(pixel(0, 0), kBlack);
}

TEST_F(Cps1PpuTest, SpriteBlocksFlipAsAWhole) {
    // Tiles $0E, $0F, $00 (wraps in its row) and $1E, $1F, $10 below.
    const uint32_t tiles[2][3] = {{0x0E, 0x0F, 0x00}, {0x1E, 0x1F, 0x10}};
    for (uint32_t row = 0; row < 2; ++row) {
        for (uint32_t column = 0; column < 3; ++column) {
            fillTile(Layer::Object, tiles[row][column], row * 3 + column + 1);
        }
    }
    putSprite(0, 0, 0, 0x0E, 0x1200 | 4);
    putSprite(1, 100, 0, 0x0E, 0x1200 | 4 | 0x20);
    putSprite(2, 200, 0, 0x0E, 0x1200 | 4 | 0x40);
    render();
    for (uint32_t row = 0; row < 2; ++row) {
        for (uint32_t column = 0; column < 3; ++column) {
            const uint32_t x = column * 16;
            const uint32_t y = row * 16 + 15;
            EXPECT_EQ(pixel(x, y), color(Layer::Object, 4, row * 3 + column + 1));
            EXPECT_EQ(pixel(100 + x, y), color(Layer::Object, 4, row * 3 + 2 - column + 1));
            EXPECT_EQ(pixel(200 + x, y), color(Layer::Object, 4, (1 - row) * 3 + column + 1));
        }
    }
    EXPECT_EQ(pixel(48, 0), kBlack);
    EXPECT_EQ(pixel(0, 32), kBlack);
}

TEST_F(Cps1PpuTest, FirstSpriteIsInFrontAndEdgesAreClipped) {
    fillTile(Layer::Object, 1, 1);
    fillTile(Layer::Object, 2, 2);
    putSprite(0, 10, 10, 1, 0);
    putSprite(1, 18, 10, 2, 0);
    putSprite(2, -15, -15, 1, 0);
    putSprite(3, 383, 223, 2, 0);
    render();
    EXPECT_EQ(pixel(25, 10), color(Layer::Object, 0, 1));
    EXPECT_EQ(pixel(26, 10), color(Layer::Object, 0, 2));
    EXPECT_EQ(pixel(0, 0), color(Layer::Object, 0, 1));
    EXPECT_EQ(pixel(1, 0), kBlack);
    EXPECT_EQ(pixel(383, 223), color(Layer::Object, 0, 2));
    EXPECT_EQ(pixel(382, 223), kBlack);
}

TEST_F(Cps1PpuTest, SpritesChangeOnlyWhenLatched) {
    fillTile(Layer::Object, 1, 1);
    render();
    putSprite(0, 0, 0, 1, 0);
    ppu->renderFrame();
    EXPECT_EQ(pixel(0, 0), kBlack);
    ppu->latchSprites();
    ppu->renderFrame();
    EXPECT_EQ(pixel(0, 0), color(Layer::Object, 0, 1));
}

TEST_F(Cps1PpuTest, PriorityMaskPutsPensInFrontOfSprites) {
    drawTile(4, 16, 16, [](uint32_t x, uint32_t) { return x < 8 ? 5U : 6U; });
    putTile(Layer::Scroll2, kMap2Origin, 2, 2 << 7); // priority group 2
    fillTile(Layer::Object, 1, 1);
    fillTile(Layer::Object, 3, 3);
    putSprite(0, 0, 0, 1, 0);
    putSprite(1, 4, 4, 3, 0);
    setCpsB(game.cpsB.priorityMasks[2], 1U << 5);
    setLayers(order(Layer::Scroll3, Layer::Scroll1, Layer::Scroll2, Layer::Object));
    render();
    EXPECT_EQ(pixel(7, 0), color(Layer::Scroll2, 0, 5));
    EXPECT_EQ(pixel(8, 0), color(Layer::Object, 0, 1));
    EXPECT_EQ(pixel(5, 5), color(Layer::Scroll2, 0, 5)); // over both sprites
    EXPECT_EQ(pixel(17, 5), color(Layer::Object, 0, 3));

    // The masks only apply to the layer just below the sprites.
    setLayers(order(Layer::Scroll3, Layer::Scroll2, Layer::Scroll1, Layer::Object));
    ppu->renderFrame();
    EXPECT_EQ(pixel(7, 0), color(Layer::Object, 0, 1));
}

TEST_F(Cps1PpuTest, FlipScreenRotatesPicture) {
    drawTile(2, 16, 16, [](uint32_t x, uint32_t y) { return x == 0 && y == 0 ? 1U : 15U; });
    putSprite(0, 3, 5, 1, 0);
    bus->write16(0x800122, 0x800E);
    render();
    EXPECT_EQ(pixel(383 - 3, 223 - 5), color(Layer::Object, 0, 1));
    EXPECT_EQ(pixel(3, 5), kBlack);
}

TEST_F(Cps1PpuTest, RegistersPastGraphicsRamAreHarmless) {
    fillTile(Layer::Object, 1, 1);
    for (uint32_t reg = 0; reg < 0x24; reg += 2) {
        bus->write16(0x800100 + reg, 0xFFFF);
    }
    render();
    EXPECT_EQ(pixel(0, 0), kBlack);
}

TEST_F(Cps1PpuTest, RejectsPartialTiles) {
    graphics.resize(0x10010);
    EXPECT_THROW(Ppu(game, graphics, bus->video()), std::invalid_argument);
}

// The CPU sets up a palette and a sprite; the picture comes out of IMachine.
TEST_F(Cps1PpuTest, MachineShowsWhatTheProgramDraws) {
    const uint16_t code[] = {
        0x33FC, 0xFFFF, 0x0090, 0x4002, // move.w #$ffff,$904002 (sprite color 1)
        0x33FC, 0x003F, 0x0080, 0x016A, // palette control: all pages
        0x33FC, 0x9040, 0x0080, 0x010A, // palette base: starts the copy
        0x23FC, 0x0040, 0x0010, 0x0090, 0x0000, // move.l #$00400010,$900000 (position)
        0x23FC, 0x0001, 0x0000, 0x0090, 0x0004, // tile 1, no attributes
        0x33FC, 0xFF00, 0x0090, 0x000E, // end of the table
        0x60FE,                         // bra.s *
    };
    std::vector<uint8_t> program(0x1000);
    program[1] = 0xFF; // SP = $FFF000, PC = $400
    program[2] = 0xF0;
    program[6] = 0x04;
    std::size_t at = 0x400;
    for (const uint16_t word : code) {
        program[at++] = static_cast<uint8_t>(word >> 8);
        program[at++] = static_cast<uint8_t>(word);
    }
    fillTile(Layer::Object, 1, 1);
    const auto machine = std::make_unique<Machine>(game, RomSet{program, graphics});
    machine->runFrame({});
    EXPECT_EQ(machine->framebuffer()[0], kBlack); // latched at the end of this frame
    machine->runFrame({});
    EXPECT_EQ(machine->framebuffer().size(), 384U * 224);
    EXPECT_EQ(machine->framebuffer()[0], packRgba8888(0xFF, 0xFF, 0xFF));
    EXPECT_EQ(machine->framebuffer()[16], kBlack);
    machine->reset();
    EXPECT_EQ(machine->framebuffer()[0], kBlack);
}

} // namespace
} // namespace emu::cps1
