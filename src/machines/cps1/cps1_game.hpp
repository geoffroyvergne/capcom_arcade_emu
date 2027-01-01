#pragma once

#include "common/control_map.hpp"
#include "common/rom_loader.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace emu::cps1 {

// Numbered as in the CPS-B layer control register. Also the order of the palette pages.
enum class Layer : uint8_t { Object, Scroll1, Scroll2, Scroll3 };

// Where each layer finds its tiles in the graphics ROM, decided by a PAL on the B-board.
// Addresses and sizes are in units of 64 bytes, the space of an 8x8 tile code.
struct GfxMapper {
    static constexpr uint32_t kUnitBytes = 64;

    struct Range {
        Layer layer = Layer::Object;
        uint32_t first = 0;
        uint32_t last = 0;
        uint8_t bank = 0;
    };

    std::array<uint32_t, 4> bankSizes{}; // powers of two
    std::vector<Range> ranges;

    // Unit where a tile starts, or nothing if the layer cannot show this code.
    std::optional<uint32_t> map(Layer layer, uint32_t code) const;
};

// Layout of the CPS-B registers, as byte offsets from $800140. Capcom moved them from
// game to game as a protection, so each CPS-B chip version has its own.
struct CpsBLayout {
    static constexpr uint8_t kNone = 0xFF;

    uint8_t id = kNone; // reads back idValue, checked by games at boot
    uint16_t idValue = 0;
    // Protection: 16 x 16 -> 32 bit multiplier.
    uint8_t factor1 = kNone;
    uint8_t factor2 = kNone;
    uint8_t productLow = kNone;
    uint8_t productHigh = kNone;
    // Video.
    uint8_t layerControl = kNone;
    std::array<uint8_t, 3> scrollEnable{}; // bits of layerControl that show scroll 1-3
    std::array<uint8_t, 4> priorityMasks{kNone, kNone, kNone, kNone};
    uint8_t paletteControl = kNone;
    std::array<uint8_t, 2> starEnable{};   // same, for the star fields
};

enum class Board : uint8_t {
    Standard,
    Dials,  // with two rotary controls (Forgotten Worlds)
    QSound, // "CPS Dash", with the sound hardware of CPS-2: see cps_dash
};

struct Game {
    static constexpr uint32_t kNoStars = 0xFFFFFFFF;

    std::string_view name;   // MAME set name
    std::string_view parent; // set with the files that this one does not repeat, or empty
    std::string_view title;
    Board board = Board::Standard;
    uint32_t cpuClockHz = 10'000'000;
    uint32_t rotation = 0; // of the monitor, in degrees clockwise
    CpsBLayout cpsB;
    uint32_t cpsBAddress = 0x800140;
    // Offsets, in the CPS-B address range, of input ports 2 and 3 on the C-board: buttons 4-6
    // or players 3 and 4.
    std::array<uint8_t, 2> extraPorts{CpsBLayout::kNone, CpsBLayout::kNone};
    // Port 0 has the system controls, port 1 the players 1 and 2.
    std::span<const ControlBit> controls;
    bool mirrorsSystemPort = false; // modified boards: port 0 is on both halves of the bus
    uint32_t starsOffset = kNoStars; // of the star fields, in the graphics
    uint8_t soundKey = 0; // QSound board: encryption of the Z80 program, from 1
    std::array<uint8_t, 3> dipSwitches{0xFF, 0xFF, 0xFF}; // banks A-C, active low
    RomRegion program;
    RomRegion graphics;
    RomRegion soundProgram; // Z80: 32 KB at 0, banks from $10000
    RomRegion soundSamples; // MSM6295
    GfxMapper gfxMapper;
};

std::span<const Game> games();
const Game* findGame(std::string_view name); // null if unknown

// Content of the ROM regions of a game.
struct RomSet {
    std::vector<uint8_t> program{};
    std::vector<uint8_t> graphics{};
    std::vector<uint8_t> soundProgram{};
    std::vector<uint8_t> soundSamples{};
};

// Loads the ROMs from `romPath`: the set itself (ZIP archive or directory), or a
// directory containing <name>.zip or <name>/. Throws RomLoadError if files are missing.
RomSet loadRoms(const Game& game, const std::filesystem::path& romPath);
RomSet loadRoms(const Game& game, const RomLoader& loader);

} // namespace emu::cps1
