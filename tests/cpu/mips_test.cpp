#include "cpu/mips_r3000a/mips_r3000a.hpp"

#include <gtest/gtest.h>

#include <initializer_list>
#include <utility>
#include <vector>

namespace emu {
namespace {

using Exception = R3000A::Exception;

constexpr uint32_t kCode = 0x80001000;
constexpr uint32_t kData = 0x80004000;
constexpr uint32_t kStack = 0x8000FFF0;
constexpr uint32_t kVector = 0x80000080;
constexpr uint32_t kBootVector = 0xBFC00180;
constexpr uint32_t kUncached = 0x20000000; // from the cached to the uncached view

// Register numbers, with the usual names.
constexpr uint32_t zero = 0, v0 = 2, a0 = 4, a1 = 5, t0 = 8, t1 = 9, t2 = 10, sp = 29, ra = 31;

// --- Assembler ---

constexpr uint32_t special(uint32_t function, uint32_t rd, uint32_t rs, uint32_t rt,
                           uint32_t shift = 0) {
    return (rs << 21) | (rt << 16) | (rd << 11) | (shift << 6) | function;
}
constexpr uint32_t withImmediate(uint32_t primary, uint32_t rt, uint32_t rs, uint32_t value) {
    return (primary << 26) | (rs << 21) | (rt << 16) | (value & 0xFFFF);
}
constexpr uint32_t kNop = 0;
constexpr uint32_t kSyscall = 0x0C;
constexpr uint32_t kRfe = 0x42000010;
constexpr uint32_t addu(uint32_t rd, uint32_t rs, uint32_t rt) { return special(0x21, rd, rs, rt); }
constexpr uint32_t add(uint32_t rd, uint32_t rs, uint32_t rt) { return special(0x20, rd, rs, rt); }
constexpr uint32_t sub(uint32_t rd, uint32_t rs, uint32_t rt) { return special(0x22, rd, rs, rt); }
constexpr uint32_t mfhi(uint32_t rd) { return special(0x10, rd, 0, 0); }
constexpr uint32_t mflo(uint32_t rd) { return special(0x12, rd, 0, 0); }
constexpr uint32_t mult(uint32_t rs, uint32_t rt) { return special(0x18, 0, rs, rt); }
constexpr uint32_t multu(uint32_t rs, uint32_t rt) { return special(0x19, 0, rs, rt); }
constexpr uint32_t div(uint32_t rs, uint32_t rt) { return special(0x1A, 0, rs, rt); }
constexpr uint32_t divu(uint32_t rs, uint32_t rt) { return special(0x1B, 0, rs, rt); }
constexpr uint32_t jr(uint32_t rs) { return special(0x08, 0, rs, 0); }
constexpr uint32_t jalr(uint32_t rd, uint32_t rs) { return special(0x09, rd, rs, 0); }
constexpr uint32_t jal(uint32_t target) { return (3U << 26) | ((target >> 2) & 0x03FFFFFF); }
constexpr uint32_t beq(uint32_t rs, uint32_t rt, uint32_t words) {
    return withImmediate(0x04, rt, rs, words);
}
constexpr uint32_t bne(uint32_t rs, uint32_t rt, uint32_t words) {
    return withImmediate(0x05, rt, rs, words);
}
constexpr uint32_t bltzal(uint32_t rs, uint32_t words) { return withImmediate(1, 0x10, rs, words); }
constexpr uint32_t addiu(uint32_t rt, uint32_t rs, uint32_t value) {
    return withImmediate(0x09, rt, rs, value);
}
constexpr uint32_t lb(uint32_t rt, uint32_t at, uint32_t rs) {
    return withImmediate(0x20, rt, rs, at);
}
constexpr uint32_t lh(uint32_t rt, uint32_t at, uint32_t rs) {
    return withImmediate(0x21, rt, rs, at);
}
constexpr uint32_t lwl(uint32_t rt, uint32_t at, uint32_t rs) {
    return withImmediate(0x22, rt, rs, at);
}
constexpr uint32_t lw(uint32_t rt, uint32_t at, uint32_t rs) {
    return withImmediate(0x23, rt, rs, at);
}
constexpr uint32_t lbu(uint32_t rt, uint32_t at, uint32_t rs) {
    return withImmediate(0x24, rt, rs, at);
}
constexpr uint32_t lhu(uint32_t rt, uint32_t at, uint32_t rs) {
    return withImmediate(0x25, rt, rs, at);
}
constexpr uint32_t lwr(uint32_t rt, uint32_t at, uint32_t rs) {
    return withImmediate(0x26, rt, rs, at);
}
constexpr uint32_t sb(uint32_t rt, uint32_t at, uint32_t rs) {
    return withImmediate(0x28, rt, rs, at);
}
constexpr uint32_t sh(uint32_t rt, uint32_t at, uint32_t rs) {
    return withImmediate(0x29, rt, rs, at);
}
constexpr uint32_t swl(uint32_t rt, uint32_t at, uint32_t rs) {
    return withImmediate(0x2A, rt, rs, at);
}
constexpr uint32_t sw(uint32_t rt, uint32_t at, uint32_t rs) {
    return withImmediate(0x2B, rt, rs, at);
}
constexpr uint32_t swr(uint32_t rt, uint32_t at, uint32_t rs) {
    return withImmediate(0x2E, rt, rs, at);
}
constexpr uint32_t mfc0(uint32_t rt, uint32_t rd) { return 0x40000000 | (rt << 16) | (rd << 11); }
constexpr uint32_t mtc0(uint32_t rt, uint32_t rd) { return 0x40800000 | (rt << 16) | (rd << 11); }
constexpr uint32_t mfc2(uint32_t rt, uint32_t rd) { return 0x48000000 | (rt << 16) | (rd << 11); }
constexpr uint32_t mtc2(uint32_t rt, uint32_t rd) { return 0x48800000 | (rt << 16) | (rd << 11); }
constexpr uint32_t ctc2(uint32_t rt, uint32_t rd) { return 0x48C00000 | (rt << 16) | (rd << 11); }
constexpr uint32_t cop2(uint32_t command) { return 0x4A000000 | command; }

// --- Fixture ---

// 64 KB of little-endian memory. Everything else is a bus error.
class MipsBus final : public IBus {
public:
    uint8_t read8(uint32_t address) override { return static_cast<uint8_t>(read(address, 1)); }
    uint16_t read16(uint32_t address) override { return static_cast<uint16_t>(read(address, 2)); }
    uint32_t read32(uint32_t address) override { return read(address, 4); }
    uint32_t fetch32(uint32_t address) override {
        fetches.push_back(address);
        cpu->addWaitStates(fetchWait);
        return peek(address, 4);
    }
    void write8(uint32_t address, uint8_t value) override { write(address, 1, value); }
    void write16(uint32_t address, uint16_t value) override { write(address, 2, value); }
    void write32(uint32_t address, uint32_t value) override { write(address, 4, value); }

