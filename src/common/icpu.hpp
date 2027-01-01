#pragma once

#include <cstdint>

namespace emu {

// A processor core. Its bus is supplied by the concrete class's constructor.
class ICpu {
public:
    virtual ~ICpu() = default;

    // Performs the hardware reset sequence (may read vectors from the bus).
    virtual void reset() = 0;

    // Executes one instruction, or accepts one pending interrupt, and returns the
    // exact number of clock cycles consumed (never 0, even when halted).
    virtual uint32_t step() = 0;

    // Drives the interrupt input; the level is held until changed.
    //   M68000: IPL 0-7.  Z80: 0 or 1 (INT).  MIPS R3000A: 0 or 1 (INT0).
    // Other lines, such as the Z80's NMI, belong to the concrete class.
    virtual void setInterruptLevel(uint32_t level) = 0;

    virtual uint32_t programCounter() const = 0;

protected:
    ICpu() = default;
    ICpu(const ICpu&) = default;
    ICpu& operator=(const ICpu&) = default;
};

} // namespace emu
