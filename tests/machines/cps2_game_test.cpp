#include "machines/cps2/cps2_crypt.hpp"
#include "machines/cps2/cps2_game.hpp"

#include <gtest/gtest.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace emu::cps2 {
namespace {

namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;

uint32_t wordAt(const Bytes& bytes, std::size_t index) {
    return (uint32_t{bytes.at(index * 2)} << 8) | bytes.at(index * 2 + 1);
}

// --- Cipher ---

// The inverse of parseKey(), from the ten words that MAME decodes.
Bytes keyFile(const std::array<uint16_t, 10>& words) {
    Bytes file(CryptKey::kFileSize);
    for (uint32_t i = 0; i < 160; ++i) {
        if (((words[i / 16] >> (15 - i % 16)) & 1) != 0) {
            const uint32_t bit = (317 - i) % 160;
            file[bit / 8] = static_cast<uint8_t>(file[bit / 8] | (0x80U >> (bit % 8)));
        }
    }
    return file;
}

Bytes sampleKeyFile() {
    Bytes file(CryptKey::kFileSize);
    for (uint32_t i = 0; i < file.size(); ++i) {
        file[i] = static_cast<uint8_t>(i * 0x1D + 0x53);
    }
    return file;
}

Bytes sampleProgram(uint32_t words) {
    Bytes program;
    for (uint32_t i = 0; i < words; ++i) {
        const uint32_t word = i * 0x9E37 + 0x1234;
        program.push_back(static_cast<uint8_t>(word >> 8));
        program.push_back(static_cast<uint8_t>(word));
    }
    return program;
}

// The expected values were computed by MAME's own code.
TEST(Cps2Crypt, MatchesMame) {
    const CryptKey key = parseKey(sampleKeyFile());
    EXPECT_EQ(key.master[0], 0x7AE80B11U);
    EXPECT_EQ(key.master[1], 0x825CCFD5U);
    EXPECT_EQ(key.firstWord, 0U);
    EXPECT_EQ(key.lastWord, 0x35C000U / 2);

    const Bytes result = decryptProgram(sampleProgram(0x20000), key);
    EXPECT_EQ(wordAt(result, 0x00000), 0x490EU);
    EXPECT_EQ(wordAt(result, 0x00001), 0xBD5AU);
    EXPECT_EQ(wordAt(result, 0x00002), 0x5B36U);
    EXPECT_EQ(wordAt(result, 0x01234), 0xA54BU);
    EXPECT_EQ(wordAt(result, 0x08000), 0xD813U);
    EXPECT_EQ(wordAt(result, 0x0FFFF), 0xD177U);
    EXPECT_EQ(wordAt(result, 0x10000), 0x490EU); // the key repeats every 64K words
}

TEST(Cps2Crypt, KeepsWordsOutsideEncryptedRange) {
    const CryptKey key = parseKey(keyFile({0x1234, 0x5678, 0x9ABC, 0xDEF0, 0, 0, 0, 0, 0, 0x03FF}));
    EXPECT_EQ(key.master[0], 0x12345678U);
    EXPECT_EQ(key.master[1], 0x9ABCDEF0U);
    ASSERT_EQ(key.lastWord, 0x2000U);

    const Bytes program = sampleProgram(0x4000);
    const Bytes result = decryptProgram(program, key);
    std::size_t changed = 0;
    for (std::size_t i = 0; i <= 0x2000; ++i) {
        changed += wordAt(result, i) != wordAt(program, i) ? 1 : 0;
    }
    EXPECT_GT(changed, 0x1FF0U);
    EXPECT_TRUE(std::equal(program.begin() + 0x4002, program.end(), result.begin() + 0x4002));
}

TEST(Cps2Crypt, DeadBoardIsNotEncrypted) {
    const Bytes program = sampleProgram(0x1000);
    EXPECT_EQ(decryptProgram(program, parseKey(Bytes(20, 0xFF))), program);
}

TEST(Cps2Crypt, RejectsBadSizes) {
    EXPECT_THROW(parseKey(Bytes(19)), std::invalid_argument);
    EXPECT_THROW(decryptProgram(Bytes(3), CryptKey{}), std::invalid_argument);
}

// --- Game data ---

TEST(Cps2Game, EveryGameIsFullyDescribed) {
    EXPECT_EQ(games().size(), 323U);
    for (const Game& game : games()) {
        EXPECT_FALSE(game.program.files.empty()) << game.name;
        EXPECT_FALSE(game.soundProgram.files.empty()) << game.name;
        EXPECT_FALSE(game.soundSamples.files.empty()) << game.name;
        EXPECT_FALSE(game.controls.empty()) << game.name;
        EXPECT_EQ(game.graphics.size % 0x200000, 0U) << game.name;
        EXPECT_EQ(game.key.size, CryptKey::kFileSize) << game.name;
        EXPECT_EQ(findGame(game.name), &game);
    }
    EXPECT_EQ(findGame("sf2"), nullptr); // CPS-1
}

TEST(Cps2Game, ScrollTilesAreInSecondHalfOfGraphics) {
    const cps1::GfxMapper mapper = gfxMapper();
    EXPECT_EQ(mapper.map(cps1::Layer::Scroll1, 0x0001), 0x20001U);
    EXPECT_EQ(mapper.map(cps1::Layer::Scroll2, 0xFFFF), 0x3FFFEU);
    EXPECT_EQ(mapper.map(cps1::Layer::Scroll3, 0x3FFF), 0x3FFF8U);
}

TEST(Cps2Game, UnshuffleSeparatesEvenAndOddWords) {
    constexpr std::size_t kBank = 0x200000;
    Bytes graphics(2 * kBank);
    const auto numberAt = [&](std::size_t word) {
        return graphics[word * 8] | (uint32_t{graphics[word * 8 + 7]} << 8) |
               (uint32_t{graphics[word * 8 + 3]} << 16);
    };
    for (std::size_t word = 0; word < graphics.size() / 8; ++word) {
        graphics[word * 8] = static_cast<uint8_t>(word);
        graphics[word * 8 + 7] = static_cast<uint8_t>(word >> 8);
        graphics[word * 8 + 3] = static_cast<uint8_t>(word >> 16);
    }
    unshuffleGraphics(graphics);
    for (const std::size_t bank : {0x00000U, 0x40000U}) {
        for (const std::size_t i : {0x00000U, 0x00001U, 0x12345U, 0x1FFFFU}) {
            EXPECT_EQ(numberAt(bank + i), bank + i * 2);
            EXPECT_EQ(numberAt(bank + 0x20000 + i), bank + i * 2 + 1);
        }
    }
    EXPECT_THROW(unshuffleGraphics(std::span(graphics).first(kBank / 2)), std::invalid_argument);
}

// A small set, on disk.
class Cps2RomSetTest : public ::testing::Test {
protected:
    Cps2RomSetTest() {
        folder = fs::path(::testing::TempDir()) /
                 ("cps2_" + std::string(
                                ::testing::UnitTest::GetInstance()->current_test_info()->name()));
        fs::remove_all(folder);
        fs::create_directories(folder / "small");

        Bytes swapped = program;
        for (std::size_t i = 0; i < swapped.size(); i += 2) {
            std::swap(swapped[i], swapped[i + 1]);
        }
        Bytes graphics(0x200000);
        graphics[8] = 0xAB; // second 64-bit word
        game.name = "small";
        add(game.program, "small.03", swapped, rom_layout::kWordSwap);
        add(game.key, "small.key", sampleKeyFile());
        add(game.graphics, "small.13m", graphics);
        add(game.soundProgram, "small.01", {1, 2, 3});
        add(game.soundSamples, "small.11m", {4, 5, 6, 7}, rom_layout::kWordSwap);
    }
    ~Cps2RomSetTest() override { fs::remove_all(folder); }

