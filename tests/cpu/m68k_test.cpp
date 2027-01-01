#include "cpu/m68k/m68k.hpp"

#include <gtest/gtest.h>

#include <initializer_list>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace emu {
namespace {

constexpr uint16_t C = M68000::kCarry;
constexpr uint16_t V = M68000::kOverflow;
constexpr uint16_t Z = M68000::kZero;
constexpr uint16_t N = M68000::kNegative;
constexpr uint16_t X = M68000::kExtend;

constexpr uint32_t kCode = 0x1000;
constexpr uint32_t kData = 0x4000;
constexpr uint32_t kSsp = 0x8000;
constexpr uint32_t kUsp = 0x7000;
// Vector n points to kHandlers + n * 16.
constexpr uint32_t kHandlers = 0x2000;

// 64 KiB of big-endian RAM, mirrored over the address space.
class RamBus final : public IBus {
public:
    uint8_t read8(uint32_t address) override { return memory_[address & 0xFFFF]; }
    uint16_t read16(uint32_t address) override {
        return static_cast<uint16_t>((read8(address) << 8) | read8(address + 1));
    }
    uint32_t read32(uint32_t address) override {
        return (uint32_t{read16(address)} << 16) | read16(address + 2);
    }
    void write8(uint32_t address, uint8_t value) override { memory_[address & 0xFFFF] = value; }
    void write16(uint32_t address, uint16_t value) override {
        write8(address, static_cast<uint8_t>(value >> 8));
        write8(address + 1, static_cast<uint8_t>(value));
    }
    void write32(uint32_t address, uint32_t value) override {
        write16(address, static_cast<uint16_t>(value >> 16));
        write16(address + 2, static_cast<uint16_t>(value));
    }

private:
    std::vector<uint8_t> memory_ = std::vector<uint8_t>(0x10000);
};

class M68kTest : public ::testing::Test {
protected:
    M68kTest() {
        for (uint32_t vector = 2; vector < 256; ++vector) {
            bus.write32(vector * 4, handler(vector));
        }
        regs.sr = 0x2000;
        regs.a[7] = kSsp;
        regs.inactiveSp = kUsp;
        regs.pc = kCode;
    }

    static uint32_t handler(uint32_t vector) { return kHandlers + vector * 16; }

    void enterUserMode() {
        regs.sr = 0;
        regs.a[7] = kUsp;
        regs.inactiveSp = kSsp;
    }

    // Loads a program at kCode and the registers prepared in `regs`.
    void load(std::initializer_list<uint16_t> program) {
        uint32_t address = kCode;
        for (const uint16_t word : program) {
            bus.write16(address, word);
            address += 2;
        }
        cpu.setRegisters(regs);
    }
    // Same, then executes one instruction and copies the result to `regs`.
    uint32_t run(std::initializer_list<uint16_t> program) {
        load(program);
        return step();
    }
    uint32_t step() {
        const uint32_t cycles = cpu.step();
        regs = cpu.registers();
        return cycles;
    }
    uint32_t ccr() const { return regs.sr & 0x1FU; }

