#include "cpu/z80/z80.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace emu {
namespace {

constexpr uint8_t C = Z80::kCarry;
constexpr uint8_t N = Z80::kSubtract;
constexpr uint8_t P = Z80::kParity;
constexpr uint8_t X = Z80::kX;
constexpr uint8_t H = Z80::kHalfCarry;
constexpr uint8_t Y = Z80::kY;
constexpr uint8_t Zf = Z80::kZero;
constexpr uint8_t S = Z80::kSign;

constexpr uint16_t kCode = 0x1000;
constexpr uint16_t kData = 0x4000;
constexpr uint16_t kStack = 0x8000;

class ByteBus : public IBus {
public:
    uint8_t read8(uint32_t address) override { return data[address & 0xFFFF]; }
    void write8(uint32_t address, uint8_t value) override {
        data[address & 0xFFFF] = value;
        lastWrite = address;
    }
    uint16_t read16(uint32_t) override { throw std::logic_error("8-bit bus"); }
    uint32_t read32(uint32_t) override { throw std::logic_error("8-bit bus"); }
    void write16(uint32_t, uint16_t) override { throw std::logic_error("8-bit bus"); }
    void write32(uint32_t, uint32_t) override { throw std::logic_error("8-bit bus"); }

    uint16_t word(uint16_t address) {
        return static_cast<uint16_t>((read8(address + 1U) << 8) | read8(address));
    }

    std::vector<uint8_t> data = std::vector<uint8_t>(0x10000);
    uint32_t lastWrite = 0;
};

class Z80Test : public ::testing::Test {
protected:
    Z80Test() {
        regs.a = 0;
        regs.f = 0;
        regs.pc = kCode;
        regs.sp = kStack;
    }

    void load(std::initializer_list<uint8_t> program) {
        uint32_t address = kCode;
        for (const uint8_t value : program) {
            memory.write8(address++, value);
        }
        cpu.setRegisters(regs);
    }
    // Loads a program and `regs`, executes one instruction and copies the result back.
    uint32_t run(std::initializer_list<uint8_t> program) {
        load(program);
        return step();
    }
    uint32_t step() {
        const uint32_t cycles = cpu.step();
        regs = cpu.registers();
        return cycles;
    }
    void setHl(uint16_t value) {
        regs.h = static_cast<uint8_t>(value >> 8);
        regs.l = static_cast<uint8_t>(value);
    }
    void setBc(uint16_t value) {
        regs.b = static_cast<uint8_t>(value >> 8);
        regs.c = static_cast<uint8_t>(value);
    }
    void setDe(uint16_t value) {
        regs.d = static_cast<uint8_t>(value >> 8);
        regs.e = static_cast<uint8_t>(value);
    }

