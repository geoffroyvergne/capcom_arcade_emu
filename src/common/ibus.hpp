#pragma once

#include <cstdint>

namespace emu {

// Address space as seen by one CPU. A CPU with a separate I/O space (Z80 IN/OUT)
// takes a second IBus for it.
//
// Values are exchanged in host representation; the implementation owns the byte
// order of the emulated memory:
//   - M68000:           big-endian    (read16(a) == read8(a) << 8 | read8(a + 1))
//   - Z80, MIPS R3000A: little-endian (read16(a) == read8(a) | read8(a + 1) << 8)
//
// Each method is one bus access. A CPU must use the widths its hardware uses (a
// 68000 long access is two 16-bit ones), because I/O registers have side effects.
// Reads are non-const for the same reason. Alignment faults are the CPU's job.
class IBus {
public:
    virtual ~IBus() = default;

    virtual uint8_t read8(uint32_t address) = 0;
    virtual uint16_t read16(uint32_t address) = 0;
    virtual uint32_t read32(uint32_t address) = 0;

    // Program accesses: instructions and, on the 68000, PC-relative operands and the reset
    // vector. They differ from data reads when a chip on the board decrypts instructions on
    // the fly, or when their timing differs (R3000A). The Z80 does not use them.
    virtual uint8_t fetch8(uint32_t address) { return read8(address); }
    virtual uint16_t fetch16(uint32_t address) { return read16(address); }
    virtual uint32_t fetch32(uint32_t address) { return read32(address); }

    virtual void write8(uint32_t address, uint8_t value) = 0;
    virtual void write16(uint32_t address, uint16_t value) = 0;
    virtual void write32(uint32_t address, uint32_t value) = 0;

protected:
    IBus() = default;
    IBus(const IBus&) = default;
    IBus& operator=(const IBus&) = default;
};

} // namespace emu
