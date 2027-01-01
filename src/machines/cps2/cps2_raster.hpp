#pragma once

#include <array>
#include <cstdint>

namespace emu::cps2 {

// Counters of the CPS-B chip that interrupt the 68000 at chosen lines, so that games can
// change the video registers in the middle of the picture. Registers, as offsets from the
// CPS-B base:
//   $0E       position in the line, in units of 2 pixels, from bit 1
//   $10, $12  line counters; bit 15 reloads the counter at once
class RasterCounters {
public:
    static constexpr uint32_t kFirstRegister = 0x0E;
    static constexpr uint32_t kLastRegister = 0x12;

    void reset() { *this = RasterCounters{}; }

    // Counts one line. True if it has an interrupt, `interruptColumn()` pixels after its
    // start.
    bool beginLine(uint32_t line);
    uint32_t interruptColumn() const { return column_ * 2; }

    void write(uint32_t offset, uint16_t value);
    // `column` is the position of the beam in the line, in pixels.
    uint16_t read(uint32_t offset, uint32_t column) const;

private:
    static constexpr uint16_t kCounterMask = 0x1FF;

    std::array<uint16_t, 2> reloads_{kCounterMask, kCounterMask};
    std::array<uint16_t, 2> counters_{};
    uint16_t columnReload_ = 0;
    uint16_t column_ = 0; // copied from the register at the start of each line
};

} // namespace emu::cps2
