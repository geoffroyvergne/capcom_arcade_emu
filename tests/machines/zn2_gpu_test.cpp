#include "common/imachine.hpp"
#include "common/rom_loader.hpp"
#include "machines/zn2/zn2_gpu.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <span>
#include <vector>

namespace {

using emu::zn2::Gpu;

constexpr uint32_t kReset = 0x00000000;
constexpr uint32_t kDisplayOn = 0x03000000;
constexpr uint32_t kDisplayOrigin = 0x05000000;
constexpr uint32_t kDisplayMode = 0x08000000;
constexpr uint32_t kUpperPages = 0x09000001;
constexpr uint32_t kDrawEverywhere = 0x400; // in command $E1: also in the field on display

constexpr uint32_t xy(int32_t x, int32_t y) {
    return (static_cast<uint32_t>(y) << 16) | (static_cast<uint32_t>(x) & 0xFFFF);
}
constexpr uint32_t rgb(uint32_t r, uint32_t g, uint32_t b) { return r | (g << 8) | (b << 16); }

struct Point {
    int32_t x = 0;
    int32_t y = 0;
};

struct GpuTest : testing::Test {
    GpuTest() {
        send({0xE1000000 | kDrawEverywhere, 0xE3000000, 0xE4000000 | (511 << 10) | 1023});
    }

    void send(std::initializer_list<uint32_t> words) {
        for (const uint32_t word : words) {
            gpu->writeCommand(word);
        }
    }
    void fill(int32_t x, int32_t y, int32_t width, int32_t height, uint32_t color) {
        send({0x02000000 | color, xy(x, y), xy(width, height)});
    }
    void clear(uint32_t color) {
        for (const auto [x, y] : {Point{0, 0}, {512, 0}, {0, 256}, {512, 256}}) {
            fill(x, y, x == 0 ? 512 : 0x3F1, 256, color);
        }
    }
    void put(int32_t x, int32_t y, uint32_t pixel) {
        send({0xA0000000, xy(x, y), xy(1, 1), pixel});
    }
    void line(Point from, Point to, uint32_t color) {
        send({0x40000000 | color, xy(from.x, from.y), xy(to.x, to.y)});
    }
    void quad(uint32_t command, Point a, Point b, Point c, Point d) {
        send({command, xy(a.x, a.y), xy(b.x, b.y), xy(c.x, c.y), xy(d.x, d.y)});
    }
    void setPage(uint32_t depth, uint32_t blend, bool isDithered) {
        send({0xE1000000 | kDrawEverywhere | (isDithered ? 0x200U : 0U) | (depth << 7) |
              (blend << 5)});
    }

    uint16_t at(uint32_t x, uint32_t y) const { return gpu->rasterizer().pixel(x, y); }
    // Of an area of the video memory, without the mask bits.
    uint32_t checksum(uint32_t width = 1024, uint32_t height = 512) const {
        std::vector<uint8_t> bytes;
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
                const uint32_t pixel = at(x, y) & 0x7FFFU;
                bytes.push_back(static_cast<uint8_t>(pixel));
                bytes.push_back(static_cast<uint8_t>(pixel >> 8));
            }
        }
        return emu::crc32(bytes);
    }

    std::unique_ptr<Gpu> gpu = std::make_unique<Gpu>();
};

// --- Scenes of ps1-tests (https://github.com/JaCzekanski/ps1-tests) ---
// The checksums are the ones of the captures made on a console.
struct GpuConsoleTest : GpuTest {};

TEST_F(GpuConsoleTest, ShadedTriangles) {
    clear(rgb(255, 255, 255));
    setPage(0, 0, false);
    send({0x300000FF, xy(40, 223), 0x00FF00, xy(280, 223), 0xFF0000, xy(160, 16)});
    send({0x300000FF, xy(518, 472), 0x00FF00, xy(1018, 472), 0xFF0000, xy(768, 39)});
    setPage(0, 0, true);
    send({0x300000FF, xy(40, 463), 0x00FF00, xy(280, 463), 0xFF0000, xy(160, 256)});
    EXPECT_EQ(checksum(), 0xB4B38F8CU);
}

