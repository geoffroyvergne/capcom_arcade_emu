#include "machines/zn2/zn2_game.hpp"

#include "machines/zn2/zn2_game_table.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

namespace emu::zn2 {
namespace {

std::vector<Game> makeGames() {
    using namespace game_table;
    std::vector<Game> list;
    list.reserve(std::size(kGames));
    for (const GameRow& row : kGames) {
        const auto region = [](int32_t index) { return makeRegion(kRegions, kRows, index); };
        list.push_back({row.name, row.parent, row.title, kControls[row.controls],
                        kControls[row.kicks], region(row.region), region(row.program),
                        region(row.soundProgram), region(row.soundSamples), region(row.key)});
    }
    return list;
}

RomRegion singleFile(const char* name, uint32_t size, uint32_t crc) {
    return {size, {{name, size, crc, {{}}}}};
}

// Adds every set that can have the files of the main board.
void addNeighbors(RomLoader& loader, const std::filesystem::path& folder) {
    const auto add = [&](std::string_view name) {
        for (const auto& path : {folder / (std::string(name) + ".zip"), folder / name}) {
            std::error_code error;
            if (std::filesystem::exists(path, error)) {
                try {
                    loader.addSource(path);
                } catch (const std::runtime_error&) {
                    // A damaged set of another game does not matter.
                }
            }
        }
    };
    add(kBoardSet);
    for (const Game& game : games()) {
        add(game.name);
    }
}

} // namespace

std::span<const Game> games() {
    static const std::vector<Game> list = makeGames();
    return list;
}

const Game* findGame(std::string_view name) {
    const auto list = games();
    const auto found = std::ranges::find(list, name, &Game::name);
    return found == list.end() ? nullptr : &*found;
}

const RomRegion& biosRom() {
    static const RomRegion region = singleFile("m534002c-59.ic353", 0x80000, 0xE860EA8B);
    return region;
}

const RomRegion& boardKeyRom() {
    static const RomRegion region =
        singleFile("cp10.ic652", SecurityChip::kKeySize, 0x7808FCEF);
    return region;
}

RomSet loadRoms(const Game& game, const std::filesystem::path& romPath) {
    RomLoader loader = RomLoader::forSet(game.name, romPath, game.parent);
    addNeighbors(loader, romPath);
    addNeighbors(loader, std::filesystem::absolute(romPath / "").parent_path().parent_path());
    try {
        return loadRoms(game, loader);
    } catch (const RomLoadError& error) {
        const auto isMissing = [&](const RomRegion& region) {
            return std::ranges::find(error.problems(), region.files.front().name,
                                     &RomProblem::file) != error.problems().end();
        };
        if (!isMissing(biosRom()) && !isMissing(boardKeyRom())) {
            throw;
        }
        const std::string set(kBoardSet);
        throw std::runtime_error(std::string(error.what()) + "\n" + biosRom().files.front().name +
                                 " and " + boardKeyRom().files.front().name +
                                 " belong to the main board, which every ZN-2 game needs. They "
                                 "are in MAME's set " + set + ": put " + set +
                                 ".zip next to the game.");
    }
}

RomSet loadRoms(const Game& game, const RomLoader& loader) {
    std::vector<RomProblem> problems;
    const auto load = [&](const RomRegion& region) -> std::vector<uint8_t> {
        try {
            return loader.loadRegion(region);
        } catch (const RomLoadError& error) {
            problems.insert(problems.end(), error.problems().begin(), error.problems().end());
            return {};
        }
    };
    const auto loadKey = [&](const RomRegion& region) {
        SecurityChip::Key key{};
        std::ranges::copy(load(region), key.begin());
        return key;
    };
    RomSet roms;
    roms.bios = load(biosRom());
    roms.boardKey = loadKey(boardKeyRom());
    roms.region = load(game.region);
    roms.program = load(game.program);
    roms.soundProgram = load(game.soundProgram);
    roms.soundSamples = load(game.soundSamples);
    roms.gameKey = loadKey(game.key);
    if (!problems.empty()) {
        throw RomLoadError(std::move(problems));
    }
    return roms;
}

} // namespace emu::zn2
