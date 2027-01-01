#include "cpu/m68k/m68k.hpp"
#include "cpu/m68k/m68k_disassembler.hpp"

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

namespace emu {
namespace {

Disassembly disassemble(const std::vector<uint16_t>& program) {
    return disassembleM68k(0x1000, [&](uint32_t address) {
        const std::size_t index = (address - 0x1000) / 2;
        return index < program.size() ? program[index] : uint16_t{0};
    });
}

TEST(M68kDisassembler, FormatsInstructions) {
    const std::pair<std::vector<uint16_t>, const char*> cases[] = {
        {{0x4E71}, "nop"},
        {{0x7000 | 0x00FF}, "moveq   #-$1,d0"},
        {{0x3010}, "move.w  (a0),d0"},
        {{0x1F18}, "move.b  (a0)+,-(a7)"},
        {{0x2F2E, 0xFFF8}, "move.l  -$8(a6),-(a7)"},
        {{0x33FC, 0x9000, 0x0080, 0x010A}, "move.w  #$9000,$80010a"},
        {{0x3038, 0x8000}, "move.w  $ff8000.w,d0"},
        {{0x303B, 0x9804}, "move.w  $1006(pc,a1.l),d0"},
        {{0x41FA, 0x0010}, "lea     $1012(pc),a0"},
        {{0x46FC, 0x2700}, "move.w  #$2700,sr"},
        {{0x027C, 0xF8FF}, "andi    #$f8ff,sr"},
        {{0x48E7, 0xFFFE}, "movem.l d0-d7/a0-a6,-(a7)"},
        {{0x4CDF, 0x0303}, "movem.l (a7)+,d0-d1/a0-a1"},
        {{0x60FE}, "bra.s   $001000"},
        {{0x6100, 0x00FE}, "bsr.w   $001100"},
        {{0x51C8, 0xFFFE}, "dbra    d0,$001000"},
        {{0x5AC1}, "spl     d1"},
        {{0xE388}, "lsl.l   #1,d0"},
        {{0xE0D0}, "asr.w   (a0)"},
        {{0xC141}, "exg     d0,d1"},
        {{0xD189}, "addx.l  -(a1),-(a0)"},
        {{0x0188, 0x0004}, "movep.w d0,$4(a0)"},
        {{0x4AFC}, "dc.w    $4afc"},
        {{0xA123}, "dc.w    $a123"},
    };
    for (const auto& [words, text] : cases) {
        const Disassembly result = disassemble(words);
        EXPECT_EQ(result.text, text);
        EXPECT_EQ(result.length, words.size() * 2);
    }
}

// Zero-filled memory with one instruction at $1000.
class SparseBus final : public IBus {
public:
    uint8_t read8(uint32_t) override { return 0; }
    uint16_t read16(uint32_t address) override {
        if (address >= 8 && address < 0x400 && address % 4 == 2) {
            return 0x2000; // every exception vector
        }
        return address == 0x1000 ? opcode : uint16_t{0};
    }
    uint32_t read32(uint32_t) override { return 0; }
    void write8(uint32_t, uint8_t) override {}
    void write16(uint32_t, uint16_t) override {}
    void write32(uint32_t, uint32_t) override {}

    uint16_t opcode = 0;
};

// The CPU core is the reference for which opcodes exist and how long they are.
TEST(M68kDisassembler, AgreesWithCpuOnEveryOpcode) {
    SparseBus bus;
    M68000 cpu(bus);
    for (uint32_t opcode = 0; opcode < 0x10000; ++opcode) {
        bus.opcode = static_cast<uint16_t>(opcode);
        M68000::Registers registers;
        registers.pc = 0x1000;
        registers.a.fill(0x8000);
        registers.d.fill(1);
        cpu.setRegisters(registers);
        cpu.step();

        const Disassembly result =
            disassembleM68k(0x1000, [&](uint32_t address) { return bus.read16(address); });
        const uint32_t vector = cpu.exceptionVector();
        const bool isIllegal = vector == 4 || vector == 10 || vector == 11;
        ASSERT_EQ(result.text.starts_with("dc.w"), isIllegal) << std::hex << opcode;

        const bool isJump = (opcode >> 12) == 6 ||                    // Bcc
                            (opcode & 0xF0F8) == 0x50C8 ||            // DBcc
                            (opcode & 0xFF80) == 0x4E80 ||            // JSR, JMP
                            opcode == 0x4E73 || opcode == 0x4E75 || opcode == 0x4E77; // returns
        if (vector == 0 && !isJump) {
            ASSERT_EQ(result.length, cpu.programCounter() - 0x1000) << std::hex << opcode;
        }
    }
}

} // namespace
} // namespace emu
