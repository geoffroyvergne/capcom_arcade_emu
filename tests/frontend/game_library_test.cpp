#include "frontend/game_library.hpp"

#include "machines/cps1/cps1_game.hpp"
#include "machines/zn2/zn2_game.hpp"

#include <gtest/gtest.h>
#include <miniz.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace emu::frontend {
namespace {

namespace fs = std::filesystem;

// Data with the size and the CRC-32 of a real ROM, which is all that identifies it.
std::vector<uint8_t> fakeRom(const RomId& id) {
    std::vector<uint8_t> data(id.size);
    // Start from the wanted result and go back over the last 4 bytes, which are free.
    uint32_t wanted = ~id.crc32;
    for (int bit = 0; bit < 32; ++bit) {
        const bool isOdd = (wanted & 0x80000000U) != 0;
        wanted = isOdd ? (wanted ^ 0xEDB88320U) << 1 | 1U : wanted << 1;
    }
    wanted ^= ~crc32(std::span(data).first(data.size() - 4));
    for (std::size_t i = 0; i < 4; ++i) {
        data[data.size() - 4 + i] = static_cast<uint8_t>(wanted >> (i * 8));
    }
    return data;
}

class GameLibraryTest : public ::testing::Test {
protected:
    void SetUp() override {
        std::random_device random;
        root_ = fs::temp_directory_path() / ("emu library " + std::to_string(random()));
        ASSERT_TRUE(fs::create_directory(root_));
    }
    void TearDown() override {
        std::error_code ignored;
        fs::remove_all(root_, ignored);
    }

    // Archive with the ROMs of a game accepted by `isIncluded`, under other names.
    fs::path makeSet(const std::string& fileName, std::string_view game,
                     const std::function<bool(const RomId&)>& isIncluded) {
        const fs::path path = root_ / fileName;
        int index = 0;
        for (const RomId& id : findGame(game)->files) {
            if (isIncluded(id)) {
                const auto data = fakeRom(id);
                EXPECT_EQ(crc32(data), id.crc32);
                const std::string name = "rom " + std::to_string(index++);
                EXPECT_TRUE(mz_zip_add_mem_to_archive_file_in_place(
                    path.string().c_str(), name.c_str(), data.data(), data.size(), nullptr, 0,
                    MZ_BEST_SPEED));
            }
        }
        return path;
    }
    static bool all(const RomId&) { return true; }
    static bool isIn(std::string_view game, const RomId& id) {
        const auto& files = findGame(game)->files;
        return std::ranges::binary_search(files, id);
    }

    fs::path writeText(const std::string& fileName, const std::string& text) {
        std::ofstream(root_ / fileName, std::ios::binary) << text;
        return root_ / fileName;
    }
    static std::string errorFor(const fs::path& path) {
        try {
            identifyGame(path);
        } catch (const std::runtime_error& error) {
            return error.what();
        }
        return {};
    }

