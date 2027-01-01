#pragma once

#include "common/rom_loader.hpp"

#include <cstdint>
#include <span>

namespace emu {

// Compact form of ROM definitions, for the generated game tables.
struct RomTableRow {
    const char* name = nullptr; // null: another segment of the file above
    uint32_t crc32 = 0;
    uint32_t fileSize = 0;
    uint32_t regionOffset = 0;
    uint32_t fileOffset = 0;
    uint32_t length = 0;
    uint8_t layout = 0; // 0 contiguous, 1 swapped words, 2-4 interleaved by 16-64, 5 words by 64
};

struct RomTableRegion {
    uint32_t size = 0;
    uint8_t fill = 0;
    uint32_t firstRow = 0;
    uint32_t rowCount = 0;
};

// An index of -1 gives an empty region.
RomRegion makeRegion(std::span<const RomTableRegion> regions, std::span<const RomTableRow> rows,
                     int32_t index);

} // namespace emu
