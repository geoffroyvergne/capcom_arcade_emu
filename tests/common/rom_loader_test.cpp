#include "common/rom_loader.hpp"

#include <gtest/gtest.h>
#include <miniz.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <random>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace emu {
namespace {

namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;
using Files = std::vector<std::pair<std::string, Bytes>>;
using Kind = RomProblem::Kind;

RomFile romFile(const std::string& name, const Bytes& data, std::vector<RomSegment> segments) {
    return {name, static_cast<uint32_t>(data.size()), crc32(data), std::move(segments)};
}

// --- CRC32 ---

TEST(Crc32, MatchesStandardCheckValue) {
    const std::string text = "123456789";
    EXPECT_EQ(crc32(Bytes(text.begin(), text.end())), 0xCBF43926U);
    EXPECT_EQ(crc32({}), 0U);
}

// --- Layouts ---

TEST(PlaceRom, InterleavesEvenAndOddChips) {
    Bytes region(8);
    placeRom(Bytes{0x00, 0x02, 0x04, 0x06}, region, 0, rom_layout::kInterleaved16);
    placeRom(Bytes{0x01, 0x03, 0x05, 0x07}, region, 1, rom_layout::kInterleaved16);
    EXPECT_EQ(region, (Bytes{0, 1, 2, 3, 4, 5, 6, 7}));
}

TEST(PlaceRom, SwapsBytesOfEachWord) {
    Bytes region(4);
    placeRom(Bytes{0x34, 0x12, 0x78, 0x56}, region, 0, rom_layout::kWordSwap);
    EXPECT_EQ(region, (Bytes{0x12, 0x34, 0x56, 0x78}));
}

TEST(PlaceRom, InterleavesFourByteWideChips) {
    Bytes region(8);
    for (uint8_t chip = 0; chip < 4; ++chip) {
        const Bytes rom{chip, static_cast<uint8_t>(chip + 4)};
        placeRom(rom, region, chip, rom_layout::kInterleaved32);
    }
    EXPECT_EQ(region, (Bytes{0, 1, 2, 3, 4, 5, 6, 7}));
}

TEST(PlaceRom, InterleavesEightByteWideChips) {
    Bytes region(16);
    for (uint8_t chip = 0; chip < 8; ++chip) {
        const Bytes rom{chip, static_cast<uint8_t>(chip + 8)};
        placeRom(rom, region, chip, rom_layout::kInterleaved64);
    }
    Bytes expected(16);
    std::iota(expected.begin(), expected.end(), uint8_t{0});
    EXPECT_EQ(region, expected);
}

TEST(PlaceRom, InterleavesFourWordWideGraphicsChips) {
    Bytes region(16);
    for (uint8_t chip = 0; chip < 4; ++chip) {
        const auto first = static_cast<uint8_t>(chip * 2);
        const Bytes rom{first, static_cast<uint8_t>(first + 1), static_cast<uint8_t>(first + 8),
                        static_cast<uint8_t>(first + 9)};
        placeRom(rom, region, first, rom_layout::kInterleaved64Words);
    }
    Bytes expected(16);
    std::iota(expected.begin(), expected.end(), uint8_t{0});
    EXPECT_EQ(region, expected);
}

TEST(PlaceRom, AcceptsExactFitAndRejectsOverflow) {
    Bytes region(4, 0xEE);
    EXPECT_NO_THROW(placeRom(Bytes{1, 2}, region, 1, rom_layout::kInterleaved16));
    EXPECT_EQ(region, (Bytes{0xEE, 1, 0xEE, 2}));
    EXPECT_THROW(placeRom(Bytes{1, 2}, region, 2, rom_layout::kInterleaved16),
                 std::invalid_argument);
    EXPECT_THROW(placeRom(Bytes{1}, region, 0xFFFFFFFF, rom_layout::kContiguous),
                 std::invalid_argument);
    EXPECT_EQ(region, (Bytes{0xEE, 1, 0xEE, 2}));
}

TEST(PlaceRom, RejectsPartialUnits) {
    Bytes region(8);
    EXPECT_THROW(placeRom(Bytes{1, 2, 3}, region, 0, rom_layout::kWordSwap),
                 std::invalid_argument);
    EXPECT_THROW(placeRom(Bytes{1}, region, 0, RomLayout{0, 0, false}), std::invalid_argument);
}

// --- Loading from disk ---

class RomLoaderTest : public ::testing::Test {
protected:
    void SetUp() override {
        // Unique per test and process: ctest may run tests in parallel.
        const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
        std::random_device random;
        root_ = fs::temp_directory_path() /
                ("emu_rom_" + std::string(info->name()) + "_" + std::to_string(random()));
        ASSERT_TRUE(fs::create_directory(root_));
    }
    void TearDown() override {
        std::error_code ignored;
        fs::remove_all(root_, ignored);
    }

