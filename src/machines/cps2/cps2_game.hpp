#pragma once

#include "common/control_map.hpp"
#include "common/rom_loader.hpp"
#include "machines/cps1/cps1_game.hpp"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string_view>
#include <vector>

namespace emu::cps2 {

// Every CPS-2 board has the same CPS-B chip, version 21, with its registers in the default
// order. Its ID is not checked by games.
inline constexpr cps1::CpsBLayout kCpsBLayout{
    .factor1 = 0x00,
    .factor2 = 0x02,
    .productLow = 0x04,
    .productHigh = 0x06,
    .layerControl = 0x26,
    .scrollEnable = {0x02, 0x04, 0x08},
    .priorityMasks = {0x28, 0x2A, 0x2C, 0x2E},
    .paletteControl = 0x30,
};

// Scroll layers find their tiles in the second 8 MB of the graphics ROM. Sprites have codes
// for the whole ROM and do not use the mapper.
cps1::GfxMapper gfxMapper();

struct Game {
    std::string_view name;   // MAME set name
    std::string_view parent; // set with the files that this one does not repeat, or empty
    std::string_view title;
    uint32_t rotation = 0; // of the monitor, in degrees clockwise
    // Board modified to work without its battery: the sprite registers are also at $FFFFF0.
    bool isPhoenix = false;
    std::span<const ControlBit> controls; // ports 0-2 are at $804000, $804010 and $804020
    RomRegion program; // instructions are encrypted
    RomRegion key;     // MAME .key file
    RomRegion graphics;
    RomRegion soundProgram; // Z80: 32 KB at 0, banks from $10000
    RomRegion soundSamples; // 8-bit PCM
};

std::span<const Game> games();
const Game* findGame(std::string_view name); // null if unknown

// ROMs of a game, decoded.
struct RomSet {
    std::vector<uint8_t> program{};      // as read by data accesses
    std::vector<uint8_t> instructions{}; // as read by instruction fetches
    std::vector<uint8_t> graphics{};
    std::vector<uint8_t> soundProgram{};
    std::vector<uint8_t> soundSamples{};
};

// Undoes the wiring of the graphics ROM boards, which shuffles the 64-bit words of each
// 2 MB. Throws std::invalid_argument if the size is not a multiple of 2 MB.
void unshuffleGraphics(std::span<uint8_t> graphics);

// Loads and decrypts the ROMs from `romPath`: the set itself (ZIP archive or directory), or
// a directory containing <name>.zip or <name>/. Throws RomLoadError if files are missing.
RomSet loadRoms(const Game& game, const std::filesystem::path& romPath);
RomSet loadRoms(const Game& game, const RomLoader& loader);

} // namespace emu::cps2
