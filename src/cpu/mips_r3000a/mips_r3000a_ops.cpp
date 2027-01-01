// Instruction execution. Opcodes are decoded with switches on the primary and secondary
// fields, which compile to jump tables.

#include "cpu/mips_r3000a/mips_r3000a.hpp"

#include <algorithm>

namespace emu {
namespace {

constexpr int32_t asSigned(uint32_t value) { return static_cast<int32_t>(value); }
constexpr uint32_t signExtend8(uint32_t value) {
    return static_cast<uint32_t>(static_cast<int8_t>(value));
}
constexpr uint32_t signExtend16(uint32_t value) {
    return static_cast<uint32_t>(static_cast<int16_t>(value));
}

constexpr uint32_t kReturnAddress = 31; // register written by JAL and BxxZAL

constexpr uint32_t kDivideCycles = 36;

// The multiplier stops early when the first operand has few significant bits.
constexpr uint32_t multiplyCycles(uint32_t magnitude) {
    if (magnitude < 0x800) {
        return 6;
    }
    return magnitude < 0x100000 ? 9 : 13;
}

} // namespace

// Executes one instruction.
struct R3000A::Ops {
    explicit Ops(R3000A& cpu)
        : c(cpu), r(cpu.regs_), address(r.pc), slot(r.branch), arriving(r.load) {
        r.branch = {};
        r.load = {};
    }

    R3000A& c;
    Registers& r;
    const uint32_t address; // of this instruction
    const Branch slot;      // the branch before it, if any
    Load arriving;          // written once this instruction has read its operands
    uint32_t op = 0;

    // --- Fields ---

    uint32_t rsNumber() const { return (op >> 21) & 31; }
    uint32_t rtNumber() const { return (op >> 16) & 31; }
    uint32_t rdNumber() const { return (op >> 11) & 31; }
    uint32_t shift() const { return (op >> 6) & 31; }
    uint32_t rs() const { return r.gpr[rsNumber()]; }
    uint32_t rt() const { return r.gpr[rtNumber()]; }
    uint32_t immediate() const { return op & 0xFFFF; }
    uint32_t signedImmediate() const { return signExtend16(op); }

    // --- Registers ---

    // A write cancels a load to the same register that would arrive after it.
    void set(uint32_t number, uint32_t value) {
        if (number == 0) {
            return;
        }
        if (arriving.number == number) {
            arriving = {};
        }
        r.gpr[number] = value;
    }
    void setRd(uint32_t value) { set(rdNumber(), value); }
    void setRt(uint32_t value) { set(rtNumber(), value); }

    // Written after the next instruction.
    void setRtLater(uint32_t value) {
        if (rtNumber() == 0) {
            return;
        }
        if (arriving.number == rtNumber()) {
            arriving = {};
        }
        r.load = {rtNumber(), value};
    }

    // --- Exceptions ---

    void raise(Exception exception) {
        // Bits 28-29 are the coprocessor number of the opcode, even if it has none.
        r.cause &= kInterruptMask;
        r.cause |= (static_cast<uint32_t>(exception) << 2) | (((op >> 26) & 3) << 28);
        r.epc = address;
        if (slot.isPending) {
            r.epc -= 4; // the branch will be executed again
            r.cause |= kInDelaySlot;
            if (slot.isTaken) {
                r.cause |= kBranchTaken;
                r.targetAddress = slot.target;
            }
        }
        // Three levels of interrupt enable and mode bits; the new one is 0 (kernel).
        r.status = (r.status & ~0x3FU) | ((r.status << 2) & 0x3F);
        r.branch = {};
        r.pc = (r.status & kBootVectors) != 0 ? 0xBFC00180 : 0x80000080;
    }
    void raiseAddressError(Exception exception, uint32_t badAddress) {
        r.badAddress = badAddress;
        raise(exception);
    }

    bool isUserMode() const { return (r.status & kUserMode) != 0; }
    // User programs can only access the lower half of the address space.
    bool isAddressValid(uint32_t target, uint32_t size) const {
        return (target & (size - 1)) == 0 && !(isUserMode() && target >= 0x80000000);
    }
    bool isUsable(uint32_t coprocessor) const {
        return (r.status & (kCoprocessorUsable << coprocessor)) != 0;
    }

    // --- Main sequence ---