    fs::path makeDirectory(const std::string& name, const Files& files) {
        const fs::path path = root_ / name;
        fs::create_directory(path);
        for (const auto& [fileName, data] : files) {
            writeFile(path / fileName, data);
        }
        return path;
    }

    fs::path makeZip(const std::string& name, const Files& files,
                     mz_uint level = MZ_BEST_COMPRESSION) {
        const fs::path path = root_ / name;
        for (const auto& [fileName, data] : files) {
            EXPECT_TRUE(mz_zip_add_mem_to_archive_file_in_place(path.string().c_str(),
                                                                fileName.c_str(), data.data(),
                                                                data.size(), nullptr, 0, level));
        }
        return path;
    }

    static void writeFile(const fs::path& path, const Bytes& data) {
        std::ofstream stream(path, std::ios::binary);
        stream.write(reinterpret_cast<const char*>(data.data()),
                     static_cast<std::streamsize>(data.size()));
        ASSERT_TRUE(stream.good());
    }

    static RomLoader loaderFor(const std::vector<fs::path>& paths) {
        RomLoader loader;
        for (const fs::path& path : paths) {
            loader.addSource(path);
        }
        return loader;
    }

    static std::vector<RomProblem> problemsOf(const RomLoader& loader, const RomRegion& region) {
        try {
            loader.loadRegion(region);
        } catch (const RomLoadError& error) {
            return error.problems();
        }
        ADD_FAILURE() << "loadRegion() did not throw RomLoadError";
        return {};
    }

