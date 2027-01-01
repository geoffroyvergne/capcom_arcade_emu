#pragma once

#include "common/control_map.hpp"
#include "common/rom_loader.hpp"
#include "machines/zn2/zn2_serial.hpp"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string_view>
#include <vector>

namespace emu::zn2 {

// Game of the Capcom ZN-2 board.
struct Game {
    std::string_view name;   // MAME set name
    std::string_view parent; // set with the files that this one does not repeat, or empty
    std::string_view title;
    std::span<const ControlBit> controls; // ports: player 1, player 2, service, system
    std::span<const ControlBit> kicks;    // players 3 and 4, then the harness for the kicks
    RomRegion region;       // country, and the settings that depend on it
    RomRegion program;      // code and graphics
    RomRegion soundProgram; // Z80: 32 KB at 0, banks from $10000
    RomRegion soundSamples; // 8-bit PCM
    RomRegion key;          // of the security chip on the game board
};

std::span<const Game> games();
const Game* findGame(std::string_view name); // null if unknown

// Files of the main board, the same for every game: MAME's set coh3002c.
inline constexpr std::string_view kBoardSet = "coh3002c";
const RomRegion& biosRom();
const RomRegion& boardKeyRom();

struct RomSet {
    std::vector<uint8_t> bios{};
    SecurityChip::Key boardKey{};
    std::vector<uint8_t> region{};
    std::vector<uint8_t> program{};
    std::vector<uint8_t> soundProgram{};
    std::vector<uint8_t> soundSamples{};
    SecurityChip::Key gameKey{};
};

// Loads the ROMs from `romPath`: the set itself (ZIP archive or directory), or a directory
// containing <name>.zip or <name>/. The files of the main board can be in the set, or in any
// other ZN-2 set of the same directory. Throws RomLoadError if files are missing.
RomSet loadRoms(const Game& game, const std::filesystem::path& romPath);
RomSet loadRoms(const Game& game, const RomLoader& loader);

} // namespace emu::zn2