    void run() {
        if (c.isInterruptRequested()) {
            acceptInterrupt();
        } else if (!isAddressValid(address, 4)) {
            raiseAddressError(Exception::AddressErrorLoad, address);
        } else if (!c.fetch(address, op)) {
            raise(Exception::BusErrorFetch);
        } else {
            r.pc = slot.isTaken ? slot.target : address + 4;
            execute();
        }
        if (arriving.number != 0) {
            r.gpr[arriving.number] = arriving.value;
        }
    }

    void acceptInterrupt() {
        // A command of coprocessor 2 starts even though EPC points to it. Interrupt handlers
        // know this and skip it when they return.
        constexpr uint32_t kCommandMask = 0xFE000000;
        constexpr uint32_t kCommand = 0x4A000000;
        if (c.coprocessor2_ != nullptr && isUsable(2) && isAddressValid(address, 4) &&
            c.fetch(address, op) && (op & kCommandMask) == kCommand) {
            executeCoprocessor2();
        }
        raise(Exception::Interrupt);
    }

    // --- Arithmetic ---

    void addTrapping(uint32_t number, uint32_t a, uint32_t b) {
        const uint32_t result = a + b;
        if (((~(a ^ b) & (a ^ result)) >> 31) != 0) {
            raise(Exception::Overflow);
        } else {
            set(number, result);
        }
    }
    void subtractTrapping() {
        const uint32_t result = rs() - rt();
        if ((((rs() ^ rt()) & (rs() ^ result)) >> 31) != 0) {
            raise(Exception::Overflow);
        } else {
            setRd(result);
        }
    }

    // Multiplications and divisions run in parallel with the next instructions.
    void startMultiplier(uint64_t result, uint32_t cycles) {
        r.hi = static_cast<uint32_t>(result >> 32);
        r.lo = static_cast<uint32_t>(result);
        c.multiplierBusy_ = c.cycles_ + cycles;
    }
    void waitForMultiplier() { c.cycles_ = std::max(c.cycles_, c.multiplierBusy_ + 1); }

    void multiplySigned() {
        const uint32_t magnitude = asSigned(rs()) < 0 ? ~rs() : rs();
        startMultiplier(static_cast<uint64_t>(int64_t{asSigned(rs())} * asSigned(rt())),
                        multiplyCycles(magnitude));
    }
    void divideSigned() {
        uint32_t quotient = 0;
        uint32_t remainder = 0;
        if (rt() == 0) {
            quotient = asSigned(rs()) < 0 ? 1 : 0xFFFFFFFF;
            remainder = rs();
        } else if (rs() == 0x80000000 && rt() == 0xFFFFFFFF) {
            quotient = 0x80000000;
        } else {
            quotient = static_cast<uint32_t>(asSigned(rs()) / asSigned(rt()));
            remainder = static_cast<uint32_t>(asSigned(rs()) % asSigned(rt()));
        }
        startMultiplier((uint64_t{remainder} << 32) | quotient, kDivideCycles);
    }
    void divideUnsigned() {
        const uint32_t quotient = rt() == 0 ? 0xFFFFFFFF : rs() / rt();
        const uint32_t remainder = rt() == 0 ? rs() : rs() % rt();
        startMultiplier((uint64_t{remainder} << 32) | quotient, kDivideCycles);
    }

    // --- Jumps ---

    // Targets are relative to the delay slot, which is at r.pc by now.
    void branch(bool isTaken) { r.branch = {true, isTaken, r.pc + (signedImmediate() << 2)}; }
    void jump(uint32_t target) { r.branch = {true, true, target}; }
    void jumpImmediate() { jump((r.pc & 0xF0000000) | ((op & 0x03FFFFFF) << 2)); }

    void branchOnSign() { // BLTZ, BGEZ, BLTZAL, BGEZAL
        const bool isNegative = asSigned(rs()) < 0;
        const bool isGreaterOrEqual = (rtNumber() & 1) != 0;
        branch(isNegative != isGreaterOrEqual);
        if ((rtNumber() & 0x1E) == 0x10) {
            set(kReturnAddress, r.pc + 4); // even if not taken
        }
    }

    // --- Memory ---

    uint32_t dataAddress() const { return rs() + signedImmediate(); }