TEST_F(GpuConsoleTest, TransparentQuadsHaveNoSeams) {
    clear(rgb(255, 255, 255));
    const std::array<Point, 4> p{{{48, 48}, {176, 32}, {64, 144}, {208, 160}}};
    quad(0x2A000000, p[0], p[1], p[2], p[3]);
    quad(0x2A0000FF, {0, 0}, p[0], {0, 240}, p[2]);
    quad(0x2A00FF00, {0, 0}, {320, 0}, p[0], p[1]);
    quad(0x2AFF0000, p[1], {320, 0}, p[3], {320, 240});
    quad(0x2AFF00FF, p[2], p[3], {0, 240}, {320, 240});
    for (int32_t row = 0; row < 2; ++row) {
        const uint32_t level = row == 0 ? 0xA0 : 0xFF;
        for (uint32_t i = 0; i < 8; ++i) {
            const int32_t x = 64 + 16 * static_cast<int32_t>(i);
            const int32_t y = 192 + 16 * row;
            quad(0x2A000000 | rgb(level * (i & 1), level * (i >> 1 & 1), level * (i >> 2 & 1)),
                 {x, y}, {x + 16, y}, {x, y + 16}, {x + 16, y + 16});
        }
    }
    EXPECT_EQ(checksum(), 0x2164F6C1U);
}

TEST_F(GpuConsoleTest, BlendModes) {
    constexpr std::array<uint32_t, 4> kLevels{0, 64, 128, 255};
    for (int32_t i = 0; i < 4; ++i) {
        const uint32_t level = kLevels[static_cast<std::size_t>(i)];
        fill(80 * i, 0, 80, 240, rgb(level, level, level));
    }
    for (uint32_t mode = 0; mode < 4; ++mode) {
        setPage(0, mode, false);
        for (uint32_t i = 0; i < 32; ++i) {
            send({0x62000000 | rgb(128 * (i & 1), 128 * (i >> 1 & 1), 128 * (i >> 2 & 1)),
                  xy(static_cast<int32_t>(1 + 10 * i), static_cast<int32_t>(64 + 24 * mode)),
                  xy(8, 8)});
        }
    }
    EXPECT_EQ(checksum(320, 240), 0x9E802DB0U);
}

TEST_F(GpuConsoleTest, Interpolation) {
    setPage(0, 0, false);
    put(512, 0, 0x001F);
    put(513, 0, 0x03E0);
    for (int32_t i = 0; i < 256; ++i) {
        constexpr uint32_t kPage = ((2U << 7) | (512 / 64)) << 16;
        send({0x2C808080, xy(0, i), 0, xy(i, i), kPage | 1, xy(0, i + 1), 0, xy(i, i + 1), 1});
    }
    const auto shades = [&](int32_t x) {
        for (int32_t i = 0; i < 256; ++i) {
            const int32_t y = 256 + i;
            send({0x380000FF, xy(x, y), 0x00FF00, xy(x + i, y), 0x0000FF, xy(x, y + 1), 0x00FF00,
                  xy(x + i, y + 1)});
        }
    };
    shades(0);
    setPage(0, 0, true);
    shades(256);
    EXPECT_EQ(checksum(), 0x2AFB8A35U);
}

TEST_F(GpuConsoleTest, Lines) {
    clear(rgb(255, 255, 255));
    for (int32_t i = 0; i < 10; ++i) {
        line({16, 16 + i * 8}, {96, 16 + i * 9}, 0);
        line({110 + i * 8, 16}, {110 + i * 9, 96}, 0);
    }
    for (int32_t i = 0; i < 20; ++i) {
        line({200, 16 + i * 4}, {200 + i, 17 + i * 4}, 0);
    }
    const auto fans = [&](int32_t x) {
        for (int32_t i = 0; i < 64; ++i) {
            line({x, 100 + i}, {x + i, 100 + i}, 0xAA);
            send({0x50000000, xy(x, 166 + i), 0xFF, xy(x + i, 166 + i)});
        }
    };
    fans(16);
    setPage(0, 0, true);
    fans(84);
    for (const uint32_t transparent : {0U, 0x02000000U}) {
        const int32_t x = transparent == 0 ? 150 : 210;
        send({0x480000AA | transparent, xy(x, 100), xy(x + 32, 100), xy(x + 32, 132),
              xy(x, 100), 0x55555555});
        send({0x580000FF | transparent, xy(x, 140), 0x00FF00, xy(x + 32, 140), 0xFFFF00,
              xy(x + 32, 172), 0x55555555});
    }
    // The rest of the capture has colors that were not initialized.
    EXPECT_EQ(checksum(149, 512), 0x0E48752EU);
    EXPECT_EQ(checksum(1024, 133), 0xD1A45B88U);
}

