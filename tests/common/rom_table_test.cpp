#include "common/rom_table.hpp"

#include "machines/cps1/cps1_game.hpp"
#include "machines/cps2/cps2_game.hpp"

#include <gtest/gtest.h>

#include <array>
#include <set>
#include <string_view>

namespace emu {
namespace {

TEST(RomTable, RowsWithoutNameContinueTheFile) {
    constexpr std::array kRows{
        RomTableRow{"other", 9, 1, 0, 0, 1, 0},
        RomTableRow{"a", 0x11, 0x30, 0, 0, 0x10, 0},
        RomTableRow{nullptr, 0, 0, 0x20, 0x10, 0x20, 0},
        RomTableRow{"b", 0x22, 0x40, 1, 0, 0x40, 2},
    };
    constexpr std::array kRegions{RomTableRegion{1, 0, 0, 1}, RomTableRegion{0x100, 0xFF, 1, 3}};
    const RomRegion region = makeRegion(kRegions, kRows, 1);
    EXPECT_EQ(region.size, 0x100U);
    EXPECT_EQ(region.fill, 0xFF);
    ASSERT_EQ(region.files.size(), 2U);
    EXPECT_EQ(region.files[0].name, "a");
    EXPECT_EQ(region.files[0].crc32, 0x11U);
    EXPECT_EQ(region.files[0].size, 0x30U);
    ASSERT_EQ(region.files[0].segments.size(), 2U);
    EXPECT_EQ(region.files[0].segments[1].regionOffset, 0x20U);
    EXPECT_EQ(region.files[0].segments[1].fileOffset, 0x10U);
    EXPECT_EQ(region.files[0].segments[1].length, 0x20U);
    ASSERT_EQ(region.files[1].segments.size(), 1U);
    EXPECT_EQ(region.files[1].segments[0].layout.skip, 1U);

    EXPECT_EQ(makeRegion(kRegions, kRows, -1).size, 0U);
}

// Every segment is inside its file and its region, and no two chips are at the same place.
void checkRegion(std::string_view game, const RomRegion& region) {
    std::set<uint32_t> starts;
    for (const RomFile& file : region.files) {
        EXPECT_NE(file.crc32, 0U) << game << ' ' << file.name;
        for (const RomSegment& segment : file.segments) {
            const RomLayout& layout = segment.layout;
            ASSERT_NE(segment.length, 0U) << game << ' ' << file.name;
            EXPECT_LE(segment.fileOffset + segment.length, file.size) << game << ' ' << file.name;
            EXPECT_EQ(segment.length % layout.unitSize, 0U) << game << ' ' << file.name;
            const uint32_t units = segment.length / layout.unitSize;
            EXPECT_LE(segment.regionOffset + (units - 1) * (layout.unitSize + layout.skip) +
                          layout.unitSize,
                      region.size)
                << game << ' ' << file.name;
            const bool isNew = starts.insert(segment.regionOffset).second;
            // This one really has a second chip over the first one.
            EXPECT_TRUE(isNew || game == "ssf2us2") << game << ' ' << file.name;
        }
    }
}

template <typename Game>
void checkGames(std::span<const Game> games) {
    std::set<std::string_view> names;
    for (const Game& game : games) {
        EXPECT_TRUE(names.insert(game.name).second) << game.name;
        EXPECT_GE(game.title.size(), 3U) << game.name;
        EXPECT_TRUE(game.rotation == 0 || game.rotation == 270) << game.name;
        for (const RomRegion* region :
             {&game.program, &game.graphics, &game.soundProgram, &game.soundSamples}) {
            checkRegion(game.name, *region);
        }
    }
}

TEST(RomTable, GameTablesAreConsistent) {
    checkGames(cps1::games());
    checkGames(cps2::games());
}

} // namespace
} // namespace emu