    uint32_t peek(uint32_t address, uint32_t size) {
        uint32_t value = 0;
        for (uint32_t i = 0; i < size; ++i) {
            if (address + i >= data.size()) {
                cpu->signalBusError();
                return 0xDEADDEAD;
            }
            value |= uint32_t{data[address + i]} << (i * 8);
        }
        return value;
    }
    void poke(uint32_t address, uint32_t size, uint32_t value) {
        for (uint32_t i = 0; i < size; ++i) {
            if (address + i >= data.size()) {
                cpu->signalBusError();
                return;
            }
            data[address + i] = static_cast<uint8_t>(value >> (i * 8));
        }
    }

    std::vector<uint8_t> data = std::vector<uint8_t>(0x10000);
    std::vector<uint32_t> fetches;
    std::vector<std::pair<uint32_t, uint32_t>> dataAccesses; // address, size
    uint32_t fetchWait = 0;
    uint32_t dataWait = 0;
    R3000A* cpu = nullptr;

private:
    uint32_t read(uint32_t address, uint32_t size) {
        dataAccesses.emplace_back(address, size);
        cpu->addWaitStates(dataWait);
        return peek(address, size);
    }
    void write(uint32_t address, uint32_t size, uint32_t value) {
        dataAccesses.emplace_back(address, size);
        cpu->addWaitStates(dataWait);
        poke(address, size, value);
    }
};

class TestUnit final : public R3000A::Coprocessor2 {
public:
    uint32_t readData(uint32_t number) override { return data.at(number); }
    void writeData(uint32_t number, uint32_t value) override { data.at(number) = value; }
    uint32_t readControl(uint32_t number) override { return control.at(number); }
    void writeControl(uint32_t number, uint32_t value) override { control.at(number) = value; }
    uint32_t execute(uint32_t command) override {
        commands.push_back(command);
        return 15;
    }

    std::vector<uint32_t> data = std::vector<uint32_t>(32);
    std::vector<uint32_t> control = std::vector<uint32_t>(32);
    std::vector<uint32_t> commands;
};

class MipsTest : public ::testing::Test {
protected:
    MipsTest() {
        bus.cpu = &cpu;
        regs.pc = kCode;
        regs.gpr[sp] = kStack;
    }

    uint32_t& gpr(uint32_t number) { return regs.gpr.at(number); }

    static uint32_t physical(uint32_t address) { return address & 0x1FFFFFFF; }
    void assemble(uint32_t address, std::initializer_list<uint32_t> program) {
        for (const uint32_t opcode : program) {
            bus.poke(physical(address), 4, opcode);
            address += 4;
        }
    }
    // Executes a program from `regs`, one step per instruction, and copies the result back.
    uint32_t run(std::initializer_list<uint32_t> program) {
        assemble(regs.pc, program);
        cpu.setRegisters(regs);
        return step(static_cast<uint32_t>(program.size()));
    }
    uint32_t step(uint32_t count = 1) {
        uint32_t cycles = 0;
        for (uint32_t i = 0; i < count; ++i) {
            cycles += cpu.step();
        }
        regs = cpu.registers();
        return cycles;
    }
    // Checks the state after an exception, and goes back to the initial program.
    void expectException(Exception code, uint32_t epc, uint32_t vector = kVector) {
        EXPECT_EQ(regs.pc, vector);
        EXPECT_EQ((regs.cause >> 2) & 31, static_cast<uint32_t>(code));
        EXPECT_EQ(regs.epc, epc);
    }
    void restart() {
        regs.pc = kCode;
        regs.branch = {};
        regs.load = {};
        regs.status = 0;
        regs.cause = 0;
        cpu.setRegisters(regs);
    }