    ByteBus memory;
    ByteBus ports;
    Z80 cpu{memory, ports};
    Z80::Registers regs;
};

// --- Accumulator operations ---

struct AluCase {
    std::string name;
    std::vector<uint8_t> program; // the operand is in B
    uint8_t a;
    uint8_t b;
    uint8_t flagsIn;
    uint8_t result;
    uint8_t flagsOut;
    uint32_t cycles;
};

class Z80Alu : public Z80Test, public ::testing::WithParamInterface<AluCase> {};

TEST_P(Z80Alu, ResultFlagsAndCycles) {
    const AluCase& test = GetParam();
    regs.a = test.a;
    regs.b = test.b;
    regs.f = test.flagsIn;
    uint16_t address = kCode;
    for (const uint8_t value : test.program) {
        memory.write8(address++, value);
    }
    cpu.setRegisters(regs);
    EXPECT_EQ(step(), test.cycles);
    EXPECT_EQ(regs.a, test.result);
    EXPECT_EQ(regs.f, test.flagsOut);
    EXPECT_EQ(regs.pc, address);
    EXPECT_EQ(regs.sp, kStack);
}

INSTANTIATE_TEST_SUITE_P(
    , Z80Alu,
    ::testing::Values(
        AluCase{"AddHalfCarry", {0x80}, 0x0F, 0x01, 0, 0x10, H, 4},
        AluCase{"AddOverflow", {0x80}, 0x7F, 0x01, 0, 0x80, S | H | P, 4},
        AluCase{"AddCarryAndZero", {0x80}, 0xFF, 0x01, 0, 0x00, Zf | H | C, 4},
        AluCase{"AddCopiesBits5And3", {0x80}, 0x20, 0x08, 0, 0x28, Y | X, 4},
        AluCase{"AdcAddsCarry", {0x88}, 0x01, 0x01, C, 0x03, 0, 4},
        AluCase{"SubBorrow", {0x90}, 0x00, 0x01, 0, 0xFF, S | Y | H | X | N | C, 4},
        AluCase{"SubOverflow", {0x90}, 0x80, 0x01, 0, 0x7F, Y | H | X | P | N, 4},
        AluCase{"SbcSubtractsCarry", {0x98}, 0x03, 0x01, C, 0x01, N, 4},
        AluCase{"AndSetsHalfCarry", {0xA0}, 0xF0, 0x81, C, 0x80, S | H, 4},
        AluCase{"XorSelfIsZero", {0xAF}, 0x55, 0, C, 0x00, Zf | P, 4},
        AluCase{"OrParity", {0xB0}, 0x01, 0x02, 0, 0x03, P, 4},
        // Bits 5 and 3 come from the operand, not from the result.
        AluCase{"CpUsesOperandBits", {0xB8}, 0x28, 0x28, 0, 0x28, Zf | Y | X | N, 4},
        AluCase{"CpImmediate", {0xFE, 0x01}, 0x00, 0, 0, 0x00, S | H | N | C, 7},
        AluCase{"IncOverflowKeepsCarry", {0x3C}, 0x7F, 0, C, 0x80, S | H | P | C, 4},
        AluCase{"DecOverflowKeepsCarry", {0x3D}, 0x80, 0, C, 0x7F, Y | H | X | P | N | C, 4},
        AluCase{"Neg", {0xED, 0x44}, 0x01, 0, 0, 0xFF, S | Y | H | X | N | C, 8},
        AluCase{"NegMostNegative", {0xED, 0x44}, 0x80, 0, 0, 0x80, S | P | N | C, 8},
        AluCase{"Cpl", {0x2F}, 0x55, 0, C, 0xAA, Y | H | X | N | C, 4},
        AluCase{"DaaAfterAdd", {0x27}, 0x3C, 0, 0, 0x42, H | P, 4},
        AluCase{"DaaAfterAddCarry", {0x27}, 0x9A, 0, 0, 0x00, Zf | H | P | C, 4},
        AluCase{"DaaAfterSub", {0x27}, 0x0F, 0, N | H, 0x09, X | P | N, 4},
        AluCase{"Rlca", {0x07}, 0x81, 0, S | Zf | P, 0x03, S | Zf | P | C, 4},
        AluCase{"RraThroughCarry", {0x1F}, 0x01, 0, C, 0x80, C, 4},
        AluCase{"SrlSetsParity", {0xCB, 0x3F}, 0x07, 0, 0, 0x03, P | C, 8},
        AluCase{"SraKeepsSign", {0xCB, 0x2F}, 0x82, 0, 0, 0xC1, S, 8},
        AluCase{"SllShiftsInOne", {0xCB, 0x37}, 0x80, 0, 0, 0x01, C, 8}, // undocumented
        AluCase{"BitClear", {0xCB, 0x47}, 0x28, 0, C, 0x28, Zf | Y | H | X | P | C, 8},
        AluCase{"BitSevenSetsSign", {0xCB, 0x7F}, 0x80, 0, 0, 0x80, S | H, 8}),
    [](const auto& info) { return info.param.name; });

TEST_F(Z80Test, ScfBits5And3DependOnPreviousInstruction) {
    // XOR A changes the flags (all of Y and X clear), so SCF copies the bits from A only.
    regs.a = 0;
    regs.f = Y | X;
    load({0xAF, 0x37}); // XOR A ; SCF
    step();
    step();
    EXPECT_EQ(regs.f, Zf | P | C);

    // NOP leaves the flags alone, so their old Y and X are ORed in.
    regs.pc = kCode;
    regs.f = Y | X;
    load({0x00, 0x37}); // NOP ; SCF
    step();
    step();
    EXPECT_EQ(regs.f, Y | X | C);
}

TEST_F(Z80Test, PrefixHidesPreviousFlagChangeFromScf) {
    regs.a = 0x01;
    load({0xF6, 0x28, 0xE6, 0x00, 0xDD, 0x37}); // OR $28 ; AND 0 ; DD SCF
    step();
    EXPECT_EQ(regs.f & (Y | X), Y | X);
    regs.a = 0;
    regs.pc = kCode + 4;
    cpu.setRegisters(regs); // Y and X still set, and Q says so
    step();
    EXPECT_EQ(regs.f & (Y | X), Y | X); // without the prefix they would be cleared
}

TEST_F(Z80Test, CcfMovesCarryToHalfCarry) {
    regs.f = C;
    run({0x3F});
    EXPECT_EQ(regs.f, H);
    regs.pc = kCode;
    run({0x3F});
    EXPECT_EQ(regs.f, C);
}

TEST_F(Z80Test, SixteenBitArithmetic) {
    setHl(0x0FFF);
    setDe(0x0001);
    regs.f = S | Zf | P;
    EXPECT_EQ(run({0x19}), 11U); // ADD HL,DE keeps S, Z and P/V
    EXPECT_EQ(regs.hl(), 0x1000);
    EXPECT_EQ(regs.f, S | Zf | P | H);

    regs.pc = kCode;
    setHl(0x7FFF);
    setDe(0x0000);
    regs.f = C;
    EXPECT_EQ(run({0xED, 0x5A}), 15U); // ADC HL,DE
    EXPECT_EQ(regs.hl(), 0x8000);
    EXPECT_EQ(regs.f, S | H | P);

    regs.pc = kCode;
    setHl(0x1234);
    setDe(0x1234);
    regs.f = 0;
    EXPECT_EQ(run({0xED, 0x52}), 15U); // SBC HL,DE
    EXPECT_EQ(regs.hl(), 0);
    EXPECT_EQ(regs.f, Zf | N);
}

TEST_F(Z80Test, RotatesDigitsThroughMemory) {
    regs.a = 0x7A;
    setHl(kData);
    memory.write8(kData, 0x31);
    EXPECT_EQ(run({0xED, 0x6F}), 18U); // RLD
    EXPECT_EQ(regs.a, 0x73);
    EXPECT_EQ(memory.read8(kData), 0x1A);
}

// --- Registers ---

TEST_F(Z80Test, ExchangesAlternateRegisters) {
    regs.a = 0x11;
    regs.f = 0x22;
    setBc(0x3344);
    setDe(0x5566);
    setHl(0x7788);
    regs.afAlt = 0x99AA;
    regs.bcAlt = 0xBBCC;
    regs.deAlt = 0xDDEE;
    regs.hlAlt = 0xFF00;
    const Z80::Registers before = regs;
    load({0x08, 0xD9, 0x08, 0xD9}); // EX AF,AF' ; EXX, twice
    EXPECT_EQ(step(), 4U);
    EXPECT_EQ(regs.af(), 0x99AA);
    EXPECT_EQ(regs.afAlt, 0x1122);
    EXPECT_EQ(regs.bc(), 0x3344); // EX AF,AF' leaves the others alone
    EXPECT_EQ(step(), 4U);
    EXPECT_EQ(regs.bc(), 0xBBCC);
    EXPECT_EQ(regs.de(), 0xDDEE);
    EXPECT_EQ(regs.hl(), 0xFF00);
    EXPECT_EQ(regs.hlAlt, 0x7788);
    step();
    step();
    EXPECT_EQ(regs.af(), before.af());
    EXPECT_EQ(regs.hl(), before.hl());
    EXPECT_EQ(regs.bcAlt, before.bcAlt);
}

TEST_F(Z80Test, RefreshCounterKeepsBit7) {
    regs.r = 0xFF;
    run({0x00});
    EXPECT_EQ(regs.r, 0x80);
    regs.pc = kCode;
    run({0xDD, 0x23}); // INC IX: the prefix is an opcode fetch too
    EXPECT_EQ(regs.r, 0x82);
    regs.pc = kCode;
    run({0xDD, 0xCB, 0x00, 0x06}); // only DD and CB are
    EXPECT_EQ(regs.r, 0x84);
}

// --- Index registers ---

TEST_F(Z80Test, IndexedOperandUsesSignedDisplacement) {
    for (const auto& [prefix, base] : {std::pair<uint8_t, uint16_t>{0xDD, kData},
                                       std::pair<uint8_t, uint16_t>{0xFD, kData + 0x100}}) {
        regs.ix = kData;
        regs.iy = kData + 0x100;
        memory.write8(base - 1U, 0x5A);
        memory.write8(base + 2U, 0xA5);
        regs.pc = kCode;
        EXPECT_EQ(run({prefix, 0x7E, 0xFF}), 19U); // LD A,(IX-1)
        EXPECT_EQ(regs.a, 0x5A);
        regs.pc = kCode;
        EXPECT_EQ(run({prefix, 0x66, 0x02}), 19U); // LD H,(IX+2) loads the real H
        EXPECT_EQ(regs.h, 0xA5);
        regs.pc = kCode;
        EXPECT_EQ(run({prefix, 0x36, 0x05, 0x77}), 19U); // LD (IX+5),n
        EXPECT_EQ(memory.read8(base + 5U), 0x77);
        regs.pc = kCode;
        EXPECT_EQ(run({prefix, 0x34, 0x05}), 23U); // INC (IX+5)
        EXPECT_EQ(memory.read8(base + 5U), 0x78);
    }
}

TEST_F(Z80Test, IndexHalvesReplaceHAndL) { // undocumented
    regs.ix = 0x1234;
    setHl(0xAAAA);
    EXPECT_EQ(run({0xDD, 0x7C}), 8U); // LD A,IXH
    EXPECT_EQ(regs.a, 0x12);
    regs.pc = kCode;
    run({0xDD, 0x2E, 0x99}); // LD IXL,n
    EXPECT_EQ(regs.ix, 0x1299);
    EXPECT_EQ(regs.hl(), 0xAAAA);
}

TEST_F(Z80Test, IndexedBitInstructions) {
    regs.iy = kData;
    memory.write8(kData + 3, 0x01);
    EXPECT_EQ(run({0xFD, 0xCB, 0x03, 0x46}), 20U); // BIT 0,(IY+3)
    EXPECT_EQ(regs.f & Zf, 0);
    regs.pc = kCode;
    EXPECT_EQ(run({0xFD, 0xCB, 0x03, 0xFE}), 23U); // SET 7,(IY+3)
    EXPECT_EQ(memory.read8(kData + 3), 0x81);
    regs.pc = kCode;
    run({0xFD, 0xCB, 0x03, 0x80}); // RES 0,(IY+3),B: undocumented copy to B
    EXPECT_EQ(memory.read8(kData + 3), 0x80);
    EXPECT_EQ(regs.b, 0x80);
}

TEST_F(Z80Test, OnlyLastPrefixCounts) {
    regs.ix = 0x1111;
    regs.iy = 0x2222;
    load({0xDD, 0xFD, 0x23}); // DD ; INC IY
    cpu.setInterruptLevel(1);
    const uint32_t cycles = step();
    EXPECT_EQ(cycles + step(), 14U);
    EXPECT_EQ(regs.ix, 0x1111);
    EXPECT_EQ(regs.iy, 0x2223);
}

TEST_F(Z80Test, EndlessPrefixesDoNotHangStep) {
    std::fill(memory.data.begin(), memory.data.end(), uint8_t{0xDD});
    cpu.setRegisters(regs);
    for (int i = 0; i < 100; ++i) {
        EXPECT_LE(step(), 8U);
    }
}

// --- Program flow and stack ---

TEST_F(Z80Test, CallAndReturn) {
    memory.write8(0x3000, 0xC9);
    load({0xCD, 0x00, 0x30});
    EXPECT_EQ(step(), 17U);
    EXPECT_EQ(regs.pc, 0x3000);
    EXPECT_EQ(regs.sp, kStack - 2);
    EXPECT_EQ(memory.word(kStack - 2), kCode + 3);
    EXPECT_EQ(step(), 10U);
    EXPECT_EQ(regs.pc, kCode + 3);
    EXPECT_EQ(regs.sp, kStack);
}

TEST_F(Z80Test, ConditionsSelectFlagAndPolarity) {
    const uint8_t flags[] = {Zf, C, P, S};
    for (uint32_t code = 0; code < 8; ++code) {
        for (const bool set : {false, true}) {
            regs.pc = kCode;
            regs.sp = kStack;
            regs.f = set ? flags[code / 2] : static_cast<uint8_t>(~flags[code / 2]);
            const bool taken = set == (code % 2 == 1);
            const auto field = static_cast<uint8_t>(code << 3);
            EXPECT_EQ(run({static_cast<uint8_t>(0xC4 | field), 0x00, 0x30}), taken ? 17U : 10U);
            EXPECT_EQ(regs.pc, taken ? 0x3000 : kCode + 3) << "CALL condition " << code;
            regs.pc = kCode;
            EXPECT_EQ(run({static_cast<uint8_t>(0xC0 | field)}), taken ? 11U : 5U);
        }
    }
}

TEST_F(Z80Test, RelativeJumps) {
    EXPECT_EQ(run({0x18, 0xFE}), 12U); // JR to itself
    EXPECT_EQ(regs.pc, kCode);
    regs.b = 2;
    load({0x10, 0xFE}); // DJNZ to itself
    EXPECT_EQ(step(), 13U);
    EXPECT_EQ(regs.pc, kCode);
    EXPECT_EQ(step(), 8U);
    EXPECT_EQ(regs.pc, kCode + 2);
    EXPECT_EQ(regs.b, 0);
}

TEST_F(Z80Test, PushPopAndExchangeWithStack) {
    setBc(0x1234);
    load({0xC5, 0xF1}); // PUSH BC ; POP AF
    EXPECT_EQ(step(), 11U);
    EXPECT_EQ(memory.word(kStack - 2), 0x1234);
    EXPECT_EQ(step(), 10U);
    EXPECT_EQ(regs.af(), 0x1234);
    EXPECT_EQ(regs.sp, kStack);

    regs.pc = kCode;
    setHl(0xABCD);
    memory.write8(kStack, 0x78);
    memory.write8(kStack + 1, 0x56);
    EXPECT_EQ(run({0xE3}), 19U); // EX (SP),HL
    EXPECT_EQ(regs.hl(), 0x5678);
    EXPECT_EQ(memory.word(kStack), 0xABCD);
}

// --- Block instructions and I/O ---

TEST_F(Z80Test, LdirCopiesBlock) {
    for (uint32_t i = 0; i < 3; ++i) {
        memory.write8(kData + i, static_cast<uint8_t>(i + 1));
    }
    setHl(kData);
    setDe(kData + 0x100);
    setBc(3);
    load({0xED, 0xB0});
    EXPECT_EQ(step(), 21U);
    EXPECT_EQ(regs.pc, kCode); // interruptible between iterations
    EXPECT_NE(regs.f & P, 0);
    EXPECT_EQ(step(), 21U);
    EXPECT_EQ(step(), 16U);
    EXPECT_EQ(regs.pc, kCode + 2);
    EXPECT_EQ(regs.f & P, 0);
    EXPECT_EQ(regs.bc(), 0);
    for (uint32_t i = 0; i < 3; ++i) {
        EXPECT_EQ(memory.read8(kData + 0x100 + i), i + 1);
    }
}

TEST_F(Z80Test, CpirStopsOnMatch) {
    memory.write8(kData + 1, 0x42);
    regs.a = 0x42;
    setHl(kData);
    setBc(10);
    load({0xED, 0xB1});
    EXPECT_EQ(step(), 21U);
    EXPECT_EQ(step(), 16U);
    EXPECT_NE(regs.f & Zf, 0);
    EXPECT_EQ(regs.hl(), kData + 2);
    EXPECT_EQ(regs.bc(), 8);
}

TEST_F(Z80Test, PortsUseSixteenBitAddresses) {
    ports.write8(0x1234, 0x80);
    setBc(0x1234);
    regs.f = C;
    EXPECT_EQ(run({0xED, 0x50}), 12U); // IN D,(C)
    EXPECT_EQ(regs.d, 0x80);
    EXPECT_EQ(regs.f, S | C);

    regs.pc = kCode;
    regs.a = 0x56;
    EXPECT_EQ(run({0xD3, 0x78}), 11U); // OUT (n),A
    EXPECT_EQ(ports.lastWrite, 0x5678U);
    EXPECT_EQ(ports.read8(0x5678), 0x56);
}

// --- Interrupts ---

TEST_F(Z80Test, ResetDisablesInterrupts) {
    regs.iff1 = true;
    regs.iff2 = true;
    regs.interruptMode = 2;
    regs.i = 0x40;
    load({0x76});
    step();
    ASSERT_TRUE(cpu.isHalted());
    cpu.reset();
    EXPECT_FALSE(cpu.isHalted());
    EXPECT_EQ(cpu.programCounter(), 0U);
    EXPECT_FALSE(cpu.registers().iff1);
    EXPECT_FALSE(cpu.registers().iff2);
    EXPECT_EQ(cpu.registers().interruptMode, 0);
    EXPECT_EQ(cpu.registers().i, 0);
}

TEST_F(Z80Test, MaskedInterruptIsIgnored) {
    load({0x00});
    cpu.setInterruptLevel(1);
    EXPECT_EQ(step(), 4U);
    EXPECT_EQ(regs.pc, kCode + 1);
}

TEST_F(Z80Test, Mode0ExecutesInstructionFromBus) {
    regs.iff1 = true;
    regs.iff2 = true;
    load({0x00});
    cpu.setInterruptAcknowledge([] { return uint8_t{0xD7}; }); // RST $10
    cpu.setInterruptLevel(1);
    EXPECT_EQ(step(), 13U);
    EXPECT_EQ(regs.pc, 0x0010);
    EXPECT_EQ(memory.word(kStack - 2), kCode);
    EXPECT_FALSE(regs.iff1);
    EXPECT_FALSE(regs.iff2);
}

TEST_F(Z80Test, Mode0WithIdleBusIsRst38) {
    regs.iff1 = true;
    load({0x00});
    cpu.setInterruptLevel(1);
    step();
    EXPECT_EQ(regs.pc, 0x0038);
}

TEST_F(Z80Test, Mode0NonJumpResumesProgram) {
    regs.iff1 = true;
    regs.a = 1;
    load({0x00});
    cpu.setInterruptAcknowledge([] { return uint8_t{0x3C}; }); // INC A
    cpu.setInterruptLevel(1);
    EXPECT_EQ(step(), 6U);
    EXPECT_EQ(regs.a, 2);
    EXPECT_EQ(regs.pc, kCode);
    EXPECT_EQ(regs.sp, kStack);
}

TEST_F(Z80Test, Mode1JumpsTo38) {
    regs.iff1 = true;
    regs.iff2 = true;
    regs.interruptMode = 1;
    regs.r = 5;
    load({0x00});
    cpu.setInterruptLevel(1);
    EXPECT_EQ(step(), 13U);
    EXPECT_EQ(regs.pc, 0x0038);
    EXPECT_EQ(regs.r, 6);
    EXPECT_EQ(regs.sp, kStack - 2);
    EXPECT_EQ(memory.word(kStack - 2), kCode);
}

TEST_F(Z80Test, Mode2ReadsVectorTable) {
    regs.iff1 = true;
    regs.interruptMode = 2;
    regs.i = 0x40;
    memory.write8(0x40FE, 0x78);
    memory.write8(0x40FF, 0x56);
    load({0x00});
    cpu.setInterruptAcknowledge([] { return uint8_t{0xFE}; });
    cpu.setInterruptLevel(1);
    EXPECT_EQ(step(), 19U);
    EXPECT_EQ(regs.pc, 0x5678);
    EXPECT_EQ(memory.word(kStack - 2), kCode);
}

TEST_F(Z80Test, EiTakesEffectAfterNextInstruction) {
    regs.interruptMode = 1;
    load({0xFB, 0xFB, 0x00}); // EI ; EI ; NOP
    cpu.setInterruptLevel(1);
    step();
    EXPECT_TRUE(regs.iff1);
    step();
    step();
    EXPECT_EQ(regs.pc, kCode + 3); // still not interrupted
    EXPECT_EQ(step(), 13U);
    EXPECT_EQ(memory.word(kStack - 2), kCode + 3);
}

TEST_F(Z80Test, NmiPreservesIff2AndRetnRestoresIt) {
    regs.iff1 = true;
    regs.iff2 = true;
    regs.interruptMode = 1;
    memory.write8(0x0066, 0xED);
    memory.write8(0x0067, 0x45); // RETN
    load({0x00});
    cpu.setInterruptLevel(1);
    cpu.triggerNmi(); // has priority over INT
    EXPECT_EQ(step(), 11U);
    EXPECT_EQ(regs.pc, 0x0066);
    EXPECT_FALSE(regs.iff1);
    EXPECT_TRUE(regs.iff2);
    EXPECT_EQ(memory.word(kStack - 2), kCode);
    EXPECT_EQ(step(), 14U); // INT stays masked in the handler
    EXPECT_EQ(regs.pc, kCode);
    EXPECT_TRUE(regs.iff1);
    EXPECT_EQ(step(), 13U);
}

TEST_F(Z80Test, NmiIsEdgeTriggeredAndCannotBeMasked) {
    load({0x00});
    cpu.triggerNmi();
    EXPECT_EQ(step(), 11U);
    EXPECT_EQ(step(), 4U); // memory at $0066 is zero: NOP
    EXPECT_EQ(regs.pc, 0x0067);
}

TEST_F(Z80Test, HaltWaitsForInterrupt) {
    regs.iff1 = true;
    regs.interruptMode = 1;
    regs.r = 0;
    load({0x76});
    EXPECT_EQ(step(), 4U);
    EXPECT_TRUE(cpu.isHalted());
    EXPECT_EQ(step(), 4U);
    EXPECT_EQ(regs.pc, kCode + 1);
    EXPECT_EQ(regs.r, 2); // memory refresh continues
    cpu.setInterruptLevel(1);
    EXPECT_EQ(step(), 13U);
    EXPECT_FALSE(cpu.isHalted());
    EXPECT_EQ(memory.word(kStack - 2), kCode + 1); // resumes after HALT
}

TEST_F(Z80Test, LoadFromICopiesIff2ToParity) {
    regs.i = 0x01;
    regs.iff2 = true;
    EXPECT_EQ(run({0xED, 0x57}), 9U);
    EXPECT_EQ(regs.f, P);
    regs.pc = kCode;
    regs.iff2 = false;
    run({0xED, 0x57});
    EXPECT_EQ(regs.f, 0);
}

TEST_F(Z80Test, InterruptAfterLoadFromIClearsParity) { // NMOS bug
    regs.i = 0x01;
    regs.iff1 = true;
    regs.iff2 = true;
    regs.interruptMode = 1;
    load({0xED, 0x57});
    step();
    EXPECT_EQ(regs.f, P);
    cpu.setInterruptLevel(1);
    EXPECT_EQ(step(), 13U);
    EXPECT_EQ(regs.f, 0);
}

} // namespace
} // namespace emu