    fs::path root_;
    const Bytes even_{0x10, 0x30, 0x50, 0x70};
    const Bytes odd_{0x21, 0x41, 0x61, 0x81};
    const RomRegion pair_{8,
                          {romFile("prg.even", even_, {{0, rom_layout::kInterleaved16}}),
                           romFile("prg.odd", odd_, {{1, rom_layout::kInterleaved16}})}};
    const Bytes interleaved_{0x10, 0x21, 0x30, 0x41, 0x50, 0x61, 0x70, 0x81};
};

TEST_F(RomLoaderTest, LoadsInterleavedPairFromDirectory) {
    const auto loader = loaderFor({makeDirectory("set", {{"prg.even", even_}, {"prg.odd", odd_}})});
    EXPECT_EQ(loader.loadRegion(pair_), interleaved_);
}

TEST_F(RomLoaderTest, LoadsInterleavedPairFromZip) {
    const auto loader = loaderFor({makeZip("set.zip", {{"prg.even", even_}, {"prg.odd", odd_}})});
    EXPECT_EQ(loader.loadRegion(pair_), interleaved_);
}

TEST_F(RomLoaderTest, LoadsCompressedRom) {
    const Bytes rom(0x20000, 0x5A);
    const fs::path zip = makeZip("set.zip", {{"big.bin", rom}});
    ASSERT_LT(fs::file_size(zip), rom.size());
    const RomRegion region{0x20000, {romFile("big.bin", rom, {{0}})}};
    EXPECT_EQ(loaderFor({zip}).loadRegion(region), rom);
}

TEST_F(RomLoaderTest, SplitsFileIntoSegmentsAndFillsGaps) {
    const Bytes rom{1, 2, 3, 4, 5, 6};
    const auto loader = loaderFor({makeDirectory("set", {{"snd", rom}})});
    const RomRegion region{
        8,
        {romFile("snd", rom,
                 {{0, rom_layout::kContiguous, 0, 2}, {4, rom_layout::kWordSwap, 2}})},
        0xFF};
    EXPECT_EQ(loader.loadRegion(region), (Bytes{1, 2, 0xFF, 0xFF, 4, 3, 6, 5}));
}

TEST_F(RomLoaderTest, IgnoresCaseOfNames) {
    const auto directory =
        loaderFor({makeDirectory("set", {{"PRG.EVEN", even_}, {"Prg.Odd", odd_}})});
    EXPECT_EQ(directory.loadRegion(pair_), interleaved_);
    const auto zip = loaderFor({makeZip("set.zip", {{"PRG.EVEN", even_}, {"Prg.Odd", odd_}})});
    EXPECT_EQ(zip.loadRegion(pair_), interleaved_);
}

TEST_F(RomLoaderTest, FindsRenamedZipEntriesByCrc) {
    const auto loader =
        loaderFor({makeZip("set.zip", {{"folder/a.bin", even_}, {"folder/b.bin", odd_}})});
    EXPECT_EQ(loader.loadRegion(pair_), interleaved_);
}

TEST_F(RomLoaderTest, FallsBackToParentSet) {
    Bytes otherVersion = odd_;
    otherVersion[0] ^= 0xFF;
    const fs::path clone = makeZip("clone.zip", {{"prg.even", even_}, {"prg.odd", otherVersion}});
    const fs::path parent = makeDirectory("parent", {{"prg.odd", odd_}});
    EXPECT_EQ(loaderFor({clone, parent}).loadRegion(pair_), interleaved_);
}

TEST_F(RomLoaderTest, FindsRenamedFilesOfDirectoryByCrc) {
    const auto loader = loaderFor({makeDirectory("set", {{"a.bin", odd_}, {"b.bin", even_}})});
    EXPECT_EQ(loader.loadRegion(pair_), interleaved_);
}

TEST_F(RomLoaderTest, ListsContentOfEverySource) {
    const auto loader = loaderFor({makeDirectory("set", {{"a", even_}}), //
                                   makeZip("set.zip", {{"b", odd_}, {"folder/c", Bytes{1}}})});
    auto files = loader.listFiles();
    std::ranges::sort(files);
    std::vector<RomId> expected{{4, crc32(even_)}, {4, crc32(odd_)}, {1, crc32(Bytes{1})}};
    std::ranges::sort(expected);
    EXPECT_EQ(files, expected);
}

TEST_F(RomLoaderTest, FindsParentNextToTheSet) {
    makeZip("parent.zip", {{"prg.odd", odd_}});
    const fs::path clone = makeZip("clone.zip", {{"prg.even", even_}});
    for (const fs::path& path : {clone, root_}) {
        EXPECT_EQ(RomLoader::forSet("clone", path, "parent").loadRegion(pair_), interleaved_);
    }
    EXPECT_EQ(problemsOf(RomLoader::forSet("clone", clone), pair_).size(), 1U);
    // A missing parent is not an error by itself.
    EXPECT_EQ(problemsOf(RomLoader::forSet("clone", clone, "nothing"), pair_).size(), 1U);
}

TEST_F(RomLoaderTest, RejectsWrongCrc) {
    Bytes corrupt = odd_;
    corrupt[2] ^= 0x01; // a single flipped bit
    const Files files{{"prg.even", even_}, {"prg.odd", corrupt}};
    for (const fs::path& path : {makeDirectory("set", files), makeZip("set.zip", files)}) {
        const auto problems = problemsOf(loaderFor({path}), pair_);
        ASSERT_EQ(problems.size(), 1U);
        EXPECT_EQ(problems[0].kind, Kind::WrongCrc);
        EXPECT_EQ(problems[0].file, "prg.odd");
    }
}

TEST_F(RomLoaderTest, RejectsWrongSize) {
    const Files files{{"prg.even", even_}, {"prg.odd", Bytes{1, 2, 3}}};
    for (const fs::path& path : {makeDirectory("set", files), makeZip("set.zip", files)}) {
        const auto problems = problemsOf(loaderFor({path}), pair_);
        ASSERT_EQ(problems.size(), 1U);
        EXPECT_EQ(problems[0].kind, Kind::WrongSize);
    }
}

TEST_F(RomLoaderTest, ReportsAllBadFilesAtOnce) {
    const auto problems = problemsOf(loaderFor({makeDirectory("set", {})}), pair_);
    ASSERT_EQ(problems.size(), 2U);
    EXPECT_EQ(problems[0].kind, Kind::Missing);
    EXPECT_EQ(problems[1].kind, Kind::Missing);
}

TEST_F(RomLoaderTest, ReportsDamagedZipEntry) {
    // Stored uncompressed, so the ROM bytes can be found and altered in the archive.
    const fs::path zip = makeZip("set.zip", {{"prg.even", even_}, {"prg.odd", odd_}},
                                 MZ_NO_COMPRESSION);
    Bytes raw(fs::file_size(zip));
    std::ifstream(zip, std::ios::binary)
        .read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
    const auto position = std::ranges::search(raw, odd_).begin();
    ASSERT_NE(position, raw.end());
    *position ^= 0xFF;
    writeFile(zip, raw);

    const auto problems = problemsOf(loaderFor({zip}), pair_);
    ASSERT_EQ(problems.size(), 1U);
    EXPECT_EQ(problems[0].kind, Kind::Unreadable);
}

TEST_F(RomLoaderTest, RejectsInvalidSources) {
    RomLoader loader;
    EXPECT_THROW(loader.addSource(root_ / "absent.zip"), std::runtime_error);
    writeFile(root_ / "fake.zip", Bytes(100, 0x42));
    EXPECT_THROW(loader.addSource(root_ / "fake.zip"), std::runtime_error);
}

TEST_F(RomLoaderTest, RejectsInconsistentDefinitions) {
    const auto loader = loaderFor({makeDirectory("set", {{"prg.even", even_}})});
    const auto load = [&](std::vector<RomSegment> segments) {
        loader.loadRegion({8, {romFile("prg.even", even_, std::move(segments))}});
    };
    EXPECT_THROW(load({}), std::invalid_argument);
    EXPECT_THROW(load({{6}}), std::invalid_argument);                              // region
    EXPECT_THROW(load({{0, rom_layout::kContiguous, 2, 3}}), std::invalid_argument); // file
}

} // namespace
} // namespace emu