TEST_F(GpuConsoleTest, FlippedTextures) {
    clear(rgb(255, 255, 255));
    for (int32_t i = 0; i < 0xFFFF; ++i) {
        put(640 + i % 256, i / 256, static_cast<uint32_t>(i));
    }
    const auto draw = [&](uint32_t flips, Point large, int32_t smallX) {
        const uint32_t page = 0x100 | 10 | (flips << 12);
        send({0xE1000000 | kDrawEverywhere | page});
        send({0x64808080, xy(large.x, large.y), 0, xy(256, 256)});
        if (smallX != 0) {
            send({0x64808080, xy(smallX, 260), 0, xy(64, 64)});
            // Polygons ignore the flips.
            send({0x2C808080, xy(smallX, 334), 0, xy(smallX + 64, 334), page << 16 | 64,
                  xy(smallX, 398), 64 << 8, xy(smallX + 64, 398), 64 << 8 | 64});
        }
    };
    draw(0, {0, 0}, 640);
    draw(1, {260, 0}, 0);
    draw(2, {0, 260}, 0);
    draw(3, {260, 260}, 714);
    EXPECT_EQ(checksum(), 0x5412246FU);
}

TEST_F(GpuConsoleTest, PaletteCache) {
    const auto uploadRow = [&](int32_t x, int32_t y, int32_t count,
                               const std::function<uint32_t(uint32_t)>& pixel) {
        send({0xA0000000, xy(x, y), xy(count, 1)});
        for (uint32_t i = 0; i < static_cast<uint32_t>(count); i += 2) {
            send({pixel(i) | (pixel(i + 1) << 16)});
        }
    };
    const auto rectangle = [&](int32_t y, uint32_t paletteX, int32_t paletteY) {
        const uint32_t palette = (static_cast<uint32_t>(paletteY) << 6) | (paletteX / 16);
        send({0x64808080, xy(0, y), (palette << 16) | (1 << 8), xy(256, 1)});
    };
    // Draws, changes the palette behind the back of the GPU, and draws again.
    int32_t y = 20;
    const auto twice = [&](uint32_t firstDepth, uint32_t secondDepth, uint32_t secondX,
                           bool forgets) {
        uploadRow(0, y, 256, [](uint32_t i) { return i; });
        setPage(firstDepth, 0, false);
        rectangle(y + 2, 0, y);
        fill(0, y, 256, 1, rgb(255, 255, 255));
        if (forgets) {
            send({0x01000000});
        }
        setPage(secondDepth, 0, false);
        rectangle(y + 4, secondX, y);
        y += 16;
    };
    uploadRow(0, 1, 128, [](uint32_t i) { return (i * 2) | ((i * 2 + 1) << 8); });
    twice(1, 1, 0, false);
    twice(1, 1, 0, true);
    twice(1, 1, 16, false);
    twice(0, 1, 0, false);
    twice(1, 0, 0, false);
    twice(2, 0, 0, false);
    twice(3, 1, 0, false);
    // The first palette is kept when it is the same, or a part of the same.
    EXPECT_EQ(at(9, 24), 9);
    EXPECT_EQ(at(9, 40), 0x7FFF);
    EXPECT_EQ(at(9, 56), 0x7FFF);
    EXPECT_EQ(at(9, 72), 0x7FFF);
    EXPECT_EQ(at(8, 88), 4); // 16 colors: the texture is read 4 bits at a time
    EXPECT_EQ(at(9, 104), 0x7FFF);
    EXPECT_EQ(at(9, 120), 0x7FFF);
    // Palettes wrap around at the right edge.
    uploadRow(960, y, 256, [](uint32_t i) { return i; });
    setPage(1, 0, false);
    rectangle(y + 2, 960, y);
    EXPECT_EQ(at(200, static_cast<uint32_t>(y) + 2), 200);
}

TEST_F(GpuConsoleTest, OverlappingCopies) {
    for (int32_t y = 0; y < 16; ++y) {
        for (int32_t x = 0; x < 16; ++x) {
            put(100 + x, 100 + y, static_cast<uint32_t>(y * 64 + x * 2 + 1));
        }
    }
    send({0x80000000, xy(100, 100), xy(103, 100), xy(16, 16)});
    for (uint32_t x = 0; x < 16; ++x) {
        EXPECT_EQ(at(103 + x, 100), x * 2 + 1); // rows are read before they are written
    }
    send({0x80000000, xy(103, 100), xy(103, 101), xy(16, 16)});
    EXPECT_EQ(at(103, 101), 1);
    EXPECT_EQ(at(103, 116), 1); // but the next row reads the previous copy
}