    RamBus bus;
    M68000 cpu{bus};
    M68000::Registers regs;
};

// --- Reset and state ---

TEST_F(M68kTest, IsHaltedUntilReset) {
    M68000 fresh(bus);
    EXPECT_TRUE(fresh.isHalted());
    EXPECT_GT(fresh.step(), 0U);
}

TEST_F(M68kTest, ResetLoadsStackAndProgramCounter) {
    bus.write32(0, 0x00007F00);
    bus.write32(4, kCode);
    bus.write16(kCode, 0x7005); // MOVEQ #5,D0
    enterUserMode();
    load({0x7005});
    cpu.reset();
    EXPECT_EQ(cpu.registers().a[7], 0x7F00U);
    EXPECT_EQ(cpu.registers().usp(), kUsp);
    EXPECT_EQ(cpu.registers().sr, 0x2700);
    EXPECT_EQ(cpu.programCounter(), kCode);
    EXPECT_EQ(cpu.step(), 4U);
    EXPECT_EQ(cpu.registers().d[0], 5U);
}

TEST_F(M68kTest, RejectsOddProgramCounter) {
    regs.pc = kCode + 1;
    EXPECT_THROW(cpu.setRegisters(regs), std::invalid_argument);
}

// --- ALU ---

struct AluCase {
    std::string name;
    uint16_t opcode; // operates on D0 (destination) and D1 (source)
    uint32_t dest;
    uint32_t source;
    uint16_t ccrIn;
    uint32_t result;
    uint16_t ccrOut;
    uint32_t cycles;
};

class M68kAlu : public M68kTest, public ::testing::WithParamInterface<AluCase> {};

TEST_P(M68kAlu, ResultFlagsAndCycles) {
    const AluCase& test = GetParam();
    regs.d[0] = test.dest;
    regs.d[1] = test.source;
    regs.sr = static_cast<uint16_t>(regs.sr | test.ccrIn);
    EXPECT_EQ(run({test.opcode}), test.cycles);
    EXPECT_EQ(regs.d[0], test.result);
    EXPECT_EQ(ccr(), test.ccrOut);
    EXPECT_EQ(regs.pc, kCode + 2);
    EXPECT_EQ(regs.a[7], kSsp);
}

INSTANTIATE_TEST_SUITE_P(
    , M68kAlu,
    ::testing::Values(
        // Only the operand-size part of the register changes.
        AluCase{"AddByte", 0xD001, 0x11223344, 0x01, 0, 0x11223345, 0, 4},
        AluCase{"AddByteCarryAndZero", 0xD001, 0x112233FF, 0x01, 0, 0x11223300, X | Z | C, 4},
        AluCase{"AddByteOverflow", 0xD001, 0x7F, 0x01, 0, 0x80, N | V, 4},
        AluCase{"AddByteNegativeOverflow", 0xD001, 0x80, 0x80, 0, 0x00, X | Z | V | C, 4},
        AluCase{"AddWord", 0xD041, 0xFFFF7FFF, 0x0001, 0, 0xFFFF8000, N | V, 4},
        AluCase{"AddLong", 0xD081, 0xFFFFFFFF, 0x00000001, 0, 0, X | Z | C, 8},
        AluCase{"SubByteBorrow", 0x9001, 0x00, 0x01, 0, 0xFF, X | N | C, 4},
        AluCase{"SubWordOverflow", 0x9041, 0x8000, 0x0001, 0, 0x7FFF, V, 4},
        AluCase{"SubLongZero", 0x9081, 0x12345678, 0x12345678, X, 0, Z, 8},
        AluCase{"CmpKeepsExtendAndDest", 0xB041, 0x0001, 0x0002, X, 0x0001, X | N | C, 4},
        AluCase{"CmpLong", 0xB081, 5, 5, 0, 5, Z, 6},
        AluCase{"AndClearsCarryKeepsExtend", 0xC041, 0xF0F0, 0x8080, X | V | C, 0x8080, X | N, 4},
        AluCase{"OrLong", 0x8081, 0x0000FFFF, 0xFFFF0000, 0, 0xFFFFFFFF, N, 8},
        AluCase{"EorWord", 0xB340, 0xAAAA, 0xAAAA, 0, 0, Z, 4},
        AluCase{"AddxAddsExtend", 0xD101, 0x01, 0x01, X, 0x03, 0, 4},
        AluCase{"AddxNeverSetsZero", 0xD101, 0xFF, 0x00, X, 0x00, X | C, 4},
        AluCase{"AddxKeepsZero", 0xD101, 0xFF, 0x00, X | Z, 0x00, X | Z | C, 4},
        AluCase{"SubxLong", 0x9181, 0, 0, X, 0xFFFFFFFF, X | N | C, 8},
        AluCase{"NegWord", 0x4440, 0x0001, 0, 0, 0xFFFF, X | N | C, 4},
        AluCase{"NegMostNegative", 0x4400, 0x80, 0, 0, 0x80, X | N | V | C, 4},
        AluCase{"NegxZero", 0x4000, 0x00, 0, Z, 0x00, Z, 4},
        AluCase{"NotLong", 0x4680, 0x0000FFFF, 0, 0, 0xFFFF0000, N, 6},
        AluCase{"ClrWord", 0x4240, 0x12345678, 0, X | N | V | C, 0x12340000, X | Z, 4},
        AluCase{"ExtWord", 0x4880, 0x12340080, 0, 0, 0x1234FF80, N, 4},
        AluCase{"ExtLong", 0x48C0, 0x12348000, 0, 0, 0xFFFF8000, N, 4},
        AluCase{"Swap", 0x4840, 0x1234ABCD, 0, 0, 0xABCD1234, N, 4},
        AluCase{"AddqLong", 0x5080, 0, 0, 0, 8, 0, 8}, // a zero field means 8
        AluCase{"AbcdCarry", 0xC101, 0x99, 0x01, Z, 0x00, X | Z | C, 6},
        AluCase{"SbcdBorrow", 0x8101, 0x00, 0x01, 0, 0x99, X | N | C, 6},
        AluCase{"Mulu", 0xC0C1, 0xFFFF, 0xFFFF, 0, 0xFFFE0001, N, 70},
        AluCase{"MuluByZero", 0xC0C1, 0x1234, 0, 0, 0, Z, 38},
        AluCase{"Muls", 0xC1C1, 0xFFFF, 0x0002, 0, 0xFFFFFFFE, N, 42},
        AluCase{"DivuOverflowKeepsDest", 0x80C1, 0x00010000, 1, 0, 0x00010000, N | V, 10},
        AluCase{"AslOverflow", 0xE340, 0x4000, 0, 0, 0x8000, N | V, 8},
        AluCase{"AsrKeepsSign", 0xE240, 0x8001, 0, 0, 0xC000, X | N | C, 8},
        AluCase{"LsrByEight", 0xE048, 0x0180, 0, 0, 0x0001, X | C, 22},
        AluCase{"LslLongByRegister", 0xE3A8, 1, 31, 0, 0x80000000, N, 70},
        AluCase{"ShiftByZeroClearsCarryKeepsExtend", 0xE368, 1, 0, X | C, 1, X, 6},
        AluCase{"RolLeavesExtend", 0xE358, 0x8000, 0, X, 0x0001, X | C, 8},
        AluCase{"RoxlShiftsThroughExtend", 0xE350, 0x8000, 0, X, 0x0001, X | C, 8},
        AluCase{"RoxrByZeroCopiesExtend", 0xE270, 1, 0, X, 1, X | C, 6}),
    [](const auto& info) { return info.param.name; });

TEST_F(M68kTest, DivideSplitsQuotientAndRemainder) {
    regs.d[0] = 100007;
    regs.d[1] = 10;
    run({0x80C1}); // DIVU D1,D0
    EXPECT_EQ(regs.d[0], (7U << 16) | 10000U);

    regs.pc = kCode;
    regs.d[0] = static_cast<uint32_t>(-7);
    regs.d[1] = 2;
    run({0x81C1}); // DIVS D1,D0: the remainder takes the sign of the dividend
    EXPECT_EQ(regs.d[0], 0xFFFFFFFDU);
    EXPECT_EQ(ccr(), N);
}

TEST_F(M68kTest, DivsHandlesMostNegativeDividend) {
    regs.d[0] = 0x80000000;
    regs.d[1] = 0xFFFF;
    run({0x81C1});
    EXPECT_EQ(regs.d[0], 0x80000000U);
    EXPECT_NE(ccr() & V, 0U);
}

TEST_F(M68kTest, AddressRegisterArithmeticIsLongAndKeepsFlags) {
    regs.sr |= X | N | Z | V | C;
    regs.a[0] = 0x0000FFFF;
    regs.d[1] = 0x8000;
    EXPECT_EQ(run({0xD0C1}), 8U); // ADDA.W D1,A0
    EXPECT_EQ(regs.a[0], 0x00007FFFU);
    EXPECT_EQ(ccr(), 0x1FU);
}

TEST_F(M68kTest, BitOperationsTestBeforeChanging) {
    regs.d[0] = 0;
    EXPECT_EQ(run({0x08C0, 33}), 10U); // BSET #33,D0: modulo 32 on registers
    EXPECT_EQ(regs.d[0], 2U);
    EXPECT_EQ(ccr(), Z);

    regs.pc = kCode;
    regs.a[0] = kData;
    bus.write8(kData, 0x02);
    EXPECT_EQ(run({0x0890, 9}), 16U); // BCLR #9,(A0): modulo 8 in memory
    EXPECT_EQ(bus.read8(kData), 0);
    EXPECT_EQ(ccr(), 0U);
}

// --- Addressing modes ---

struct EaCase {
    std::string name;
    std::vector<uint16_t> program; // MOVE.W <ea>,D0
    uint32_t cycles;
};

class M68kAddressing : public M68kTest, public ::testing::WithParamInterface<EaCase> {};

TEST_P(M68kAddressing, MoveWordReadsOperand) {
    const EaCase& test = GetParam();
    // Every case refers to kData.
    bus.write16(kData, 0xBEEF);
    regs.a[0] = kData;
    if (test.name == "PcIndex") {
        regs.a[0] = kData - kCode - 2;
    }
    regs.a[1] = kData + 2;
    regs.a[2] = kData - 0x10;
    regs.d[3] = 0xFFFF0008; // word index 8, long index -65528
    regs.d[4] = 0x00000008;
    regs.d[7] = 0xBEEF;
    regs.a[6] = 0x1234BEEF;
    uint32_t address = kCode;
    for (const uint16_t word : test.program) {
        bus.write16(address, word);
        address += 2;
    }
    cpu.setRegisters(regs);
    EXPECT_EQ(step(), test.cycles);
    EXPECT_EQ(regs.d[0], 0xBEEFU);
    EXPECT_EQ(regs.pc, address);
    EXPECT_EQ(ccr(), N);
}

INSTANTIATE_TEST_SUITE_P(
    , M68kAddressing,
    ::testing::Values(
        EaCase{"DataRegister", {0x3007}, 4}, EaCase{"AddressRegister", {0x300E}, 4},
        EaCase{"Indirect", {0x3010}, 8}, EaCase{"PostIncrement", {0x3018}, 8},
        EaCase{"PreDecrement", {0x3021}, 10}, EaCase{"Displacement", {0x3029, 0xFFFE}, 12},
        EaCase{"IndexWord", {0x3032, 0x3008}, 14}, EaCase{"IndexLong", {0x3032, 0x4808}, 14},
        EaCase{"AbsoluteShort", {0x3038, kData}, 12},
        EaCase{"AbsoluteLong", {0x3039, 0x0000, kData}, 16},
        EaCase{"PcDisplacement", {0x303A, kData - kCode - 2}, 12},
        EaCase{"PcIndex", {0x303B, 0x8800}, 14}, // d8(PC,A0.L)
        EaCase{"Immediate", {0x303C, 0xBEEF}, 8}),
    [](const auto& info) { return info.param.name; });

TEST_F(M68kTest, IncrementAndDecrementFollowOperandSize) {
    const std::pair<uint16_t, uint32_t> cases[] = {
        {0x1018, 1}, {0x3018, 2}, {0x2018, 4},                    // MOVE (A0)+,D0
        {0x1020, 0U - 1}, {0x3020, 0U - 2}, {0x2020, 0U - 4}};    // MOVE -(A0),D0
    for (const auto& [opcode, change] : cases) {
        regs.pc = kCode;
        regs.a[0] = kData;
        run({opcode});
        EXPECT_EQ(regs.a[0], kData + change) << std::hex << opcode;
    }
    regs.pc = kCode;
    run({0x1F00}); // MOVE.B D0,-(A7): the stack stays aligned
    EXPECT_EQ(regs.a[7], kSsp - 2);
}

TEST_F(M68kTest, UsesOnly24AddressBits) {
    regs.a[0] = 0xFF000000 | kData;
    bus.write16(kData, 0x1234);
    run({0x3010});
    EXPECT_EQ(regs.d[0], 0x1234U);
}

// --- Branches ---

TEST_F(M68kTest, EveryConditionMatchesItsDefinition) {
    for (uint32_t flags = 0; flags < 16; ++flags) {
        const bool c = (flags & C) != 0;
        const bool v = (flags & V) != 0;
        const bool z = (flags & Z) != 0;
        const bool n = (flags & N) != 0;
        const bool expected[16] = {true, false, !c && !z, c || z,  !c,     c,      !z,
                                   z,    !v,    v,        !n,      n,      n == v, n != v,
                                   !z && n == v, z || n != v};
        for (uint32_t code = 0; code < 16; ++code) {
            regs.sr = static_cast<uint16_t>(0x2000 | flags);
            regs.pc = kCode;
            regs.d[0] = 0;
            const uint32_t cycles = run({static_cast<uint16_t>(0x50C0 | (code << 8))}); // Scc D0
            EXPECT_EQ(regs.d[0], expected[code] ? 0xFFU : 0U) << "cc " << code << " ccr " << flags;
            EXPECT_EQ(cycles, expected[code] ? 6U : 4U);
        }
    }
}

TEST_F(M68kTest, BranchDisplacementsAndCycles) {
    EXPECT_EQ(run({0x6010}), 10U); // BRA.S +16
    EXPECT_EQ(regs.pc, kCode + 2 + 16);

    regs.pc = kCode;
    EXPECT_EQ(run({0x6000, 0xFF00}), 10U); // BRA.W -256
    EXPECT_EQ(regs.pc, kCode + 2 - 256);

    regs.pc = kCode;
    EXPECT_EQ(run({0x6710}), 8U); // BEQ.S, not taken
    EXPECT_EQ(regs.pc, kCode + 2);

    regs.pc = kCode;
    EXPECT_EQ(run({0x6700, 0x0010}), 12U); // BEQ.W, not taken
    EXPECT_EQ(regs.pc, kCode + 4);
}

TEST_F(M68kTest, DbraLoopsUntilCounterIsMinusOne) {
    regs.d[0] = 0xABCD0001;
    load({0x51C8, 0xFFFE}); // DBRA D0,self
    EXPECT_EQ(step(), 10U);
    EXPECT_EQ(regs.pc, kCode);
    EXPECT_EQ(regs.d[0], 0xABCD0000U);
    EXPECT_EQ(step(), 14U);
    EXPECT_EQ(regs.pc, kCode + 4);
    EXPECT_EQ(regs.d[0], 0xABCDFFFFU); // only the low word counts
}

TEST_F(M68kTest, DbccExitsWhenConditionIsMet) {
    regs.sr |= Z;
    regs.d[0] = 5;
    EXPECT_EQ(run({0x57C8, 0xFFFE}), 12U); // DBEQ
    EXPECT_EQ(regs.pc, kCode + 4);
    EXPECT_EQ(regs.d[0], 5U);
}

// --- Stack ---

TEST_F(M68kTest, SubroutineCallAndReturn) {
    bus.write16(0x3000, 0x4E75);                 // RTS
    load({0x4EB9, 0x0000, 0x3000});              // JSR $3000
    EXPECT_EQ(step(), 20U);
    EXPECT_EQ(regs.pc, 0x3000U);
    EXPECT_EQ(regs.a[7], kSsp - 4);
    EXPECT_EQ(bus.read32(kSsp - 4), kCode + 6);
    EXPECT_EQ(step(), 16U);
    EXPECT_EQ(regs.pc, kCode + 6);
    EXPECT_EQ(regs.a[7], kSsp);
}

TEST_F(M68kTest, BsrPushesAddressAfterItsDisplacement) {
    EXPECT_EQ(run({0x6110}), 18U);
    EXPECT_EQ(bus.read32(regs.a[7]), kCode + 2);
    EXPECT_EQ(regs.pc, kCode + 2 + 16);

    regs.pc = kCode;
    EXPECT_EQ(run({0x6100, 0x0100}), 18U);
    EXPECT_EQ(bus.read32(regs.a[7]), kCode + 4);
    EXPECT_EQ(regs.pc, kCode + 2 + 0x100);
}

TEST_F(M68kTest, LinkAndUnlinkFrame) {
    regs.a[6] = 0xCAFEBABE;
    load({0x4E56, 0xFFF0, 0x4E5E}); // LINK A6,#-16 ; UNLK A6
    EXPECT_EQ(step(), 16U);
    EXPECT_EQ(regs.a[6], kSsp - 4);
    EXPECT_EQ(regs.a[7], kSsp - 4 - 16);
    EXPECT_EQ(bus.read32(kSsp - 4), 0xCAFEBABEU);
    EXPECT_EQ(step(), 12U);
    EXPECT_EQ(regs.a[6], 0xCAFEBABEU);
    EXPECT_EQ(regs.a[7], kSsp);
}

TEST_F(M68kTest, LinkA7PushesDecrementedPointer) {
    run({0x4E57, 0xFFF0});
    EXPECT_EQ(bus.read32(kSsp - 4), kSsp - 4);
    EXPECT_EQ(regs.a[7], kSsp - 4 - 16);
}

TEST_F(M68kTest, PeaPushesAddress) {
    regs.a[0] = kData;
    EXPECT_EQ(run({0x4868, 0x0010}), 16U); // PEA 16(A0)
    EXPECT_EQ(bus.read32(regs.a[7]), kData + 16);
}

TEST_F(M68kTest, MovemSavesAndRestoresRegisters) {
    for (uint32_t i = 0; i < 8; ++i) {
        regs.d[i] = 0xD0000000 + i;
    }
    for (uint32_t i = 0; i < 7; ++i) {
        regs.a[i] = 0xA0000000 + i;
    }
    const M68000::Registers before = regs;
    load({0x48E7, 0xFFFE, 0x4CDF, 0x7FFF}); // MOVEM.L D0-A6,-(A7) ; MOVEM.L (A7)+,D0-A6
    EXPECT_EQ(step(), 8U + 8 * 15);
    EXPECT_EQ(regs.a[7], kSsp - 60);
    EXPECT_EQ(bus.read32(kSsp - 60), 0xD0000000U); // D0 at the lowest address
    EXPECT_EQ(bus.read32(kSsp - 4), 0xA0000006U);

    M68000::Registers cleared = regs;
    cleared.d = {};
    for (uint32_t i = 0; i < 7; ++i) {
        cleared.a[i] = 0;
    }
    cpu.setRegisters(cleared);
    EXPECT_EQ(step(), 12U + 8 * 15);
    EXPECT_EQ(regs.d, before.d);
    EXPECT_EQ(regs.a, before.a);
}

TEST_F(M68kTest, MovemWordSignExtendsLoads) {
    regs.a[0] = kData;
    bus.write16(kData, 0x8000);
    bus.write16(kData + 2, 0x7FFF);
    EXPECT_EQ(run({0x4C90, 0x0201}), 20U); // MOVEM.W (A0),D0/A1
    EXPECT_EQ(regs.d[0], 0xFFFF8000U);
    EXPECT_EQ(regs.a[1], 0x00007FFFU);
}

TEST_F(M68kTest, RtrRestoresOnlyConditionCodes) {
    regs.a[7] = kSsp - 6;
    bus.write16(kSsp - 6, 0xFFFF);
    bus.write32(kSsp - 4, 0x3000);
    EXPECT_EQ(run({0x4E77}), 20U);
    EXPECT_EQ(regs.sr, 0x201F);
    EXPECT_EQ(regs.pc, 0x3000U);
    EXPECT_EQ(regs.a[7], kSsp);
}

// --- Privilege ---

TEST_F(M68kTest, ModesUseSeparateStacks) {
    bus.write16(handler(32), 0x4E73); // RTE
    enterUserMode();
    load({0x4E40}); // TRAP #0
    EXPECT_EQ(step(), 34U);
    EXPECT_TRUE(regs.isSupervisor());
    EXPECT_EQ(regs.pc, handler(32));
    EXPECT_EQ(regs.a[7], kSsp - 6);
    EXPECT_EQ(regs.usp(), kUsp);
    EXPECT_EQ(bus.read16(kSsp - 6), 0x0000); // SR before the trap
    EXPECT_EQ(bus.read32(kSsp - 4), kCode + 2);
    EXPECT_EQ(step(), 20U);
    EXPECT_FALSE(regs.isSupervisor());
    EXPECT_EQ(regs.pc, kCode + 2);
    EXPECT_EQ(regs.a[7], kUsp);
    EXPECT_EQ(regs.ssp(), kSsp);
}

TEST_F(M68kTest, PrivilegedInstructionsTrapInUserMode) {
    const std::vector<std::vector<uint16_t>> programs{
        {0x46FC, 0x2700}, {0x007C, 0x0700}, {0x027C, 0x0000}, {0x0A7C, 0x2000}, // to SR
        {0x4E60}, {0x4E68}, {0x4E70}, {0x4E72, 0x2000}, {0x4E73}};              // USP...RTE
    for (const auto& program : programs) {
        regs = {};
        regs.pc = kCode;
        enterUserMode();
        load({program[0], program.size() > 1 ? program[1] : uint16_t{0x4E71}});
        EXPECT_EQ(step(), 34U) << std::hex << program[0];
        EXPECT_EQ(regs.pc, handler(8)) << std::hex << program[0];
        EXPECT_EQ(bus.read32(regs.a[7] + 2), kCode); // the instruction itself
    }
}

TEST_F(M68kTest, MoveToSrSwitchesStack) {
    EXPECT_EQ(run({0x46FC, 0x0000}), 16U);
    EXPECT_EQ(regs.a[7], kUsp);
    EXPECT_EQ(regs.ssp(), kSsp);
}

// --- Exceptions ---

struct ExceptionCase {
    std::string name;
    uint16_t opcode;
    uint32_t vector;
    uint32_t returnOffset;
    uint32_t cycles;
};

class M68kException : public M68kTest, public ::testing::WithParamInterface<ExceptionCase> {};

TEST_P(M68kException, StacksFrameAndJumps) {
    const ExceptionCase& test = GetParam();
    regs.sr = 0x2002; // V set, for TRAPV
    regs.d[0] = 10;
    EXPECT_EQ(run({test.opcode}), test.cycles);
    EXPECT_EQ(regs.pc, handler(test.vector));
    EXPECT_EQ(regs.a[7], kSsp - 6);
    EXPECT_EQ(bus.read32(kSsp - 4), kCode + test.returnOffset);
}

INSTANTIATE_TEST_SUITE_P(
    , M68kException,
    ::testing::Values(ExceptionCase{"Illegal", 0x4AFC, 4, 0, 34},
                      ExceptionCase{"ZeroDivide", 0x80C1, 5, 2, 38},
                      ExceptionCase{"ChkUpperBound", 0x4181, 6, 2, 38},
                      ExceptionCase{"Trapv", 0x4E76, 7, 2, 34},
                      ExceptionCase{"LineA", 0xA000, 10, 0, 34},
                      ExceptionCase{"LineF", 0xF000, 11, 0, 34},
                      ExceptionCase{"Trap15", 0x4E4F, 47, 2, 34}),
    [](const auto& info) { return info.param.name; });

TEST_F(M68kTest, InvalidEncodingsAreIllegal) {
    const uint16_t opcodes[] = {
        0x1008, // MOVE.B A0,D0
        0x1040, // MOVEA.B D0,A0
        0x35C0, // MOVE.W D0,d16(PC)
        0x0648, // ADDI.W #,A0
        0x003A, // ORI.B #,d16(PC)
        0x0C3A, // CMPI.B #,d16(PC): 68010 and later
        0x083C, // BTST #,#
        0x41C0, // LEA D0,A0
        0x41D8, // LEA (A0)+,A0
        0x4848, // PEA A0 (BKPT on the 68010)
        0x42C0, // MOVE CCR,D0: 68010 and later
        0x4A48, // TST.W A0
        0x4C18, // MULU.L: 68020 and later
        0x4EC0, // JMP D0
        0x5008, // ADDQ.B #8,A0
        0x7100, // MOVEQ with bit 8 set
        0x8140, // PACK: 68020 and later
        0xB1FD, // CMPA.L with an invalid mode
        0xE8D0, // BFTST: 68020 and later
    };
    for (const uint16_t opcode : opcodes) {
        regs = {};
        regs.sr = 0x2000;
        regs.a[7] = kSsp;
        regs.pc = kCode;
        run({opcode});
        EXPECT_EQ(regs.pc, handler(4)) << std::hex << opcode;
    }
}

TEST_F(M68kTest, AddressErrorStacksLongFrame) {
    regs.a[0] = kData + 1;
    EXPECT_EQ(run({0x3010}), 58U); // MOVE.W (A0),D0
    EXPECT_EQ(regs.pc, handler(3));
    EXPECT_EQ(regs.a[7], kSsp - 14);
    EXPECT_EQ(bus.read16(kSsp - 14) & 0x1F, 0x15); // read, supervisor data
    EXPECT_EQ(bus.read32(kSsp - 12), kData + 1);
    EXPECT_EQ(bus.read16(kSsp - 8), 0x3010);
    EXPECT_EQ(bus.read16(kSsp - 6), 0x2000);
}

TEST_F(M68kTest, JumpToOddAddressIsAnAddressError) {
    regs.a[0] = 0x3001;
    run({0x4ED0}); // JMP (A0)
    EXPECT_EQ(regs.pc, handler(3));
    EXPECT_EQ(bus.read16(kSsp - 14) & 0x1F, 0x16); // read, supervisor program
}

TEST_F(M68kTest, DoubleFaultHalts) {
    regs.a[0] = kData + 1;
    regs.a[7] = kSsp + 1; // the exception frame cannot be written either
    run({0x3010});
    EXPECT_TRUE(cpu.isHalted());
    cpu.setInterruptLevel(7);
    EXPECT_GT(cpu.step(), 0U);
    EXPECT_TRUE(cpu.isHalted());

    bus.write32(0, kSsp);
    bus.write32(4, kCode);
    cpu.reset();
    EXPECT_FALSE(cpu.isHalted());
}

TEST_F(M68kTest, TraceFollowsEachInstruction) {
    regs.sr |= M68000::kTrace;
    load({0x7001, 0x7002}); // MOVEQ #1,D0 ; MOVEQ #2,D0
    EXPECT_EQ(step(), 4U);
    EXPECT_EQ(regs.d[0], 1U);
    EXPECT_EQ(step(), 34U);
    EXPECT_EQ(regs.pc, handler(9));
    EXPECT_EQ(bus.read32(kSsp - 4), kCode + 2);
    EXPECT_EQ(bus.read16(kSsp - 6), 0xA000);
    EXPECT_EQ(regs.sr & M68000::kTrace, 0);
}

// --- Interrupts ---

TEST_F(M68kTest, InterruptLevelsRespectMask) {
    for (uint32_t mask = 0; mask < 8; ++mask) {
        for (uint32_t level = 0; level < 8; ++level) {
            M68000 fresh(bus);
            M68000::Registers r = regs;
            r.sr = static_cast<uint16_t>(0x2000 | (mask << 8));
            bus.write16(kCode, 0x4E71); // NOP
            fresh.setRegisters(r);
            fresh.setInterruptLevel(level);
            const uint32_t cycles = fresh.step();
            const bool accepted = level > mask || level == 7; // 7 cannot be masked
            EXPECT_EQ(cycles, accepted ? 44U : 4U) << "mask " << mask << " level " << level;
            if (accepted) {
                EXPECT_EQ(fresh.programCounter(), handler(24 + level));
                EXPECT_EQ((fresh.registers().sr >> 8) & 7U, level);
                EXPECT_EQ(bus.read32(kSsp - 4), kCode);
                EXPECT_EQ(bus.read16(kSsp - 6), r.sr);
            }
        }
    }
}

TEST_F(M68kTest, HeldLevelSevenTriggersOnlyOnce) {
    regs.sr = 0x2700;
    bus.write16(handler(31), 0x4E71);
    load({0x4E71});
    cpu.setInterruptLevel(7);
    EXPECT_EQ(step(), 44U);
    EXPECT_EQ(step(), 4U); // NOP in the handler
    cpu.setInterruptLevel(0);
    cpu.setInterruptLevel(7);
    EXPECT_EQ(step(), 44U);
}

TEST_F(M68kTest, AcknowledgeSuppliesVectorAndReleasesLine) {
    std::vector<uint32_t> levels;
    cpu.setInterruptAcknowledge([&](uint32_t level) {
        levels.push_back(level);
        cpu.setInterruptLevel(0);
        return uint8_t{0x40};
    });
    bus.write16(handler(0x40), 0x4E73); // RTE
    load({0x4E71});
    cpu.setInterruptLevel(2);
    EXPECT_EQ(step(), 44U);
    EXPECT_EQ(regs.pc, handler(0x40));
    step();
    EXPECT_EQ(regs.pc, kCode);
    EXPECT_EQ(step(), 4U); // not interrupted again
    EXPECT_EQ(levels, std::vector<uint32_t>{2});
}

// Returns inverted bits for program accesses, like a board that encrypts instructions.
class SplitBus final : public IBus {
public:
    uint8_t read8(uint32_t address) override { return ram.read8(address); }
    uint16_t read16(uint32_t address) override { return ram.read16(address); }
    uint32_t read32(uint32_t address) override { return ram.read32(address); }
    uint8_t fetch8(uint32_t address) override {
        return static_cast<uint8_t>(~ram.read8(address));
    }
    uint16_t fetch16(uint32_t address) override {
        return static_cast<uint16_t>(~ram.read16(address));
    }
    void write8(uint32_t address, uint8_t value) override { ram.write8(address, value); }
    void write16(uint32_t address, uint16_t value) override { ram.write16(address, value); }
    void write32(uint32_t address, uint32_t value) override { ram.write32(address, value); }