    MipsBus bus;
    TestUnit unit;
    R3000A cpu{bus, &unit};
    R3000A::Registers regs;
};

// --- Reset and registers ---

TEST_F(MipsTest, ResetStartsInBootRom) {
    cpu.setInterruptLevel(1);
    cpu.reset();
    EXPECT_EQ(cpu.programCounter(), 0xBFC00000U);
    EXPECT_EQ(cpu.registers().status, R3000A::kBootVectors);
    EXPECT_EQ(cpu.registers().cause, R3000A::kHardwareInterrupt);
    EXPECT_EQ(cpu.cacheControl(), 0U);
}

TEST_F(MipsTest, AllRegistersWorkExceptZero) {
    for (uint32_t i = 0; i < 32; ++i) {
        restart();
        run({addiu(i, zero, 0x1234)});
        EXPECT_EQ(gpr(i), i == 0 ? 0U : 0x1234U) << i;
        EXPECT_EQ(regs.pc, kCode + 4);
    }
    restart();
    bus.poke(0x4000, 4, 0xFFFFFFFF);
    gpr(a0) = kData;
    run({lw(zero, 0, a0), kNop, addu(t0, zero, zero)});
    EXPECT_EQ(gpr(t0), 0U);
}

// --- Arithmetic ---

struct AluCase {
    const char* name;
    uint32_t function;
    uint32_t a; // rs
    uint32_t b; // rt
    uint32_t expected;
};

TEST_F(MipsTest, RegisterOperations) {
    const std::initializer_list<AluCase> cases{
        {"add", 0x20, 5, 0xFFFFFFFD, 2},
        {"addu", 0x21, 0xFFFFFFFF, 2, 1},
        {"sub", 0x22, 3, 5, 0xFFFFFFFE},
        {"subu", 0x23, 0x80000000, 1, 0x7FFFFFFF},
        {"and", 0x24, 0xFF00FF00, 0x0FF00FF0, 0x0F000F00},
        {"or", 0x25, 0xFF00FF00, 0x0FF00FF0, 0xFFF0FFF0},
        {"xor", 0x26, 0xFF00FF00, 0x0FF00FF0, 0xF0F0F0F0},
        {"nor", 0x27, 0xFF00FF00, 0x0FF00FF0, 0x000F000F},
        {"slt", 0x2A, 0xFFFFFFFF, 0, 1},
        {"slt equal", 0x2A, 7, 7, 0},
        {"sltu", 0x2B, 0xFFFFFFFF, 0, 0},
        {"sltu less", 0x2B, 0, 0xFFFFFFFF, 1},
        {"sllv", 0x04, 0x24, 0x80000001, 0x10}, // only 5 bits of the amount count
        {"srlv", 0x06, 0x24, 0x80000001, 0x08000000},
        {"srav", 0x07, 0x24, 0x80000001, 0xF8000000},
    };
    for (const AluCase& test : cases) {
        restart();
        gpr(a0) = test.a;
        gpr(a1) = test.b;
        EXPECT_EQ(run({special(test.function, t0, a0, a1)}), 1U) << test.name;
        EXPECT_EQ(gpr(t0), test.expected) << test.name;
        EXPECT_EQ(regs.pc, kCode + 4) << test.name;
        EXPECT_EQ(gpr(sp), kStack) << test.name;
    }
}

TEST_F(MipsTest, ShiftsAndImmediates) {
    gpr(a0) = 0x80000010;
    run({special(0x00, 16, 0, a0, 4), special(0x02, 17, 0, a0, 4), special(0x03, 18, 0, a0, 4),
         addiu(19, a0, 0xFFF0), withImmediate(0x0A, 20, a0, 0xFFFF),
         withImmediate(0x0B, 21, a0, 0xFFFF), withImmediate(0x0C, 22, a0, 0xFFFF),
         withImmediate(0x0D, 23, a0, 0xFF00), withImmediate(0x0E, 24, a0, 0xFFFF),
         withImmediate(0x0F, 25, 0, 0xABCD)});
    EXPECT_EQ(gpr(16), 0x00000100U); // sll
    EXPECT_EQ(gpr(17), 0x08000001U); // srl
    EXPECT_EQ(gpr(18), 0xF8000001U); // sra
    EXPECT_EQ(gpr(19), 0x80000000U); // addiu: sign-extended
    EXPECT_EQ(gpr(20), 1U);          // slti
    EXPECT_EQ(gpr(21), 1U);          // sltiu: sign-extended, then unsigned
    EXPECT_EQ(gpr(22), 0x00000010U); // andi: zero-extended
    EXPECT_EQ(gpr(23), 0x8000FF10U); // ori
    EXPECT_EQ(gpr(24), 0x8000FFEFU); // xori
    EXPECT_EQ(gpr(25), 0xABCD0000U); // lui
}

// The CPU has no flags: signed overflow is an exception, and the result is not written.
TEST_F(MipsTest, SignedOverflowTraps) {
    const std::initializer_list<std::pair<uint32_t, std::pair<uint32_t, uint32_t>>> cases{
        {add(t0, a0, a1), {0x7FFFFFFF, 1}},
        {add(t0, a0, a1), {0x80000000, 0xFFFFFFFF}},
        {sub(t0, a0, a1), {0x80000000, 1}},
        {sub(t0, a0, a1), {0, 0x80000000}},
        {withImmediate(0x08, t0, a0, 1), {0x7FFFFFFF, 0}},
    };
    for (const auto& [opcode, operands] : cases) {
        restart();
        gpr(t0) = 0x55;
        gpr(a0) = operands.first;
        gpr(a1) = operands.second;
        run({opcode});
        expectException(Exception::Overflow, kCode);
        EXPECT_EQ(gpr(t0), 0x55U);
    }
}

// --- Multiplier ---

TEST_F(MipsTest, MultipliesAndDivides) {
    struct Case {
        uint32_t opcode, a, b, hi, lo;
    };
    const std::initializer_list<Case> cases{
        {mult(a0, a1), 0xFFFFFFFF, 2, 0xFFFFFFFF, 0xFFFFFFFE},
        {mult(a0, a1), 0x80000000, 0x80000000, 0x40000000, 0},
        {multu(a0, a1), 0xFFFFFFFF, 2, 1, 0xFFFFFFFE},
        {div(a0, a1), 0xFFFFFFF9, 2, 0xFFFFFFFF, 0xFFFFFFFD}, // -7 / 2: towards zero
        {div(a0, a1), 7, 0, 7, 0xFFFFFFFF},
        {div(a0, a1), 0xFFFFFFF9, 0, 0xFFFFFFF9, 1},
        {div(a0, a1), 0x80000000, 0xFFFFFFFF, 0, 0x80000000},
        {divu(a0, a1), 0xFFFFFFF9, 2, 1, 0x7FFFFFFC},
        {divu(a0, a1), 7, 0, 7, 0xFFFFFFFF},
    };
    for (const Case& test : cases) {
        restart();
        gpr(a0) = test.a;
        gpr(a1) = test.b;
        run({test.opcode, mfhi(t0), mflo(t1)});
        EXPECT_EQ(gpr(t0), test.hi);
        EXPECT_EQ(gpr(t1), test.lo);
        EXPECT_EQ(regs.hi, test.hi);
        EXPECT_EQ(regs.lo, test.lo);
    }
    restart();
    gpr(a0) = 0x12345678;
    run({special(0x11, 0, a0, 0), special(0x13, 0, a0, 0)}); // mthi, mtlo
    EXPECT_EQ(regs.hi, 0x12345678U);
    EXPECT_EQ(regs.lo, 0x12345678U);
}

TEST_F(MipsTest, ReadingResultWaitsForMultiplier) {
    struct Case {
        uint32_t opcode, a, cycles;
    };
    const std::initializer_list<Case> cases{
        {multu(a0, a1), 0x7FF, 6},       {multu(a0, a1), 0x800, 9},
        {multu(a0, a1), 0xFFFFF, 9},     {multu(a0, a1), 0x100000, 13},
        {multu(a0, a1), 0xFFFFFFFF, 13}, {mult(a0, a1), 0xFFFFF800, 6},
        {mult(a0, a1), 0xFFFFF7FF, 9},   {mult(a0, a1), 0x80000000, 13},
        {div(a0, a1), 1, 36},            {divu(a0, a1), 1, 36},
    };
    for (const Case& test : cases) {
        restart();
        gpr(a0) = test.a;
        gpr(a1) = 3;
        EXPECT_EQ(run({test.opcode}), 1U);
        // Other instructions run in the meantime.
        EXPECT_EQ(run({kNop, kNop, mflo(t0)}), 2 + (test.cycles - 2) + 1) << test.cycles;
        EXPECT_EQ(run({mfhi(t0)}), 1U);
    }
    restart();
    EXPECT_EQ(run({multu(zero, a1), kNop, kNop, kNop, kNop, kNop, kNop, mflo(t0)}), 8U);
}

// --- Branches ---

TEST_F(MipsTest, DelaySlotRunsBeforeTarget) {
    gpr(t0) = 1;
    run({beq(zero, zero, 4)});
    EXPECT_EQ(regs.pc, kCode + 4);
    EXPECT_TRUE(regs.branch.isPending);
    run({addiu(t0, t0, 1)});
    EXPECT_EQ(gpr(t0), 2U);
    EXPECT_EQ(regs.pc, kCode + 4 + 16);
    EXPECT_FALSE(regs.branch.isPending);

    restart();
    run({bne(zero, zero, 4), addiu(t0, t0, 1)}); // not taken
    EXPECT_EQ(gpr(t0), 3U);
    EXPECT_EQ(regs.pc, kCode + 8);
}

TEST_F(MipsTest, BranchConditions) {
    constexpr uint32_t kNegative = 0xFFFFFFFF;
    struct Case {
        uint32_t primary, rt, value;
        bool isTaken;
    };
    const std::initializer_list<Case> cases{
        {0x06, 0, kNegative, true}, {0x06, 0, 0, true},  {0x06, 0, 1, false}, // blez
        {0x07, 0, kNegative, false}, {0x07, 0, 0, false}, {0x07, 0, 1, true},  // bgtz
        {0x01, 0, kNegative, true}, {0x01, 0, 0, false},                     // bltz
        {0x01, 1, kNegative, false}, {0x01, 1, 0, true},                      // bgez
    };
    for (const Case& test : cases) {
        restart();
        gpr(a0) = test.value;
        gpr(ra) = 0;
        run({withImmediate(test.primary, test.rt, a0, 0xFFF0), kNop});
        EXPECT_EQ(regs.pc, test.isTaken ? kCode + 4 - 64 : kCode + 8) << test.primary;
        EXPECT_EQ(gpr(ra), 0U);
    }
}

TEST_F(MipsTest, CallsAndReturns) {
    run({jal(0x80002000), addiu(sp, sp, 0xFFE8)}); // the stack is adjusted in the slot
    EXPECT_EQ(regs.pc, 0x80002000U);
    EXPECT_EQ(gpr(ra), kCode + 8);
    EXPECT_EQ(gpr(sp), kStack - 24);
    run({jr(ra), addiu(sp, sp, 24)});
    EXPECT_EQ(regs.pc, kCode + 8);
    EXPECT_EQ(gpr(sp), kStack);

    gpr(a0) = 0x80003000;
    run({jalr(t0, a0), kNop});
    EXPECT_EQ(regs.pc, 0x80003000U);
    EXPECT_EQ(gpr(t0), kCode + 16);
}

TEST_F(MipsTest, BranchAndLinkAlwaysLinks) {
    gpr(ra) = 0xFFFFFFFF; // compared before it is written
    run({bltzal(ra, 2), kNop});
    EXPECT_EQ(regs.pc, kCode + 12);
    EXPECT_EQ(gpr(ra), kCode + 8);
    restart();
    gpr(ra) = 1;
    run({bltzal(ra, 2), kNop});
    EXPECT_EQ(regs.pc, kCode + 8);
    EXPECT_EQ(gpr(ra), kCode + 8);
}

TEST_F(MipsTest, BranchInDelaySlotRunsOneInstructionAtFirstTarget) {
    assemble(0x80002000, {addiu(t0, zero, 1), addiu(t1, zero, 1)});
    gpr(a0) = 0x80002000;
    gpr(a1) = 0x80003000;
    run({jr(a0), jr(a1)});
    EXPECT_EQ(regs.pc, 0x80002000U);
    step();
    EXPECT_EQ(regs.pc, 0x80003000U);
    EXPECT_EQ(gpr(t0), 1U);
    EXPECT_EQ(gpr(t1), 0U);
}

// --- Loads and stores ---

TEST_F(MipsTest, LoadsAreLittleEndianAndExtended) {
    bus.poke(0x4000, 4, 0x8182F384);
    gpr(a0) = kData;
    run({lw(16, 0, a0), lb(17, 1, a0), lbu(18, 1, a0), lh(19, 2, a0), lhu(20, 2, a0), lb(21, 0, a0),
         kNop});
    EXPECT_EQ(gpr(16), 0x8182F384U);
    EXPECT_EQ(gpr(17), 0xFFFFFFF3U);
    EXPECT_EQ(gpr(18), 0x000000F3U);
    EXPECT_EQ(gpr(19), 0xFFFF8182U);
    EXPECT_EQ(gpr(20), 0x00008182U);
    EXPECT_EQ(gpr(21), 0xFFFFFF84U);
    EXPECT_EQ(bus.dataAccesses.at(3), (std::pair<uint32_t, uint32_t>{0x4002, 2}));
}

TEST_F(MipsTest, StoresUseTheirOwnWidth) {
    gpr(a0) = kData + 8;
    gpr(t0) = 0x11223344;
    run({sw(t0, 0xFFF8, a0), sh(t0, 0xFFFC, a0), sb(t0, 0xFFFF, a0)});
    EXPECT_EQ(bus.peek(0x4000, 4), 0x11223344U);
    EXPECT_EQ(bus.peek(0x4004, 4), 0x44003344U);
    EXPECT_EQ(bus.dataAccesses,
              (std::vector<std::pair<uint32_t, uint32_t>>{{0x4000, 4}, {0x4004, 2}, {0x4007, 1}}));
}

TEST_F(MipsTest, LoadedValueArrivesOneInstructionLate) {
    bus.poke(0x4000, 4, 100);
    gpr(a0) = kData;
    gpr(t0) = 1;
    run({lw(t0, 0, a0), addu(t1, t0, zero), addu(t2, t0, zero)});
    EXPECT_EQ(gpr(t1), 1U); // old value
    EXPECT_EQ(gpr(t2), 100U);
}

TEST_F(MipsTest, WriteInLoadDelayWins) {
    bus.poke(0x4000, 4, 100);
    bus.poke(0x4004, 4, 200);
    gpr(a0) = kData;
    run({lw(t0, 0, a0), addiu(t0, zero, 5), kNop});
    EXPECT_EQ(gpr(t0), 5U);
    gpr(t0) = 1;
    run({lw(t0, 0, a0), lw(t0, 4, a0), addu(t1, t0, zero), kNop});
    EXPECT_EQ(gpr(t1), 1U); // the first load never arrives
    EXPECT_EQ(gpr(t0), 200U);
}

TEST_F(MipsTest, UnalignedLoadsMergeWithRegister) {
    bus.poke(0x4000, 4, 0x44332211);
    const std::vector<uint32_t> left{0x11BBCCDD, 0x2211CCDD, 0x332211DD, 0x44332211};
    const std::vector<uint32_t> right{0x44332211, 0xAA443322, 0xAABB4433, 0xAABBCC44};
    for (uint32_t i = 0; i < 4; ++i) {
        restart();
        gpr(a0) = kData;
        gpr(t0) = 0xAABBCCDD;
        gpr(t1) = 0xAABBCCDD;
        run({lwl(t0, i, a0), lwr(t1, i, a0), kNop});
        EXPECT_EQ(gpr(t0), left[i]) << i;
        EXPECT_EQ(gpr(t1), right[i]) << i;
    }
}

TEST_F(MipsTest, UnalignedStoresKeepOtherBytes) {
    const std::vector<uint32_t> left{0x444444AA, 0x4444AABB, 0x44AABBCC, 0xAABBCCDD};
    const std::vector<uint32_t> right{0xAABBCCDD, 0xBBCCDD44, 0xCCDD4444, 0xDD444444};
    for (uint32_t i = 0; i < 4; ++i) {
        restart();
        bus.poke(0x4000, 4, 0x44444444);
        bus.poke(0x4004, 4, 0x44444444);
        gpr(a0) = kData;
        gpr(t0) = 0xAABBCCDD;
        run({swl(t0, i, a0), swr(t0, 4 + i, a0)});
        EXPECT_EQ(bus.peek(0x4000, 4), left[i]) << i;
        EXPECT_EQ(bus.peek(0x4004, 4), right[i]) << i;
    }
}

TEST_F(MipsTest, UnalignedPairsTransferWholeWord) {
    for (uint32_t i = 0; i < 4; ++i) {
        restart();
        bus.poke(0x4000 + i, 4, 0x12345678);
        gpr(a0) = kData + i;
        gpr(t0) = 0xFFFFFFFF;
        // The second one sees the first, although it is in its load delay.
        run({lwl(t0, 3, a0), lwr(t0, 0, a0), kNop, swl(t0, 0x13, a0), swr(t0, 0x10, a0)});
        EXPECT_EQ(gpr(t0), 0x12345678U) << i;
        EXPECT_EQ(bus.peek(0x4010 + i, 4), 0x12345678U) << i;
    }
}

TEST_F(MipsTest, BusTimingIsAdded) {
    bus.dataWait = 5;
    gpr(a0) = kData;
    EXPECT_EQ(run({lw(t0, 0, a0)}), 6U);
    bus.fetchWait = 3;
    EXPECT_EQ(run({lw(t0, 0, a0)}), 9U);
    EXPECT_EQ(run({kNop}), 4U);
}

// --- Exceptions ---

TEST_F(MipsTest, SyscallAndReturn) {
    assemble(kVector, {mfc0(v0, 14), kNop, addiu(v0, v0, 4), jr(v0), kRfe});
    assemble(kCode, {kSyscall});
    regs.status = 0x40000000 | R3000A::kUserMode | R3000A::kInterruptEnable;
    regs.pc = 0x00001000; // the same memory, seen from user mode
    cpu.setRegisters(regs);
    step();
    expectException(Exception::Syscall, 0x00001000);
    EXPECT_EQ(regs.status, 0x4000000CU); // kernel mode, interrupts off
    step(5);
    EXPECT_EQ(regs.pc, 0x00001004U);
    EXPECT_EQ(regs.status, 0x40000003U);
}

TEST_F(MipsTest, ModeStackHasThreeLevels) {
    regs.status = 0x15; // 01 01 01
    run({kSyscall});
    EXPECT_EQ(regs.status, 0x14U);
    regs.pc = kCode;
    run({kRfe});
    EXPECT_EQ(regs.status, 0x15U);
    regs.status = 0x24;
    run({kRfe});
    EXPECT_EQ(regs.status, 0x29U); // the oldest level stays
}

TEST_F(MipsTest, BootVectorsAreInRom) {
    regs.status = R3000A::kBootVectors;
    run({0x0D}); // break
    expectException(Exception::Breakpoint, kCode, kBootVector);
}

TEST_F(MipsTest, ExceptionInDelaySlotPointsToBranch) {
    run({beq(zero, zero, 0x40), kSyscall});
    expectException(Exception::Syscall, kCode);
    EXPECT_EQ(regs.cause & (R3000A::kInDelaySlot | R3000A::kBranchTaken),
              R3000A::kInDelaySlot | R3000A::kBranchTaken);
    EXPECT_EQ(regs.targetAddress, kCode + 4 + 0x100);

    restart();
    run({bne(zero, zero, 0x20), kSyscall});
    expectException(Exception::Syscall, kCode);
    EXPECT_EQ(regs.cause & (R3000A::kInDelaySlot | R3000A::kBranchTaken), R3000A::kInDelaySlot);
    EXPECT_EQ(regs.targetAddress, kCode + 4 + 0x100); // unchanged

    // The next exception clears the bits.
    regs.pc = kCode + 0x100;
    run({kSyscall});
    EXPECT_EQ(regs.cause & (R3000A::kInDelaySlot | R3000A::kBranchTaken), 0U);
}

TEST_F(MipsTest, MisalignedAddressesTrap) {
    struct Case {
        uint32_t opcode;
        uint32_t offset;
        Exception exception;
    };
    const std::initializer_list<Case> cases{
        {lw(t0, 2, a0), 2, Exception::AddressErrorLoad},
        {lh(t0, 1, a0), 1, Exception::AddressErrorLoad},
        {lhu(t0, 3, a0), 3, Exception::AddressErrorLoad},
        {sw(t0, 1, a0), 1, Exception::AddressErrorStore},
        {sh(t0, 1, a0), 1, Exception::AddressErrorStore},
    };
    for (const Case& test : cases) {
        restart();
        gpr(a0) = kData;
        gpr(t0) = 0x55;
        run({test.opcode});
        expectException(test.exception, kCode);
        EXPECT_EQ(regs.badAddress, kData + test.offset);
        step(); // no load is pending
        EXPECT_EQ(gpr(t0), 0x55U);
    }
    EXPECT_TRUE(bus.dataAccesses.empty());
}

TEST_F(MipsTest, JumpToMisalignedAddressTrapsAtTarget) {
    gpr(a0) = 0x80002002;
    run({jr(a0), kNop});
    EXPECT_EQ(regs.pc, 0x80002002U);
    step();
    expectException(Exception::AddressErrorLoad, 0x80002002);
    EXPECT_EQ(regs.badAddress, 0x80002002U);
    EXPECT_EQ(regs.cause & R3000A::kInDelaySlot, 0U);
}

TEST_F(MipsTest, UserModeIsLimitedToLowerHalf) {
    for (const uint32_t opcode : {lw(t0, 0, a0), lbu(t0, 0, a0), lwl(t0, 3, a0)}) {
        restart();
        regs.status = R3000A::kUserMode;
        regs.pc = 0x1000;
        gpr(a0) = kData;
        run({opcode});
        expectException(Exception::AddressErrorLoad, 0x1000);
    }
    for (uint32_t i = 0; i < 4; ++i) {
        for (const uint32_t opcode : {swl(t0, i, a0), swr(t0, i, a0)}) {
            restart();
            regs.status = R3000A::kUserMode;
            regs.pc = 0x1000;
            run({opcode});
            expectException(Exception::AddressErrorStore, 0x1000);
            EXPECT_EQ(regs.badAddress, kData + i);
        }
    }
    restart();
    regs.status = R3000A::kUserMode;
    cpu.setRegisters(regs);
    step(); // instruction fetch from $80001000
    expectException(Exception::AddressErrorLoad, kCode);
    EXPECT_TRUE(bus.dataAccesses.empty());
}

TEST_F(MipsTest, BusErrors) {
    gpr(a0) = 0x1F000000;
    gpr(t0) = 0x55;
    regs.badAddress = 0x77;
    run({lw(t0, 0, a0)});
    expectException(Exception::BusErrorData, kCode);
    step();
    EXPECT_EQ(gpr(t0), 0x55U);
    restart();
    run({sw(t0, 0, a0)});
    expectException(Exception::BusErrorData, kCode);
    restart();
    run({jr(a0), kNop});
    step();
    expectException(Exception::BusErrorFetch, 0x1F000000);
    EXPECT_EQ(regs.badAddress, 0x77U);
}

TEST_F(MipsTest, ReservedInstructions) {
    // Unknown primary and secondary opcodes, TLBR, MMU registers, CFC0.
    for (const uint32_t opcode : {0x50000000U, 0xFC000000U, 0x0000003FU, 0x00000001U, 0x42000001U,
                                  mfc0(t0, 0), mfc0(t0, 10), 0x40400000U}) {
        restart();
        run({opcode});
        expectException(Exception::ReservedInstruction, kCode);
    }
}

TEST_F(MipsTest, CoprocessorsMustBeEnabled) {
    const std::initializer_list<std::pair<uint32_t, uint32_t>> cases{
        {0x44000000, 1}, {mfc2(t0, 0), 2}, {cop2(0), 2},     {0x4C000000, 3},
        {0xC4000000, 1}, {0xC8000000, 2},  {0xE8000000, 2}, {0xC0000000, 0}, // LWC, SWC
    };
    for (const auto& [opcode, number] : cases) {
        restart();
        run({opcode});
        expectException(Exception::CoprocessorUnusable, kCode);
        EXPECT_EQ((regs.cause >> 28) & 3, number);
    }
    // User programs cannot use coprocessor 0, unless it is enabled.
    restart();
    regs.pc = 0x1000;
    regs.status = R3000A::kUserMode;
    run({mfc0(t0, 12)});
    expectException(Exception::CoprocessorUnusable, 0x1000);
    regs.pc = 0x1000;
    regs.status = R3000A::kUserMode | R3000A::kCoprocessorUsable;
    run({mfc0(t0, 12), kNop});
    EXPECT_EQ(gpr(t0), R3000A::kUserMode | R3000A::kCoprocessorUsable);
    // Reading registers that do not exist is always allowed.
    regs.pc = 0x1000;
    regs.status = R3000A::kUserMode;
    run({mfc0(t0, 16)});
    EXPECT_EQ(regs.pc, 0x1004U);
    // Coprocessor 0 has no loads, and missing coprocessors do nothing when enabled.
    restart();
    regs.status = 0xF0000000;
    run({0x44000000, 0xC4000000, 0x4C000000});
    EXPECT_EQ(regs.pc, kCode + 12);
    run({0xC0000000});
    expectException(Exception::CoprocessorUnusable, kCode + 12);
}

TEST_F(MipsTest, SystemRegisters) {
    gpr(a0) = 0xFFFFFFFF;
    regs.cause = 0x24;
    regs.epc = 0x1111;
    run({mtc0(a0, 13), mtc0(a0, 14), mtc0(a0, 3), mfc0(16, 13), mfc0(17, 14), mfc0(18, 3),
         mfc0(19, 15), addu(t0, 19, zero), kNop});
    EXPECT_EQ(gpr(16), 0x324U);  // only the software interrupts can be written
    EXPECT_EQ(gpr(17), 0x1111U); // read-only
    EXPECT_EQ(gpr(18), 0xFFFFFFFFU);
    EXPECT_EQ(gpr(19), 2U); // PRId
    EXPECT_EQ(gpr(t0), 0U); // MFC0 has a load delay

    gpr(a0) = 0xFFFEFFFC; // without interrupts, user mode or cache isolation
    run({mtc0(a0, 12)});
    EXPECT_EQ(regs.status, 0xF246FF3CU); // some bits do not exist
    gpr(a0) = 0;
    run({mtc0(a0, 12)});
    EXPECT_EQ(regs.status, 0U);
}

// --- Interrupts ---

TEST_F(MipsTest, InterruptNeedsMaskAndEnable) {
    assemble(kCode, {kNop, kNop, kNop, kNop});
    cpu.setInterruptLevel(1);
    for (const uint32_t status : {0U, R3000A::kInterruptEnable, 0x400U, 0x801U}) {
        restart();
        regs.status = status;
        cpu.setRegisters(regs);
        step();
        EXPECT_EQ(regs.pc, kCode + 4) << status;
    }
    regs.status = 0x401;
    cpu.setRegisters(regs);
    step();
    expectException(Exception::Interrupt, kCode + 4);
    EXPECT_NE(regs.cause & R3000A::kHardwareInterrupt, 0U);
    cpu.setInterruptLevel(0);
    EXPECT_EQ(cpu.registers().cause & R3000A::kHardwareInterrupt, 0U);
}

TEST_F(MipsTest, SoftwareInterrupt) {
    regs.status = 0x201;
    gpr(a0) = 0x200;
    run({mtc0(a0, 13)});
    EXPECT_EQ(regs.pc, kCode + 4);
    step();
    expectException(Exception::Interrupt, kCode + 4);
}

TEST_F(MipsTest, InterruptInDelaySlotRestartsBranch) {
    run({beq(zero, zero, 0x40)});
    cpu.setInterruptLevel(1);
    regs.status = 0x401;
    cpu.setRegisters(regs);
    step();
    expectException(Exception::Interrupt, kCode);
    EXPECT_NE(regs.cause & R3000A::kInDelaySlot, 0U);
}

TEST_F(MipsTest, LoadCompletesDuringInterrupt) {
    bus.poke(0x4000, 4, 100);
    gpr(a0) = kData;
    regs.status = 0x401;
    run({lw(t0, 0, a0)});
    cpu.setInterruptLevel(1);
    step();
    expectException(Exception::Interrupt, kCode + 4);
    EXPECT_EQ(gpr(t0), 100U);
}

// --- Coprocessor 2 ---

TEST_F(MipsTest, MovesDataToCoprocessor2) {
    regs.status = 0x40000000;
    bus.poke(0x4000, 4, 0xCAFE);
    gpr(a0) = kData;
    gpr(t0) = 0x1234;
    run({mtc2(t0, 3), ctc2(t0, 4), withImmediate(0x32, 5, a0, 0), mfc2(t1, 5),
         addu(t2, t1, zero), withImmediate(0x3A, 3, a0, 4), 0x48400000U | (v0 << 16) | (4 << 11),
         kNop});
    EXPECT_EQ(unit.data[3], 0x1234U);
    EXPECT_EQ(unit.control[4], 0x1234U);
    EXPECT_EQ(unit.data[5], 0xCAFEU);  // lwc2
    EXPECT_EQ(gpr(t1), 0xCAFEU);
    EXPECT_EQ(gpr(t2), 0U);            // load delay
    EXPECT_EQ(bus.peek(0x4004, 4), 0x1234U); // swc2
    EXPECT_EQ(gpr(v0), 0x1234U);       // cfc2
}

TEST_F(MipsTest, CoprocessorAccessWaitsForCommand) {
    regs.status = 0x40000000;
    EXPECT_EQ(run({cop2(0x0180001)}), 1U);
    EXPECT_EQ(unit.commands, (std::vector<uint32_t>{0x0180001}));
    EXPECT_EQ(run({kNop, kNop, mfc2(t0, 0)}), 2U + 13 + 1);
    EXPECT_EQ(run({mfc2(t0, 0)}), 1U);
}

TEST_F(MipsTest, InterruptedCommandIsStillExecuted) {
    regs.status = 0x40000401;
    assemble(kCode, {cop2(0x123)});
    cpu.setInterruptLevel(1);
    cpu.setRegisters(regs);
    step();
    expectException(Exception::Interrupt, kCode); // handlers skip it
    EXPECT_EQ(unit.commands, (std::vector<uint32_t>{0x123}));

    restart();
    regs.status = 0x40000401;
    run({mtc2(sp, 1)}); // other instructions are not executed
    expectException(Exception::Interrupt, kCode);
    EXPECT_EQ(unit.data[1], 0U);
}

TEST(MipsWithoutCoprocessor2, ReadsZero) {
    MipsBus bus;
    R3000A cpu(bus);
    bus.cpu = &cpu;
    bus.poke(0, 4, cop2(1));
    bus.poke(4, 4, mfc2(t0, 0));
    R3000A::Registers regs;
    regs.status = 0x40000000;
    regs.gpr[t0] = 5;
    cpu.setRegisters(regs);
    cpu.step();
    cpu.step();
    cpu.step();
    EXPECT_EQ(cpu.registers().gpr[t0], 0U);
    EXPECT_EQ(cpu.registers().pc, 12U);
}

// --- Instruction cache ---

class MipsCacheTest : public MipsTest {
protected:
    MipsCacheTest() { setControl(R3000A::kCacheEnable | R3000A::kCacheFourWords); }