    // These return false after an exception.
    bool read(uint32_t target, uint32_t size, uint32_t& value) {
        if (!isAddressValid(target, size)) {
            raiseAddressError(Exception::AddressErrorLoad, target);
            return false;
        }
        value = c.load(target, size);
        return checkBusError();
    }
    bool write(uint32_t target, uint32_t size, uint32_t value) {
        if (!isAddressValid(target, size)) {
            raiseAddressError(Exception::AddressErrorStore, target);
            return false;
        }
        c.store(target, size, value);
        return checkBusError();
    }
    bool checkBusError() {
        if (c.hasBusError_) {
            raise(Exception::BusErrorData);
        }
        return !c.hasBusError_;
    }

    template <typename Extend>
    void loadRegister(uint32_t size, Extend&& extend) {
        uint32_t value = 0;
        if (read(dataAddress(), size, value)) {
            setRtLater(extend(value));
        }
    }

    // LWL and LWR replace a part of the register: its upper or lower bytes, up to the end of
    // the word in memory. They see a load that has not arrived yet, so that they can be
    // used in pairs.
    void loadUnaligned(bool isLeft) {
        const uint32_t target = dataAddress();
        uint32_t word = 0;
        if (!isAddressValid(target, 1)) {
            raiseAddressError(Exception::AddressErrorLoad, target);
            return;
        }
        if (!read(target & ~3U, 4, word)) {
            return;
        }
        const uint32_t old = arriving.number == rtNumber() ? arriving.value : rt();
        const uint32_t offset = (target & 3) * 8;
        if (isLeft) {
            setRtLater((old & (0x00FFFFFFU >> offset)) | (word << (24 - offset)));
        } else {
            setRtLater((old & ~(0xFFFFFFFFU >> offset)) | (word >> offset));
        }
    }

    // The hardware writes any part of a word in one access; three bytes take two here.
    void storeLeft() {
        const uint32_t target = dataAddress();
        const uint32_t word = target & ~3U;
        switch (target & 3) {
        case 0: write(target, 1, rt() >> 24); break;
        case 1: // the check is for the original address
            if (isAddressValid(target, 1)) {
                write(word, 2, rt() >> 16);
            } else {
                raiseAddressError(Exception::AddressErrorStore, target);
            }
            break;
        case 2:
            if (write(target, 1, rt() >> 24)) {
                write(word, 2, rt() >> 8);
            }
            break;
        default:
            if (isAddressValid(target, 1)) {
                write(word, 4, rt());
            } else {
                raiseAddressError(Exception::AddressErrorStore, target);
            }
            break;
        }
    }
    void storeRight() {
        const uint32_t target = dataAddress();
        switch (target & 3) {
        case 0: write(target, 4, rt()); break;
        case 1:
            if (write(target, 1, rt())) {
                write(target + 1, 2, rt() >> 8);
            }
            break;
        case 2: write(target, 2, rt()); break;
        default: write(target, 1, rt()); break;
        }
    }

    // --- Coprocessor 0 ---

    void executeCoprocessor0() {
        constexpr uint32_t kFirstUnused = 16; // these can always be read
        const bool isUnusedRead = rsNumber() == 0 && rdNumber() >= kFirstUnused;
        if (isUserMode() && !isUsable(0) && !isUnusedRead) {
            raise(Exception::CoprocessorUnusable);
            return;
        }
        switch (rsNumber()) {
        case 0x00: readSystemRegister(); break;
        case 0x04: writeSystemRegister(rt()); break;
        case 0x08: raise(Exception::CoprocessorUnusable); break; // BC0F, BC0T
        case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17:
        case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F:
            if ((op & 0x3F) == 0x10) { // RFE
                r.status = (r.status & ~0xFU) | ((r.status >> 2) & 0xF);
            } else {
                raise(Exception::ReservedInstruction); // TLB instructions
            }
            break;
        default: raise(Exception::ReservedInstruction); break;
        }
    }

    void readSystemRegister() {
        constexpr uint32_t kProcessorId = 2;
        switch (rdNumber()) {
        case 3: setRtLater(r.breakPc); break;
        case 5: setRtLater(r.breakData); break;
        case 6: setRtLater(r.targetAddress); break;
        case 7: setRtLater(r.debugControl); break;
        case 8: setRtLater(r.badAddress); break;
        case 9: setRtLater(r.breakDataMask); break;
        case 11: setRtLater(r.breakPcMask); break;
        case 12: setRtLater(r.status); break;
        case 13: setRtLater(r.cause); break;
        case 14: setRtLater(r.epc); break;
        case 15: setRtLater(kProcessorId); break;
        case 0: case 1: case 2: case 4: case 10: // MMU
            raise(Exception::ReservedInstruction);
            break;
        default: setRtLater(0); break; // unpredictable
        }
    }