    RamBus ram;
};

TEST(M68kAddressSpaces, OnlyProgramAccessesUseFetch) {
    SplitBus bus;
    const auto putCode = [&](uint32_t address, std::initializer_list<uint32_t> words) {
        for (const uint32_t word : words) {
            bus.write16(address, static_cast<uint16_t>(~word));
            address += 2;
        }
    };
    putCode(0, {0x0000, 0x8000, 0x0000, 0x1000}); // reset vector
    putCode(0x1000, {
                        0x303A, 0x0FFE,         // move.w $2000(pc),d0
                        0x123A, 0x0FFB,         // move.b $2001(pc),d1
                        0x3438, 0x2000,         // move.w $2000.w,d2
                        0x1638, 0x2001,         // move.b $2001.w,d3
                        0x4EB8, 0x1100,         // jsr    $1100.w
                        0x4E41,                 // trap   #1
                    });
    putCode(0x1100, {0x4E75}); // rts
    bus.write16(0x2000, 0x1234);
    bus.write32(0x84, 0x3000); // the other vectors are data

    M68000 cpu(bus);
    cpu.reset();
    EXPECT_EQ(cpu.registers().a[7], 0x8000U);
    for (int i = 0; i < 7; ++i) {
        cpu.step();
    }
    EXPECT_EQ(cpu.registers().d[0] & 0xFFFF, 0xEDCBU);
    EXPECT_EQ(cpu.registers().d[1] & 0xFF, 0xCBU);
    EXPECT_EQ(cpu.registers().d[2] & 0xFFFF, 0x1234U);
    EXPECT_EQ(cpu.registers().d[3] & 0xFF, 0x34U);
    EXPECT_EQ(cpu.programCounter(), 0x3000U); // the stack is data too
}

TEST_F(M68kTest, StopWaitsForUnmaskedInterrupt) {
    load({0x4E72, 0x2300}); // STOP #$2300
    EXPECT_EQ(step(), 4U);
    EXPECT_TRUE(cpu.isStopped());
    EXPECT_EQ(regs.sr, 0x2300);
    cpu.setInterruptLevel(3); // masked
    EXPECT_EQ(step(), 4U);
    EXPECT_TRUE(cpu.isStopped());
    cpu.setInterruptLevel(4);
    EXPECT_EQ(step(), 44U);
    EXPECT_FALSE(cpu.isStopped());
    EXPECT_EQ(regs.pc, handler(28));
    EXPECT_EQ(bus.read32(kSsp - 4), kCode + 4); // resumes after STOP
}

} // namespace
} // namespace emu
