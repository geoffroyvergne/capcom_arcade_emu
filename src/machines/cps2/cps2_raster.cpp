#include "machines/cps2/cps2_raster.hpp"

namespace emu::cps2 {

bool RasterCounters::beginLine(uint32_t line) {
    bool isInterrupted = false;
    for (std::size_t i = 0; i < counters_.size(); ++i) {
        counters_[i] =
            line == 0 ? reloads_[i] : static_cast<uint16_t>((counters_[i] - 1) & kCounterMask);
        isInterrupted = isInterrupted || counters_[i] == 0;
    }
    column_ = columnReload_;
    return isInterrupted;
}

void RasterCounters::write(uint32_t offset, uint16_t value) {
    if (offset == kFirstRegister) {
        columnReload_ = (value >> 1) & 0xFF;
        return;
    }
    const std::size_t i = (offset / 2) & 1U;
    reloads_[i] = value & kCounterMask;
    if ((value & 0x8000) != 0) {
        counters_[i] = reloads_[i];
    }
}

uint16_t RasterCounters::read(uint32_t offset, uint32_t column) const {
    if (offset == kFirstRegister) {
        return static_cast<uint16_t>(((column_ - column / 2) << 1) & 0x1FE);
    }
    return counters_[(offset / 2) & 1U];
}

} // namespace emu::cps2
