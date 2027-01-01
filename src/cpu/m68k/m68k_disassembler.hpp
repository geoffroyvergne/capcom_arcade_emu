#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace emu {

struct Disassembly {
    std::string text;    // Motorola syntax; "dc.w" for anything that is not an instruction
    uint32_t length = 2; // in bytes
};

// Disassembles the 68000 instruction at `address`. `readWord` must have no side effects;
// it is called for the opcode and for each extension word.
Disassembly disassembleM68k(uint32_t address,
                            const std::function<uint16_t(uint32_t address)>& readWord);

} // namespace emu
