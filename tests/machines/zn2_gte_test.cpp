#include "common/rom_loader.hpp"
#include "machines/zn2/zn2_gte.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <vector>

namespace {

using emu::zn2::Gte;

constexpr uint32_t kShift = 1U << 19; // results in units of 1
constexpr uint32_t kPositive = 1U << 10;
constexpr uint32_t kProjectOne = 0x0180001;   // RTPS
constexpr uint32_t kProjectThree = 0x0280030; // RTPT
constexpr uint32_t kWinding = 0x1400006;      // NCLIP
constexpr uint32_t kAverageThree = 0x158002D; // AVSZ3

constexpr uint32_t xy(int32_t x, int32_t y) {
    return (static_cast<uint32_t>(y) << 16) | (static_cast<uint32_t>(x) & 0xFFFF);
}

struct GteTest : testing::Test {
    // No rotation: points keep their coordinates.
    GteTest() {
        gte.writeControl(0, 0x1000);
        gte.writeControl(2, 0x1000);
        gte.writeControl(4, 0x1000);
        gte.writeControl(24, 160 << 16); // center of the screen
        gte.writeControl(25, 120 << 16);
        gte.writeControl(26, 256); // distance of the screen
    }

    Gte gte;
};

TEST_F(GteTest, ProjectsPoints) {
    gte.writeControl(7, 512); // move away by 512
    gte.writeData(0, xy(100, -40));
    gte.writeData(1, 0);
    EXPECT_GT(gte.execute(kProjectOne | kShift), 0U);
    // 256 / 512 = 1/2
    EXPECT_EQ(gte.readData(14), xy(160 + 50, 120 - 20));
    EXPECT_EQ(gte.readData(19), 512U); // depth
    EXPECT_EQ(gte.readControl(31), 0U);

    gte.writeData(2, xy(-100, 40));
    gte.writeData(3, 512); // twice as far
    gte.writeData(4, xy(0, 0));
    gte.writeData(5, 0);
    gte.execute(kProjectThree | kShift);
    EXPECT_EQ(gte.readData(12), xy(210, 100));
    EXPECT_EQ(gte.readData(13), xy(160 - 25, 120 + 10));
    EXPECT_EQ(gte.readData(14), xy(160, 120));
    EXPECT_EQ(gte.readData(18), 1024U);
}

TEST_F(GteTest, ReportsPointsThatAreTooClose) {
    gte.writeControl(7, 100); // less than half the distance of the screen
    gte.writeData(0, xy(10, 10));
    gte.writeData(1, 0);
    gte.execute(kProjectOne | kShift);
    EXPECT_NE(gte.readControl(31) & (1U << 17), 0U); // division overflow
    EXPECT_NE(gte.readControl(31) & (1U << 31), 0U); // summary
}

TEST_F(GteTest, WindingAndAverageDepth) {
    gte.writeData(12, xy(0, 0));
    gte.writeData(13, xy(10, 0));
    gte.writeData(14, xy(0, 20));
    gte.execute(kWinding);
    EXPECT_EQ(static_cast<int32_t>(gte.readData(24)), 200);
    gte.writeData(13, xy(0, 20));
    gte.writeData(14, xy(10, 0));
    gte.execute(kWinding);
    EXPECT_EQ(static_cast<int32_t>(gte.readData(24)), -200);

    gte.writeControl(29, 0x1000 / 3);
    gte.writeData(17, 300);
    gte.writeData(18, 600);
    gte.writeData(19, 900);
    gte.execute(kAverageThree);
    EXPECT_EQ(gte.readData(7), 599U);
}

TEST_F(GteTest, SpecialRegisters) {
    gte.writeData(15, xy(1, 1)); // pushes a point
    gte.writeData(15, xy(2, 2));
    gte.writeData(15, xy(3, 3));
    EXPECT_EQ(gte.readData(12), xy(1, 1));
    EXPECT_EQ(gte.readData(15), xy(3, 3));

    gte.writeData(30, 0x00FFFFFF);
    EXPECT_EQ(gte.readData(31), 8U);
    gte.writeData(30, 0xFFFF0000);
    EXPECT_EQ(gte.readData(31), 16U);
    gte.writeData(30, 0);
    EXPECT_EQ(gte.readData(31), 32U);

    gte.writeData(28, 0x7FFF); // a 15-bit color
    EXPECT_EQ(gte.readData(9), 0xF80U);
    EXPECT_EQ(gte.readData(29), 0x7FFFU);
}

// Every command with values around the limits. The checksum comes from this code, after it gave
// the results of a real console for the 1150 cases of the log of ps1-tests (gte-fuzz), which
// zn2_gte_conformance replays.
TEST(Gte, KeepsVerifiedResults) {
    constexpr std::array<uint32_t, 22> kCommands{
        0x01, 0x06, 0x0C, 0x10, 0x11, 0x12, 0x13, 0x14, 0x16, 0x1B, 0x1C,
        0x1E, 0x20, 0x28, 0x29, 0x2A, 0x2D, 0x2E, 0x30, 0x3D, 0x3E, 0x3F};
    constexpr std::array<uint32_t, 10> kLimits{0,          0xFFFFFFFF, 0x7FFFFFFF, 0x80000000,
                                               0x7FFF7FFF, 0x80008000, 0x00001000, 0x55555555,
                                               0xAAAAAAAA, 0x10001000};
    uint32_t seed = 1;
    const auto next = [&] {
        seed = seed * 1103515245 + 12345;
        return seed >> 16;
    };
    Gte gte;
    std::vector<uint8_t> results;
    for (uint32_t round = 0; round < 64; ++round) {
        for (const uint32_t command : kCommands) {
            for (uint32_t i = 0; i < 64; ++i) {
                const uint32_t random = (next() << 16) ^ next();
                const uint32_t value = next() % 3 == 0 ? kLimits[next() % kLimits.size()] : random;
                i < 32 ? gte.writeData(i, value) : gte.writeControl(i - 32, value);
            }
            const uint32_t fields = (next() & 0x3F) << 13;
            gte.execute(command | fields | ((round & 1) != 0 ? kShift : 0) |
                        ((round & 2) != 0 ? kPositive : 0));
            for (uint32_t i = 0; i < 64; ++i) {
                const uint32_t value = i < 32 ? gte.readData(i) : gte.readControl(i - 32);
                for (uint32_t shift = 0; shift < 32; shift += 8) {
                    results.push_back(static_cast<uint8_t>(value >> shift));
                }
            }
        }
    }
    EXPECT_EQ(emu::crc32(results), 0x36CD806DU);
}

} // namespace
