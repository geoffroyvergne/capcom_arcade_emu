#include "common/rom_table.hpp"

#include <array>
#include <cstddef>

namespace emu {

RomRegion makeRegion(std::span<const RomTableRegion> regions, std::span<const RomTableRow> rows,
                     int32_t index) {
    constexpr std::array kLayouts{rom_layout::kContiguous,    rom_layout::kWordSwap,
                                  rom_layout::kInterleaved16, rom_layout::kInterleaved32,
                                  rom_layout::kInterleaved64, rom_layout::kInterleaved64Words};
    if (index < 0) {
        return {};
    }
    const RomTableRegion& source = regions[static_cast<std::size_t>(index)];
    RomRegion region{source.size, {}, source.fill};
    for (const RomTableRow& row : rows.subspan(source.firstRow, source.rowCount)) {
        if (row.name != nullptr) {
            region.files.push_back({row.name, row.fileSize, row.crc32, {}});
        }
        region.files.back().segments.push_back(
            {row.regionOffset, kLayouts[row.layout], row.fileOffset, row.length});
    }
    return region;
}

} // namespace emu