// --- Registers ---

TEST_F(GpuTest, StatusFollowsTexturePage) {
    constexpr uint32_t kMask = 0x87FF;
    gpu->writeControl(0x09000000);
    send({0xE1000FFF});
    EXPECT_EQ(gpu->readStatus() & kMask, 0x07FFU);
    gpu->writeControl(kUpperPages);
    send({0xE1000FFF});
    EXPECT_EQ(gpu->readStatus() & kMask, 0x87FFU);
    // Polygons only change some bits.
    const auto polygon = [&](uint32_t page) {
        send({0x2C808080, xy(0, 0), 0, xy(0, 32), page << 16, xy(32, 0), 0, xy(32, 32), 0});
    };
    polygon(0);
    EXPECT_EQ(gpu->readStatus() & kMask, 0x0600U);
    send({0xE1000000});
    polygon(0xFFFF);
    EXPECT_EQ(gpu->readStatus() & kMask, 0x81FFU);
}

TEST_F(GpuTest, MaskBit) {
    send({0xE6000001});
    put(1, 1, 0);
    EXPECT_EQ(at(1, 1), 0x8000);
    send({0xE6000002});
    put(1, 1, 0x1234);
    EXPECT_EQ(at(1, 1), 0x8000);
    EXPECT_EQ(gpu->readStatus() & 0x1800, 0x1000U);
    send({0x60FFFFFF, xy(0, 0), xy(3, 3)});
    EXPECT_EQ(at(0, 1), 0x7FFF);
    EXPECT_EQ(at(1, 1), 0x8000);
    send({0xE6000000});
    put(1, 1, 0x0456);
    EXPECT_EQ(at(1, 1), 0x0456);
}

TEST_F(GpuTest, ClippingAndOffset) {
    send({0xE3000000 | (10 << 10) | 10, 0xE4000000 | (19 << 10) | 19,
          0xE5000000 | ((5U & 0x7FF) << 11) | (static_cast<uint32_t>(-5) & 0x7FF)});
    send({0x600000FF, xy(0, 0), xy(100, 100)});
    quad(0x2800FF00, {20, 10}, {100, 10}, {20, 100}, {100, 100}); // moved to 15, 15
    EXPECT_EQ(at(9, 10), 0);
    EXPECT_EQ(at(10, 9), 0);
    EXPECT_EQ(at(10, 10), 0x001F);
    EXPECT_EQ(at(14, 19), 0x001F);
    EXPECT_EQ(at(15, 15), 0x03E0);
    EXPECT_EQ(at(19, 19), 0x03E0);
    EXPECT_EQ(at(20, 19), 0);
    EXPECT_EQ(at(19, 20), 0);
}

TEST_F(GpuTest, TextureWindowAndUpperPage) {
    gpu->writeControl(kUpperPages);
    for (int32_t x = 0; x < 16; ++x) {
        put(64 + x, 512 + 8, 0x100U + static_cast<uint32_t>(x));
    }
    send({0xE1000000 | kDrawEverywhere | 0x800 | 0x100 | 1});
    // Repeats 8 x 8 texels, taken from 8, 8.
    send({0xE2000000 | (1 << 15) | (1 << 10) | (31 << 5) | 31});
    send({0x65808080, xy(0, 0), 0, xy(24, 1)});
    EXPECT_EQ(at(0, 0), 0x108);
    EXPECT_EQ(at(7, 0), 0x10F);
    EXPECT_EQ(at(8, 0), 0x108);
    EXPECT_EQ(at(23, 0), 0x10F);
}

TEST_F(GpuTest, Transfers) {
    send({0xA0000000, xy(1023, 1023), xy(3, 1), 0x00020001, 0x00000003}); // wraps around
    EXPECT_EQ(at(1023, 1023), 1);
    EXPECT_EQ(at(0, 1023), 2);
    EXPECT_EQ(at(1, 1023), 3);
    EXPECT_NE(gpu->readStatus() & (1U << 26), 0U);
    send({0xC0000000, xy(1023, 1023), xy(3, 1)});
    EXPECT_NE(gpu->readStatus() & (1U << 27), 0U);
    EXPECT_EQ(gpu->readStatus() & (1U << 26), 0U);
    EXPECT_EQ(gpu->readData(), 0x00020001U);
    EXPECT_EQ(gpu->readData(), 0x00000003U);
    EXPECT_EQ(gpu->readStatus() & (1U << 27), 0U);

    // A command can be abandoned.
    send({0xA0000000, xy(0, 0), xy(100, 100), 0});
    gpu->writeControl(0x01000000);
    put(5, 5, 7);
    EXPECT_EQ(at(5, 5), 7);
}

