#include "machines/cps1/cps1_video_registers.hpp"

#include <algorithm>
#include <string_view>

namespace emu::cps1 {
namespace {

uint16_t combine(uint16_t old, uint16_t value, uint16_t mask) {
    return static_cast<uint16_t>((old & ~mask) | (value & mask));
}

} // namespace

void VideoRegisters::reset() {
    gfxRam_.fill(0);
    cpsA_.fill(0);
    cpsB_.fill(0);
}

void VideoRegisters::writeCpsA(uint32_t offset, uint16_t value, uint16_t mask) {
    uint16_t& reg = cpsA_.at(offset / 2);
    reg = combine(reg, value, mask);
    if (offset == static_cast<uint32_t>(CpsA::PaletteBase) && paletteBaseWritten_) {
        paletteBaseWritten_();
    }
}

void VideoRegisters::writeCpsB(uint32_t offset, uint16_t value, uint16_t mask) {
    uint16_t& reg = cpsB_.at(offset / 2);
    reg = combine(reg, value, mask);
}

std::optional<uint16_t> VideoRegisters::readCpsB(uint32_t offset) const {
    if (offset == layout_.id) {
        return layout_.idValue;
    }
    if (offset == layout_.productLow || offset == layout_.productHigh) {
        const uint32_t product =
            uint32_t{cpsB_[layout_.factor1 / 2U]} * cpsB_[layout_.factor2 / 2U];
        return static_cast<uint16_t>(offset == layout_.productLow ? product : product >> 16);
    }
    return std::nullopt;
}

std::string VideoRegisters::cpsAName(uint32_t offset) {
    constexpr std::array<std::string_view, 18> kNames{
        "object base",  "scroll 1 base", "scroll 2 base", "scroll 3 base",     "row scroll base",
        "palette base", "scroll 1 X",    "scroll 1 Y",    "scroll 2 X",        "scroll 2 Y",
        "scroll 3 X",   "scroll 3 Y",    "stars 1 X",     "stars 1 Y",         "stars 2 X",
        "stars 2 Y",    "row scroll offset", "video control"};
    return "CPS-A " + std::string(offset / 2 < kNames.size() ? kNames[offset / 2] : "unknown");
}

std::string VideoRegisters::cpsBName(uint32_t offset) const {
    if (offset == layout_.id) {
        return "CPS-B ID";
    }
    if (offset == layout_.factor1 || offset == layout_.factor2) {
        return "CPS-B multiplier factor";
    }
    if (offset == layout_.productLow || offset == layout_.productHigh) {
        return "CPS-B multiplier product";
    }
    if (offset == layout_.layerControl) {
        return "CPS-B layer control";
    }
    if (offset == layout_.paletteControl) {
        return "CPS-B palette control";
    }
    const auto mask = std::ranges::find(layout_.priorityMasks, offset);
    if (mask != layout_.priorityMasks.end()) {
        return "CPS-B priority mask " + std::to_string(mask - layout_.priorityMasks.begin());
    }
    return "CPS-B unknown";
}

} // namespace emu::cps1