    void add(RomRegion& region, const std::string& name, const Bytes& data,
             const RomLayout& layout = {}) {
        const auto size = static_cast<uint32_t>(data.size());
        region = {size, {{name, size, crc32(data), {{0, layout}}}}};
        std::ofstream(folder / "small" / name, std::ios::binary)
            .write(reinterpret_cast<const char*>(data.data()),
                   static_cast<std::streamsize>(data.size()));
    }

    fs::path folder;
    Bytes program = sampleProgram(8);
    Game game;
};

TEST_F(Cps2RomSetTest, LoadsAndDecodesEverything) {
    const RomSet roms = loadRoms(game, folder);
    EXPECT_EQ(roms.program, program); // data accesses see the encrypted ROM
    EXPECT_EQ(wordAt(roms.instructions, 0), 0x490EU);
    EXPECT_EQ(wordAt(roms.instructions, 2), 0x5B36U);
    EXPECT_EQ(roms.graphics.at(0x100000), 0xAB);
    EXPECT_EQ(roms.soundProgram, (Bytes{1, 2, 3}));
    EXPECT_EQ(roms.soundSamples, (Bytes{5, 4, 7, 6}));
}

TEST_F(Cps2RomSetTest, ReportsMissingKey) {
    fs::remove(folder / "small" / "small.key");
    try {
        loadRoms(game, folder);
        FAIL() << "no error";
    } catch (const RomLoadError& error) {
        ASSERT_EQ(error.problems().size(), 1U);
        EXPECT_EQ(error.problems()[0].file, "small.key");
        EXPECT_EQ(error.problems()[0].kind, RomProblem::Kind::Missing);
    }
}

} // namespace
} // namespace emu::cps2