TEST_F(GpuTest, QuestionsAndInterrupt) {
    send({0xE3000000 | (3 << 10) | 2, 0xE4000000 | (5 << 10) | 4, 0xE5000000 | (7 << 11) | 6});
    const auto ask = [&](uint32_t number) {
        gpu->writeControl(0x10000000 | number);
        return gpu->readData();
    };
    EXPECT_EQ(ask(3), (3U << 10) | 2);
    EXPECT_EQ(ask(4), (5U << 10) | 4);
    EXPECT_EQ(ask(5), (7U << 11) | 6);
    EXPECT_EQ(ask(7), 2U);

    EXPECT_FALSE(gpu->interruptRequested());
    send({0x1F000000});
    EXPECT_TRUE(gpu->interruptRequested());
    EXPECT_NE(gpu->readStatus() & (1U << 24), 0U);
    gpu->writeControl(0x02000000);
    EXPECT_FALSE(gpu->interruptRequested());
}

// --- Display ---

TEST_F(GpuTest, ShowsPictureFromMemory) {
    fill(0, 0, 1024, 512, 0);
    put(100, 50, 0x001F); // top left corner of the picture
    put(100 + 319, 50 + 239, 0x7C00);
    gpu->writeControl(kDisplayOrigin | (50 << 10) | 100);
    gpu->writeControl(kDisplayMode | 1); // 320 x 240
    gpu->renderFrame();
    const auto shown = [&](uint32_t x, uint32_t y) {
        return gpu->framebuffer()[y * Gpu::kOutputWidth + x];
    };
    constexpr uint32_t kBlack = emu::packRgba8888(0, 0, 0);
    EXPECT_EQ(shown(0, 0), kBlack); // the display is off
    gpu->writeControl(kDisplayOn);
    gpu->renderFrame();
    EXPECT_EQ(shown(0, 0), emu::packRgba8888(255, 0, 0));
    EXPECT_EQ(shown(1, 1), emu::packRgba8888(255, 0, 0));
    EXPECT_EQ(shown(2, 0), kBlack);
    EXPECT_EQ(shown(639, 479), emu::packRgba8888(0, 0, 255));

    // 24 bits per pixel.
    send({0xA0000000, xy(0, 600), xy(4, 1), 0x44332211, 0x00006655});
    gpu->writeControl(kDisplayOrigin | (600 << 10));
    gpu->writeControl(kDisplayMode | 0x11);
    gpu->renderFrame();
    EXPECT_EQ(shown(0, 0), emu::packRgba8888(0x11, 0x22, 0x33));
    EXPECT_EQ(shown(2, 0), emu::packRgba8888(0x44, 0x55, 0x66));
}

TEST_F(GpuTest, InterlacedModeDrawsOneFieldAtATime) {
    gpu->writeControl(kDisplayOn);
    gpu->writeControl(kDisplayMode | 0x27); // 640 x 480, interlaced
    send({0xE1000000});                     // not in the field on display
    const auto nextField = [&] {
        uint32_t lines = 1;
        while (!gpu->nextLine()) {
            ++lines;
        }
        return lines;
    };
    nextField();
    fill(0, 0, 16, 4, rgb(255, 255, 255));
    EXPECT_NE(at(0, 0), at(0, 1));
    EXPECT_EQ(at(0, 0), at(0, 2));
    // Two fields make 525 lines, and each one draws half of the picture.
    EXPECT_EQ(nextField() + nextField(), 525U);
    nextField();
    fill(0, 0, 16, 4, rgb(255, 255, 255));
    EXPECT_EQ(at(0, 0), at(0, 1));
}

TEST_F(GpuTest, FrameTiming) {
    uint32_t lines = 0;
    uint32_t blank = 0;
    do {
        ++lines;
        blank += gpu->isVerticalBlank() ? 1 : 0;
    } while (!gpu->nextLine() || lines < 2 * Gpu::kLinesPerFrame - 10);
    EXPECT_EQ(lines, Gpu::kLinesPerFrame + 0x100);
    EXPECT_EQ(blank, 0x10U + (Gpu::kLinesPerFrame - 0x100) + 0x10U);
    gpu->writeControl(kReset);
    EXPECT_NE(gpu->readStatus() & (1U << 23), 0U); // display off
}

} // namespace