    fs::path root_;
};

TEST(GameLibrary, HasEveryBoard) {
    std::set<std::string_view> names;
    for (const GameEntry& game : allGames()) {
        EXPECT_TRUE(names.insert(game.name).second) << game.name;
        EXPECT_EQ(findGame(game.name), &game);
        EXPECT_FALSE(game.files.empty()) << game.name;
        if (!game.parent.empty()) {
            ASSERT_NE(findGame(game.parent), nullptr) << game.name;
            EXPECT_EQ(findGame(game.parent)->parent, "") << game.name;
        }
    }
    EXPECT_EQ(findGame("ghouls")->board, Board::Cps1);
    EXPECT_EQ(findGame("sfa3")->board, Board::Cps2);
    EXPECT_EQ(findGame("strider2")->board, Board::Zn2);
    EXPECT_EQ(findGame("nothing"), nullptr);
}

TEST_F(GameLibraryTest, RecognizesContentWhateverTheName) {
    const fs::path path = makeSet("My Game (1).ZIP", "ghouls", all);
    EXPECT_EQ(identifyGame(path).name, "ghouls");
    // The files load from there too.
    const cps1::Game& game = *cps1::findGame("ghouls");
    EXPECT_EQ(cps1::loadRoms(game, RomLoader::forSet(game.name, path)).program.size(),
              game.program.size);
    // The content also wins over the name of another game.
    fs::rename(path, root_ / "sf2.zip");
    EXPECT_EQ(identifyGame(root_ / "sf2.zip").name, "ghouls");
}

TEST_F(GameLibraryTest, VariantUsesFilesOfItsOriginal) {
    // As distributed: only the files that are not in the original set.
    const fs::path variant = makeSet("renamed.zip", "ghoulsu", [](const RomId& id) {
        return !isIn("ghouls", id);
    });
    EXPECT_EQ(findGame("ghoulsu")->parent, "ghouls");
    EXPECT_EQ(identifyGame(variant).name, "ghoulsu");
    makeSet("ghouls.zip", "ghouls", all);
    EXPECT_EQ(identifyGame(variant).name, "ghoulsu");
    EXPECT_EQ(identifyGame(root_ / "ghouls.zip").name, "ghouls");
}

// The set of another game nearby can have every file of a variant.
TEST_F(GameLibraryTest, NeighborsDoNotChangeTheGame) {
    const RomId missing = findGame("tgmj")->files.front();
    const fs::path path =
        makeSet("tgmj.zip", "tgmj", [&](const RomId& id) { return id != missing; });
    const RomId shared = findGame("rvschoolu")->files.back();
    ASSERT_TRUE(isIn("rvschool", shared));
    const auto data = fakeRom(shared);
    ASSERT_TRUE(mz_zip_add_mem_to_archive_file_in_place(path.string().c_str(), "shared",
                                                        data.data(), data.size(), nullptr, 0,
                                                        MZ_BEST_SPEED));
    makeSet("rvschool.zip", "rvschool", all);
    fs::path merged = root_ / "rvschool.zip";
    for (const RomId& id : findGame("rvschoolu")->files) {
        if (!isIn("rvschool", id)) {
            const auto own = fakeRom(id);
            ASSERT_TRUE(mz_zip_add_mem_to_archive_file_in_place(merged.string().c_str(), "own",
                                                                own.data(), own.size(), nullptr,
                                                                0, MZ_BEST_SPEED));
        }
    }
    EXPECT_EQ(identifyGame(path).name, "tgmj");
}

TEST_F(GameLibraryTest, IncompleteSetGivesTheClosestGame) {
    const RomId missing = findGame("ghouls")->files.front();
    const auto isPresent = [&](const RomId& id) { return id != missing; };
    EXPECT_EQ(identifyGame(makeSet("ghouls.zip", "ghouls", isPresent)).name, "ghouls");
}

// The files of the ZN-2 main board are often in only one of the sets.
TEST_F(GameLibraryTest, Zn2BoardIsSharedByEveryGame) {
    const fs::path path = makeSet("tgmj.zip", "tgmj", all);
    EXPECT_EQ(identifyGame(path).name, "tgmj");
    const zn2::Game& game = *zn2::findGame("tgmj");
    writeText("sfex2.zip", "damaged");
    try {
        zn2::loadRoms(game, path);
        ADD_FAILURE() << "the board is missing";
    } catch (const std::runtime_error& error) {
        EXPECT_NE(std::string(error.what()).find("cp10.ic652"), std::string::npos);
        EXPECT_NE(std::string(error.what()).find("coh3002c.zip"), std::string::npos);
    }
    for (const RomRegion* region : {&zn2::biosRom(), &zn2::boardKeyRom()}) {
        const auto data = fakeRom({region->size, region->files.front().crc32});
        ASSERT_TRUE(mz_zip_add_mem_to_archive_file_in_place(
            (root_ / "strider2.zip").string().c_str(), region->files.front().name.c_str(),
            data.data(), data.size(), nullptr, 0, MZ_BEST_SPEED));
    }
    EXPECT_EQ(zn2::loadRoms(game, path).program.size(), game.program.size);
    EXPECT_EQ(zn2::loadRoms(game, root_).bios.size(), 0x80000U); // the folder of the sets
}

TEST_F(GameLibraryTest, ExplainsWhatIsWrong) {
    EXPECT_NE(errorFor(root_ / "none.zip").find("Cannot find"), std::string::npos);
    EXPECT_NE(errorFor(writeText("ghouls.zip", "<!DOCTYPE html>")).find("web page"),
              std::string::npos);
    EXPECT_NE(errorFor(writeText("text.zip", "hello")).find("not a ZIP archive"),
              std::string::npos);
    EXPECT_NE(errorFor(writeText("empty.zip", "")).find("not a ZIP archive"), std::string::npos);
    EXPECT_FALSE(errorFor(writeText("damaged.zip", "PK, but nothing else")).empty());
    fs::create_directory(root_ / "sf2");
    EXPECT_NE(errorFor(root_ / "sf2" / "").find("sf2 has no ROM"), std::string::npos);
}

} // namespace
} // namespace emu::frontend
