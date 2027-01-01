#include "machines/cps2/cps2_game.hpp"

#include "machines/cps2/cps2_crypt.hpp"
#include "machines/cps2/cps2_game_table.hpp"

#include <algorithm>
#include <stdexcept>

namespace emu::cps2 {
namespace {

std::vector<Game> makeGames() {
    using namespace game_table;
    std::vector<Game> list;
    list.reserve(std::size(kGames));
    for (const GameRow& row : kGames) {
        const auto region = [](int32_t index) { return makeRegion(kRegions, kRows, index); };
        list.push_back({row.name, row.parent, row.title, row.rotation, row.isPhoenix,
                        kControls[row.controls], region(row.program), region(row.key),
                        region(row.graphics), region(row.soundProgram), region(row.soundSamples)});
    }
    return list;
}

} // namespace

cps1::GfxMapper gfxMapper() {
    using cps1::Layer;
    return {{0x20000, 0x20000},
            {{Layer::Scroll1, 0, 0x1FFFF, 1},
             {Layer::Scroll2, 0, 0x1FFFF, 1},
             {Layer::Scroll3, 0, 0x1FFFF, 1}}};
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

void unshuffleGraphics(std::span<uint8_t> graphics) {
    constexpr std::size_t kBankSize = 0x200000;
    constexpr std::size_t kWordBytes = 8;
    constexpr std::size_t kHalf = kBankSize / 2;
    if (graphics.size() % kBankSize != 0) {
        throw std::invalid_argument("CPS-2 graphics are not a multiple of 2 MB");
    }
    std::vector<uint8_t> shuffled(kBankSize);
    for (std::size_t start = 0; start < graphics.size(); start += kBankSize) {
        // Even words go to the first half, odd words to the second one.
        const auto bank = graphics.subspan(start, kBankSize);
        std::ranges::copy(bank, shuffled.begin());
        for (std::size_t at = 0; at < kHalf; at += kWordBytes) {
            const auto pair = std::span(shuffled).subspan(at * 2, 2 * kWordBytes);
            std::ranges::copy(pair.first(kWordBytes), bank.subspan(at).begin());
            std::ranges::copy(pair.last(kWordBytes), bank.subspan(kHalf + at).begin());
        }
    }
}

RomSet loadRoms(const Game& game, const std::filesystem::path& romPath) {
    return loadRoms(game, RomLoader::forSet(game.name, romPath, game.parent));
}

RomSet loadRoms(const Game& game, const RomLoader& loader) {
    RomSet roms;
    roms.program = loader.loadRegion(game.program);
    roms.instructions = decryptProgram(roms.program, parseKey(loader.loadRegion(game.key)));
    roms.graphics = loader.loadRegion(game.graphics);
    unshuffleGraphics(roms.graphics);
    roms.soundProgram = loader.loadRegion(game.soundProgram);
    roms.soundSamples = loader.loadRegion(game.soundSamples);
    return roms;
}

} // namespace emu::cps2