    // Written by a program, from uncached memory.
    void storeWord(uint32_t address, uint32_t value, uint32_t status = 0) {
        const R3000A::Registers saved = regs;
        regs.pc = 0xA0000F00;
        regs.status = status;
        gpr(a0) = address;
        gpr(t0) = value;
        run({sw(t0, 0, a0)});
        EXPECT_EQ(regs.pc, 0xA0000F04U);
        regs = saved;
        bus.fetches.clear();
        bus.dataAccesses.clear();
    }
    uint32_t loadWord(uint32_t address, uint32_t status) {
        const R3000A::Registers saved = regs;
        regs.pc = 0xA0000F00;
        regs.status = status;
        gpr(a0) = address;
        run({lw(t0, 0, a0), kNop});
        const uint32_t value = gpr(t0);
        regs = saved;
        bus.fetches.clear();
        return value;
    }
    void setControl(uint32_t value) { storeWord(0xFFFE0130, value); }
    uint32_t runAt(uint32_t address, uint32_t count = 1) {
        bus.fetches.clear();
        regs.pc = address;
        cpu.setRegisters(regs);
        return step(count);
    }

    using Fetches = std::vector<uint32_t>;
};

TEST_F(MipsCacheTest, ControlRegisterIsInsideTheCpu) {
    EXPECT_EQ(cpu.cacheControl(), 0x900U);
    EXPECT_EQ(loadWord(0xFFFE0130, 0), 0x900U);
    setControl(0xFFFFFFFF);
    EXPECT_EQ(cpu.cacheControl(), 0xFFFFFBBFU); // two bits are always 0
}

TEST_F(MipsCacheTest, HitsDoNotUseTheBus) {
    bus.fetchWait = 4;
    EXPECT_EQ(runAt(kCode, 4), 4U + 4 * 4);
    EXPECT_EQ(bus.fetches, (Fetches{0x1000, 0x1004, 0x1008, 0x100C}));
    EXPECT_EQ(runAt(kCode, 4), 4U);
    EXPECT_TRUE(bus.fetches.empty());
    runAt(0x00001000, 4); // the same physical address
    EXPECT_TRUE(bus.fetches.empty());
    runAt(kCode + kUncached, 2);
    EXPECT_EQ(bus.fetches, (Fetches{0x1000, 0x1004}));
}

TEST_F(MipsCacheTest, RefillStartsAtMissingWord) {
    runAt(kCode + 8, 2);
    EXPECT_EQ(bus.fetches, (Fetches{0x1008, 0x100C}));
    runAt(kCode + 12);
    EXPECT_TRUE(bus.fetches.empty());
    runAt(kCode);
    EXPECT_EQ(bus.fetches.front(), 0x1000U);

    setControl(R3000A::kCacheEnable); // lines are refilled by halves
    runAt(kCode + 0x20);
    EXPECT_EQ(bus.fetches, (Fetches{0x1020, 0x1024}));
}

TEST_F(MipsCacheTest, LinesAreSharedEvery4Kilobytes) {
    assemble(kCode, {addiu(t0, zero, 1)});
    assemble(kCode + 0x1000, {addiu(t0, zero, 2)});
    runAt(kCode);
    EXPECT_EQ(gpr(t0), 1U);
    runAt(kCode + 0x1000);
    EXPECT_EQ(gpr(t0), 2U);
    runAt(kCode);
    EXPECT_EQ(gpr(t0), 1U);
    EXPECT_EQ(bus.fetches.size(), 4U);

    // Words of the previous address are not kept by a partial refill.
    assemble(kCode + 0x1000, {addiu(t0, zero, 3)});
    runAt(kCode + 0x1000 + 8);
    runAt(kCode + 0x1000);
    EXPECT_EQ(gpr(t0), 3U);
}

TEST_F(MipsCacheTest, ModifiedCodeIsNotSeenUntilInvalidated) {
    constexpr uint32_t kIsolate = R3000A::kIsolateCache;
    assemble(kCode, {addiu(t0, zero, 1)});
    runAt(kCode);
    storeWord(kCode, addiu(t0, zero, 2));
    runAt(kCode);
    EXPECT_EQ(gpr(t0), 1U);
    runAt(kCode + kUncached);
    EXPECT_EQ(gpr(t0), 2U);

    // The sequence of the BIOS: clear the tags with the cache isolated.
    setControl(R3000A::kCacheEnable | R3000A::kCacheTagTest);
    EXPECT_EQ(loadWord(0x1000, kIsolate), 0x1FU); // hit, four valid words
    EXPECT_EQ(loadWord(0x5000, kIsolate), 0x0FU); // another address
    storeWord(0x0000, 0, kIsolate);
    setControl(R3000A::kCacheEnable | R3000A::kCacheFourWords);
    EXPECT_EQ(bus.peek(0x1000, 4), addiu(t0, zero, 2)); // memory is not affected
    runAt(kCode);
    EXPECT_EQ(gpr(t0), 2U);
    EXPECT_EQ(bus.fetches.size(), 4U);
}

TEST_F(MipsCacheTest, IsolatedStoresChangeCachedWords) {
    runAt(kCode);
    storeWord(0x1000, addiu(t0, zero, 7), R3000A::kIsolateCache);
    EXPECT_EQ(loadWord(0x1000, R3000A::kIsolateCache), addiu(t0, zero, 7));
    EXPECT_EQ(bus.peek(0x1000, 4), 0U);
    runAt(kCode);
    EXPECT_EQ(gpr(t0), 7U);

    setControl(0); // a disabled cache is not written
    storeWord(0x1000, addiu(t0, zero, 8), R3000A::kIsolateCache);
    setControl(R3000A::kCacheEnable | R3000A::kCacheFourWords);
    runAt(kCode);
    EXPECT_EQ(gpr(t0), 7U);
}

TEST_F(MipsCacheTest, BusErrorOnlyMattersForExecutedWord) {
    bus.data.resize(0x8008); // ends in the middle of a line
    assemble(0x80008000, {addiu(t0, zero, 3), kNop});
    runAt(0x80008000);
    EXPECT_EQ(gpr(t0), 3U);
    step(2);
    expectException(Exception::BusErrorFetch, 0x80008008);
}

TEST_F(MipsCacheTest, ResetInvalidates) {
    runAt(kCode);
    cpu.reset();
    regs.status = 0;
    setControl(R3000A::kCacheEnable | R3000A::kCacheFourWords);
    runAt(kCode);
    EXPECT_EQ(bus.fetches.size(), 4U);
}

// --- Whole program ---

TEST_F(MipsTest, SumsArray) {
    for (uint32_t i = 0; i < 10; ++i) {
        bus.poke(0x4000 + i * 4, 4, i + 1);
    }
    gpr(a0) = kData;
    gpr(a1) = 10;
    gpr(v0) = 0;
    assemble(kCode, {
                        lw(t0, 0, a0),         // loop:
                        addiu(a1, a1, 0xFFFF),
                        addu(v0, v0, t0),
                        bne(a1, zero, 0xFFFC), // loop
                        addiu(a0, a0, 4),
                    });
    cpu.setRegisters(regs);
    EXPECT_EQ(step(50), 50U);
    EXPECT_EQ(gpr(v0), 55U);
    EXPECT_EQ(regs.pc, kCode + 20);
}

} // namespace
} // namespace emu
