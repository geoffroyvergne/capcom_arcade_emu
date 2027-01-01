#pragma once

#include "cpu/m68k/m68k.hpp"

#include <bitset>
#include <cstdint>
#include <optional>
#include <ostream>
#include <string>
#include <unordered_map>
#include <vector>

namespace emu::cps1 {

// What the tracer needs to know about the bus of a board.
class TracedBus {
public:
    virtual ~TracedBus() = default;

    // Word that the CPU would execute, read without side effects; nothing outside memory.
    virtual std::optional<uint16_t> peekCode(uint32_t address) const = 0;
    // Only called for registers that exist.
    virtual std::string registerName(uint32_t address) const = 0;
};

// Debug log of the 68000 and of the registers it accesses. Each instruction is shown with
// the CPU registers it changed, followed by its I/O accesses:
//
//        182  001a2c  33fc 9000 0080 010a       move.w  #$9000,$80010a
//             > write 80010a CPS-A palette base = 9000
class Tracer {
public:
    enum class Mode {
        // Each instruction once and each register value once in a row. Loops collapse to
        // a single pass, which makes a boot sequence readable.
        NewCode,
        // Everything: about a million lines per emulated second.
        All,
    };

    // `output` and `bus` must outlive the tracer.
    Tracer(std::ostream& output, Mode mode, const TracedBus& bus);

    // Around each M68000::step().
    void beginInstruction(uint64_t cycle, const M68000& cpu);
    void endInstruction(const M68000& cpu);

    // Register accesses, called by the bus. `mask` gives the byte lanes in use.
    void read(uint32_t address, uint16_t value, uint16_t mask, bool isMapped);
    void write(uint32_t address, uint16_t value, uint16_t mask, bool isMapped);

private:
    void access(bool isWrite, uint32_t address, uint16_t value, uint16_t mask, bool isMapped);

    std::ostream& output_;
    Mode mode_;
    const TracedBus& bus_;

    std::vector<bool> visited_; // by instruction address / 2
    // Last value of each register; bit 0 of the key is set for writes.
    std::unordered_map<uint32_t, uint16_t> lastValues_;
    std::bitset<256> seenInterrupts_;

    // Current instruction.
    M68000::Registers before_;
    std::string line_;     // empty if it is not shown
    std::string accesses_; // lines to print after it
    bool isHalted_ = false;
};

} // namespace emu::cps1