    void writeSystemRegister(uint32_t value) {
        constexpr uint32_t kStatusBits = 0xF247FF3F;
        constexpr uint32_t kDebugControlBits = 0xFF80F03F;
        switch (rdNumber()) {
        case 3: r.breakPc = value; break;
        case 5: r.breakData = value; break;
        case 7: r.debugControl = value & kDebugControlBits; break;
        case 9: r.breakDataMask = value; break;
        case 11: r.breakPcMask = value; break;
        case 12: r.status = (r.status & ~kStatusBits) | (value & kStatusBits); break;
        case 13:
            r.cause = (r.cause & ~kSoftwareInterrupts) | (value & kSoftwareInterrupts);
            break;
        default: break; // read-only
        }
    }

    // --- Coprocessor 2 ---

    bool beginCoprocessor2() {
        if (!isUsable(2)) {
            raise(Exception::CoprocessorUnusable);
            return false;
        }
        c.cycles_ = std::max(c.cycles_, c.coprocessor2Busy_ + 1);
        return true;
    }

    void executeCoprocessor2() {
        if (!beginCoprocessor2()) {
            return;
        }
        Coprocessor2* const unit = c.coprocessor2_;
        if ((op & 0x02000000) != 0) {
            if (unit != nullptr) {
                const uint32_t cycles = unit->execute(op & 0x01FFFFFF);
                c.coprocessor2Busy_ = c.cycles_ + cycles;
            }
            return;
        }
        switch (rsNumber()) {
        case 0x00: setRtLater(unit != nullptr ? unit->readData(rdNumber()) : 0); break;
        case 0x02: setRtLater(unit != nullptr ? unit->readControl(rdNumber()) : 0); break;
        case 0x04:
            if (unit != nullptr) {
                unit->writeData(rdNumber(), rt());
            }
            break;
        case 0x06:
            if (unit != nullptr) {
                unit->writeControl(rdNumber(), rt());
            }
            break;
        default: break; // the branch condition is not connected
        }
    }
    void loadCoprocessor2() {
        uint32_t value = 0;
        if (beginCoprocessor2() && read(dataAddress(), 4, value) && c.coprocessor2_ != nullptr) {
            c.coprocessor2_->writeData(rtNumber(), value);
        }
    }
    void storeCoprocessor2() {
        if (beginCoprocessor2()) {
            const bool isPresent = c.coprocessor2_ != nullptr;
            write(dataAddress(), 4, isPresent ? c.coprocessor2_->readData(rtNumber()) : 0);
        }
    }

    // Coprocessors 1 and 3 do not exist: if enabled, their instructions do nothing. Loads and
    // stores of coprocessor 0 are never allowed.
    void useMissingCoprocessor(uint32_t number) {
        if (number == 0 || !isUsable(number)) {
            raise(Exception::CoprocessorUnusable);
        }
    }

    // --- Decoding ---

