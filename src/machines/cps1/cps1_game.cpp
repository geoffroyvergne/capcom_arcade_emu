#include "machines/cps1/cps1_game.hpp"

#include "machines/cps1/cps1_game_table.hpp"

#include <algorithm>

namespace emu::cps1 {
namespace {

std::vector<Game> makeGames() {
    using namespace game_table;
    std::vector<Game> list;
    list.reserve(std::size(kGames));
    for (const GameRow& row : kGames) {
        Game& game = list.emplace_back();
        game.name = row.name;
        game.parent = row.parent;
        game.title = row.title;
        game.board = row.board;
        game.cpuClockHz = row.cpuClockMHz * 1'000'000;
        game.rotation = row.rotation;
        game.cpsB = row.cpsB;
        game.cpsBAddress = row.cpsBAddress;
        game.extraPorts = {row.extraPort1, row.extraPort2};
        game.controls = kControls[row.controls];
        game.mirrorsSystemPort = row.mirrorsSystemPort;
        game.starsOffset = row.starsOffset;
        game.soundKey = row.soundKey;
        game.dipSwitches = row.dipSwitches;
        game.program = makeRegion(kRegions, kRows, row.program);
        game.graphics = makeRegion(kRegions, kRows, row.graphics);
        game.soundProgram = makeRegion(kRegions, kRows, row.soundProgram);
        game.soundSamples = makeRegion(kRegions, kRows, row.soundSamples);
        const auto ranges = row.mapper->ranges;
        game.gfxMapper = {row.mapper->bankSizes, {ranges.begin(), ranges.end()}};
    }
    return list;
}

} // namespace

std::optional<uint32_t> GfxMapper::map(Layer layer, uint32_t code) const {
    constexpr std::array<uint32_t, 4> kTileUnits{2, 1, 2, 8}; // 16x16, 8x8, 16x16, 32x32
    const uint32_t unit = code * kTileUnits[static_cast<std::size_t>(layer)];
    for (const Range& range : ranges) {
        if (range.layer == layer && unit >= range.first && unit <= range.last) {
            uint32_t bankStart = 0;
            for (std::size_t bank = 0; bank < range.bank; ++bank) {
                bankStart += bankSizes[bank];
            }
            return bankStart + (unit & (bankSizes[range.bank] - 1));
        }
    }
    return std::nullopt;
}

std::span<const Game> games() {
    static const std::vector<Game> list = makeGames();
    return list;
}

const Game* findGame(std::string_view name) {
    const auto list = games();
    const auto found = std::ranges::find(list, name, &Game::name);
    return found == list.end() ? nullptr : &*found;
}

RomSet loadRoms(const Game& game, const std::filesystem::path& romPath) {
    return loadRoms(game, RomLoader::forSet(game.name, romPath, game.parent));
}

RomSet loadRoms(const Game& game, const RomLoader& loader) {
    return {loader.loadRegion(game.program), loader.loadRegion(game.graphics),
            loader.loadRegion(game.soundProgram), loader.loadRegion(game.soundSamples)};
}

} // namespace emu::cps1