    void execute() {
        const uint32_t primary = op >> 26;
        switch (primary) {
        case 0x00: executeSpecial(); break;
        case 0x01: branchOnSign(); break;
        case 0x02: jumpImmediate(); break; // J
        case 0x03:                         // JAL
            jumpImmediate();
            set(kReturnAddress, r.pc + 4);
            break;
        case 0x04: branch(rs() == rt()); break;          // BEQ
        case 0x05: branch(rs() != rt()); break;          // BNE
        case 0x06: branch(asSigned(rs()) <= 0); break;   // BLEZ
        case 0x07: branch(asSigned(rs()) > 0); break;    // BGTZ
        case 0x08: addTrapping(rtNumber(), rs(), signedImmediate()); break; // ADDI
        case 0x09: setRt(rs() + signedImmediate()); break;                  // ADDIU
        case 0x0A: setRt(asSigned(rs()) < asSigned(signedImmediate()) ? 1 : 0); break; // SLTI
        case 0x0B: setRt(rs() < signedImmediate() ? 1 : 0); break; // SLTIU
        case 0x0C: setRt(rs() & immediate()); break;               // ANDI
        case 0x0D: setRt(rs() | immediate()); break;               // ORI
        case 0x0E: setRt(rs() ^ immediate()); break;               // XORI
        case 0x0F: setRt(op << 16); break;                         // LUI
        case 0x10: executeCoprocessor0(); break;
        case 0x12: executeCoprocessor2(); break;
        case 0x20: loadRegister(1, signExtend8); break;                         // LB
        case 0x21: loadRegister(2, signExtend16); break;                        // LH
        case 0x22: loadUnaligned(true); break;                                  // LWL
        case 0x23: loadRegister(4, [](uint32_t value) { return value; }); break; // LW
        case 0x24: loadRegister(1, [](uint32_t value) { return value; }); break; // LBU
        case 0x25: loadRegister(2, [](uint32_t value) { return value; }); break; // LHU
        case 0x26: loadUnaligned(false); break;                                 // LWR
        case 0x28: write(dataAddress(), 1, rt()); break;                        // SB
        case 0x29: write(dataAddress(), 2, rt()); break;                        // SH
        case 0x2A: storeLeft(); break;                                          // SWL
        case 0x2B: write(dataAddress(), 4, rt()); break;                        // SW
        case 0x2E: storeRight(); break;                                         // SWR
        case 0x32: loadCoprocessor2(); break;                                   // LWC2
        case 0x3A: storeCoprocessor2(); break;                                  // SWC2
        case 0x11: case 0x13:
        case 0x30: case 0x31: case 0x33:
        case 0x38: case 0x39: case 0x3B: useMissingCoprocessor(primary & 3); break;
        default: raise(Exception::ReservedInstruction); break;
        }
    }

    void executeSpecial() {
        switch (op & 0x3F) {
        case 0x00: setRd(rt() << shift()); break;                                   // SLL
        case 0x02: setRd(rt() >> shift()); break;                                   // SRL
        case 0x03: setRd(static_cast<uint32_t>(asSigned(rt()) >> shift())); break;  // SRA
        case 0x04: setRd(rt() << (rs() & 31)); break;                               // SLLV
        case 0x06: setRd(rt() >> (rs() & 31)); break;                               // SRLV
        case 0x07: setRd(static_cast<uint32_t>(asSigned(rt()) >> (rs() & 31))); break; // SRAV
        case 0x08: jump(rs()); break;                                               // JR
        case 0x09:                                                                  // JALR
            jump(rs());
            setRd(r.pc + 4);
            break;
        case 0x0C: raise(Exception::Syscall); break;
        case 0x0D: raise(Exception::Breakpoint); break;
        case 0x10: // MFHI
            waitForMultiplier();
            setRd(r.hi);
            break;
        case 0x11: r.hi = rs(); break; // MTHI
        case 0x12:                     // MFLO
            waitForMultiplier();
            setRd(r.lo);
            break;
        case 0x13: r.lo = rs(); break;      // MTLO
        case 0x18: multiplySigned(); break; // MULT
        case 0x19: startMultiplier(uint64_t{rs()} * rt(), multiplyCycles(rs())); break; // MULTU
        case 0x1A: divideSigned(); break;                                 // DIV
        case 0x1B: divideUnsigned(); break;                               // DIVU
        case 0x20: addTrapping(rdNumber(), rs(), rt()); break;            // ADD
        case 0x21: setRd(rs() + rt()); break;                             // ADDU
        case 0x22: subtractTrapping(); break;                             // SUB
        case 0x23: setRd(rs() - rt()); break;                             // SUBU
        case 0x24: setRd(rs() & rt()); break;                             // AND
        case 0x25: setRd(rs() | rt()); break;                             // OR
        case 0x26: setRd(rs() ^ rt()); break;                             // XOR
        case 0x27: setRd(~(rs() | rt())); break;                          // NOR
        case 0x2A: setRd(asSigned(rs()) < asSigned(rt()) ? 1 : 0); break; // SLT
        case 0x2B: setRd(rs() < rt() ? 1 : 0); break;                     // SLTU
        default: raise(Exception::ReservedInstruction); break;
        }
    }
};

uint32_t R3000A::step() {
    cycles_ = 1;
    Ops(*this).run();
    multiplierBusy_ -= std::min(multiplierBusy_, cycles_);
    coprocessor2Busy_ -= std::min(coprocessor2Busy_, cycles_);
    return cycles_;
}

} // namespace emu
