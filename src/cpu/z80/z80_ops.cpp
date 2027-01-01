// Instruction execution. Opcodes are decoded with one switch per prefix (none, CB, ED,
// DD CB / FD CB), which compile to jump tables. DD and FD reuse the main switch with IX
// or IY in place of HL.

#include "cpu/z80/z80.hpp"

#include <bit>

namespace emu {
namespace {

enum class Index { Hl, Ix, Iy };

constexpr uint8_t lowByte(uint32_t value) { return static_cast<uint8_t>(value); }
constexpr uint8_t highByte(uint32_t value) { return static_cast<uint8_t>(value >> 8); }
constexpr uint16_t word(uint32_t value) { return static_cast<uint16_t>(value); }
constexpr uint16_t word(uint8_t high, uint8_t low) {
    return static_cast<uint16_t>((high << 8) | low);
}
constexpr uint16_t offset(uint16_t base, uint8_t displacement) {
    return static_cast<uint16_t>(base + static_cast<int8_t>(displacement));
}

constexpr uint8_t kYx = Z80::kY | Z80::kX;

constexpr uint8_t flagIf(bool condition, uint8_t flag) { return condition ? flag : uint8_t{0}; }
constexpr uint8_t parity(uint8_t value) {
    return flagIf(std::popcount(value) % 2 == 0, Z80::kParity);
}
// S, Z and the undocumented copies of bits 5 and 3.
constexpr uint8_t signZero(uint8_t value) {
    return static_cast<uint8_t>((value & (Z80::kSign | kYx)) | flagIf(value == 0, Z80::kZero));
}
constexpr uint8_t signZeroParity(uint8_t value) {
    return static_cast<uint8_t>(signZero(value) | parity(value));
}

} // namespace

struct Z80::Ops {
    explicit Ops(Z80& cpu) : z(cpu), r(cpu.regs_), previousQ(cpu.regs_.q) { r.q = 0; }

    Z80& z;
    Registers& r;
    uint8_t previousQ;

    // --- Registers ---

    // Every flag change by an instruction goes through here, to track Q.
    void setFlags(uint32_t flags) {
        r.f = lowByte(flags);
        r.q = r.f;
    }
    bool carry() const { return (r.f & kCarry) != 0; }

    void setBc(uint16_t value) { r.b = highByte(value), r.c = lowByte(value); }
    void setDe(uint16_t value) { r.d = highByte(value), r.e = lowByte(value); }
    void setHl(uint16_t value) { r.h = highByte(value), r.l = lowByte(value); }
    void setAf(uint16_t value) { r.a = highByte(value), r.f = lowByte(value); }

    template <Index I>
    uint16_t hl() const {
        return I == Index::Hl ? r.hl() : I == Index::Ix ? r.ix : r.iy;
    }
    template <Index I>
    void setHl(uint16_t value) {
        if constexpr (I == Index::Hl) {
            setHl(value);
        } else {
            (I == Index::Ix ? r.ix : r.iy) = value;
        }
    }

    // 8-bit register by its opcode field; 6 is (HL), handled by the callers. With a DD or
    // FD prefix, H and L are the halves of the index register.
    template <Index I>
    uint8_t reg(uint32_t field) const {
        switch (field & 7) {
        case 0: return r.b;
        case 1: return r.c;
        case 2: return r.d;
        case 3: return r.e;
        case 4: return highByte(hl<I>());
        case 5: return lowByte(hl<I>());
        default: return r.a;
        }
    }
    template <Index I>
    void setReg(uint32_t field, uint8_t value) {
        switch (field & 7) {
        case 0: r.b = value; break;
        case 1: r.c = value; break;
        case 2: r.d = value; break;
        case 3: r.e = value; break;
        case 4: setHl<I>(word(value, lowByte(hl<I>()))); break;
        case 5: setHl<I>(word(highByte(hl<I>()), value)); break;
        default: r.a = value; break;
        }
    }

    // 16-bit register by its opcode field, with SP as the last one.
    template <Index I>
    uint16_t pair(uint32_t field) const {
        switch (field & 3) {
        case 0: return r.bc();
        case 1: return r.de();
        case 2: return hl<I>();
        default: return r.sp;
        }
    }
    template <Index I>
    void setPair(uint32_t field, uint16_t value) {
        switch (field & 3) {
        case 0: setBc(value); break;
        case 1: setDe(value); break;
        case 2: setHl<I>(value); break;
        default: r.sp = value; break;
        }
    }

    // Address of the (HL) operand, or of (IX+d) / (IY+d).
    template <Index I>
    uint16_t operandAddress() {
        if constexpr (I == Index::Hl) {
            return r.hl();
        } else {
            r.wz = offset(hl<I>(), z.fetchByte());
            z.idle(5);
            return r.wz;
        }
    }
    template <Index I>
    uint8_t readOperand(uint32_t field) {
        return (field & 7) == 6 ? z.read(operandAddress<I>()) : reg<I>(field);
    }

    bool condition(uint32_t field) const { // NZ Z NC C PO PE P M
        constexpr uint8_t kFlags[] = {kZero, kCarry, kParity, kSign};
        return ((r.f & kFlags[(field >> 1) & 3]) != 0) == ((field & 1) != 0);
    }

    // --- 8-bit arithmetic ---

    uint8_t add(uint8_t left, uint8_t right, bool carryIn) {
        const uint32_t sum = uint32_t{left} + right + (carryIn ? 1 : 0);
        const uint8_t result = lowByte(sum);
        setFlags(signZero(result) | ((left ^ right ^ result) & kHalfCarry) |
                 flagIf(((left ^ result) & (right ^ result) & 0x80) != 0, kParity) |
                 flagIf(sum > 0xFF, kCarry));
        return result;
    }
    uint8_t subtract(uint8_t left, uint8_t right, bool borrowIn) {
        const uint32_t difference = uint32_t{left} - right - (borrowIn ? 1 : 0);
        const uint8_t result = lowByte(difference);
        setFlags(signZero(result) | ((left ^ right ^ result) & kHalfCarry) | kSubtract |
                 flagIf(((left ^ right) & (left ^ result) & 0x80) != 0, kParity) |
                 flagIf(difference > 0xFF, kCarry));
        return result;
    }
    void compare(uint8_t value) {
        subtract(r.a, value, false);
        // Y and X come from the operand, as the result is discarded.
        setFlags((r.f & ~kYx) | (value & kYx));
    }

    void accumulate(uint32_t operation, uint8_t value) {
        switch (operation & 7) {
        case 0: r.a = add(r.a, value, false); break;
        case 1: r.a = add(r.a, value, carry()); break;
        case 2: r.a = subtract(r.a, value, false); break;
        case 3: r.a = subtract(r.a, value, carry()); break;
        case 4:
            r.a &= value;
            setFlags(signZeroParity(r.a) | kHalfCarry);
            break;
        case 5:
            r.a ^= value;
            setFlags(signZeroParity(r.a));
            break;
        case 6:
            r.a |= value;
            setFlags(signZeroParity(r.a));
            break;
        default: compare(value); break;
        }
    }

    uint8_t increment(uint8_t value) {
        const uint8_t result = lowByte(value + 1U);
        setFlags((r.f & kCarry) | signZero(result) | flagIf((result & 0x0F) == 0, kHalfCarry) |
                 flagIf(result == 0x80, kParity));
        return result;
    }
    uint8_t decrement(uint8_t value) {
        const uint8_t result = lowByte(value - 1U);
        setFlags((r.f & kCarry) | signZero(result) | kSubtract |
                 flagIf((result & 0x0F) == 0x0F, kHalfCarry) | flagIf(result == 0x7F, kParity));
        return result;
    }
    template <Index I>
    void stepOperand(uint32_t field, bool up) { // INC and DEC
        if ((field & 7) != 6) {
            setReg<I>(field, up ? increment(reg<I>(field)) : decrement(reg<I>(field)));
            return;
        }
        const uint16_t address = operandAddress<I>();
        const uint8_t value = z.read(address);
        z.idle(1);
        z.write(address, up ? increment(value) : decrement(value));
    }

    void decimalAdjust() {
        uint8_t correction = 0;
        bool carryOut = carry();
        if ((r.f & kHalfCarry) != 0 || (r.a & 0x0F) > 9) {
            correction = 0x06;
        }
        if (carryOut || r.a > 0x99) {
            correction |= 0x60;
            carryOut = true;
        }
        const uint8_t before = r.a;
        const uint8_t subtracting = r.f & kSubtract;
        r.a = lowByte(subtracting != 0 ? before - correction : before + correction);
        setFlags(signZeroParity(r.a) | ((before ^ r.a) & kHalfCarry) | subtracting |
                 flagIf(carryOut, kCarry));
    }

    void rotateAccumulator(uint32_t operation) { // RLCA, RRCA, RLA, RRA
        const uint8_t kept = r.f & (kSign | kZero | kParity);
        r.a = shift(operation & 3, r.a);
        setFlags(kept | (r.a & kYx) | (r.f & kCarry));
    }

    // SCF and CCF. Y and X are ORed with their old value, unless the previous instruction
    // changed the flags.
    void setCarry(uint32_t carryAndHalf) {
        const uint32_t yx = ((previousQ ^ r.f) | r.a) & kYx;
        setFlags((r.f & (kSign | kZero | kParity)) | yx | carryAndHalf);
    }

    // --- 16-bit arithmetic ---

    uint16_t add16(uint16_t left, uint16_t right) {
        const uint32_t sum = uint32_t{left} + right;
        r.wz = word(left + 1U);
        z.idle(7);
        setFlags((r.f & (kSign | kZero | kParity)) | (highByte(sum) & kYx) |
                 (highByte(left ^ right ^ sum) & kHalfCarry) | flagIf(sum > 0xFFFF, kCarry));
        return word(sum);
    }
    void addWithCarry16(uint16_t right, bool subtracting) { // ADC HL and SBC HL
        const uint16_t left = r.hl();
        const uint32_t carryIn = carry() ? 1 : 0;
        const uint32_t total =
            subtracting ? uint32_t{left} - right - carryIn : uint32_t{left} + right + carryIn;
        const uint16_t result = word(total);
        const uint32_t overflow = (left ^ result) & (subtracting ? left ^ right : right ^ result);
        r.wz = word(left + 1U);
        z.idle(7);
        setFlags((highByte(result) & (kSign | kYx)) | flagIf(result == 0, kZero) |
                 (highByte(uint32_t{left} ^ right ^ result) & kHalfCarry) |
                 flagIf((overflow & 0x8000) != 0, kParity) | flagIf(subtracting, kSubtract) |
                 flagIf(total > 0xFFFF, kCarry));
        setHl(result);
    }

    // --- Shifts and bits ---

    uint8_t shift(uint32_t operation, uint8_t value) {
        const uint32_t carryIn = carry() ? 1 : 0;
        const bool left = (operation & 1) == 0;
        const bool carryOut = (value & (left ? 0x80 : 0x01)) != 0;
        uint32_t result = left ? value << 1 : value >> 1;
        switch (operation & 7) {
        case 0: result |= value >> 7; break;          // RLC
        case 1: result |= uint32_t{value} << 7; break; // RRC
        case 2: result |= carryIn; break;             // RL
        case 3: result |= carryIn << 7; break;        // RR
        case 5: result |= value & 0x80U; break;       // SRA
        case 6: result |= 1; break;                   // SLL (undocumented)
        default: break;                               // SLA, SRL
        }
        setFlags(signZeroParity(lowByte(result)) | flagIf(carryOut, kCarry));
        return lowByte(result);
    }

    // BIT. Y and X come from the register, or from WZ for memory operands.
    void testBit(uint32_t bit, uint8_t value, uint8_t yxSource) {
        const uint8_t tested = lowByte(value & (1U << (bit & 7)));
        setFlags((r.f & kCarry) | kHalfCarry | (yxSource & kYx) | (tested & kSign) |
                 flagIf(tested == 0, kZero | kParity));
    }

    // CB opcodes other than BIT: shifts, RES and SET.
    uint8_t modify(uint8_t op, uint8_t value) {
        const uint32_t field = op >> 3;
        switch (op >> 6) {
        case 0: return shift(field, value);
        case 2: return lowByte(value & ~(1U << (field & 7)));
        default: return lowByte(value | (1U << (field & 7)));
        }
    }

    void executeCb() {
        const uint8_t op = z.fetchOpcode();
        const bool isBit = (op >> 6) == 1;
        if ((op & 7) != 6) {
            const uint8_t value = reg<Index::Hl>(op);
            if (isBit) {
                testBit(op >> 3, value, value);
            } else {
                setReg<Index::Hl>(op, modify(op, value));
            }
            return;
        }
        const uint8_t value = z.read(r.hl());
        z.idle(1);
        if (isBit) {
            testBit(op >> 3, value, highByte(r.wz));
        } else {
            z.write(r.hl(), modify(op, value));
        }
    }

    // DD CB d op: the displacement precedes the opcode, which is not an M1 fetch.
    template <Index I>
    void executeIndexedCb() {
        r.wz = offset(hl<I>(), z.fetchByte());
        const uint8_t op = z.fetchByte();
        z.idle(2);
        const uint8_t value = z.read(r.wz);
        z.idle(1);
        if ((op >> 6) == 1) {
            testBit(op >> 3, value, highByte(r.wz));
            return;
        }
        const uint8_t result = modify(op, value);
        z.write(r.wz, result);
        if ((op & 7) != 6) { // undocumented: the result is also copied to a register
            setReg<Index::Hl>(op, result);
        }
    }

    // --- Jumps ---

    void jumpRelative(bool taken) {
        const uint8_t displacement = z.fetchByte();
        if (taken) {
            z.idle(5);
            r.pc = offset(r.pc, displacement);
            r.wz = r.pc;
        }
    }
    void jumpAbsolute(bool taken) {
        r.wz = z.fetchWord();
        if (taken) {
            r.pc = r.wz;
        }
    }
    void call(bool taken) {
        r.wz = z.fetchWord();
        if (taken) {
            z.idle(1);
            z.push(r.pc);
            r.pc = r.wz;
        }
    }
    void returnFromCall() {
        r.pc = z.pop();
        r.wz = r.pc;
    }
    void restart(uint8_t address) {
        z.idle(1);
        z.push(r.pc);
        r.pc = address;
        r.wz = r.pc;
    }

    // --- Memory transfers ---

    void storeWord(uint16_t value) { // LD (nn),rr
        const uint16_t address = z.fetchWord();
        r.wz = word(address + 1U);
        z.write(address, lowByte(value));
        z.write(r.wz, highByte(value));
    }
    uint16_t loadWord() { // LD rr,(nn)
        const uint16_t address = z.fetchWord();
        r.wz = word(address + 1U);
        const uint8_t low = z.read(address);
        return word(z.read(r.wz), low);
    }
    void storeAccumulator(uint16_t address) {
        z.write(address, r.a);
        r.wz = word(r.a, lowByte(address + 1U));
    }
    void loadAccumulator(uint16_t address) {
        r.a = z.read(address);
        r.wz = word(address + 1U);
    }

    template <Index I>
    void exchangeStackTop() { // EX (SP),HL
        const uint16_t high = word(r.sp + 1U);
        const uint8_t low = z.read(r.sp);
        r.wz = word(z.read(high), low);
        z.idle(1);
        z.write(high, highByte(hl<I>()));
        z.write(r.sp, lowByte(hl<I>()));
        z.idle(2);
        setHl<I>(r.wz);
    }

    void exchangeAlternates() { // EXX
        const uint16_t bc = r.bc();
        const uint16_t de = r.de();
        const uint16_t hl = r.hl();
        setBc(r.bcAlt);
        setDe(r.deAlt);
        setHl(r.hlAlt);
        r.bcAlt = bc;
        r.deAlt = de;
        r.hlAlt = hl;
    }

    void rotateDigits(bool left) { // RLD and RRD
        const uint16_t address = r.hl();
        const uint8_t value = z.read(address);
        z.idle(4);
        const uint32_t digit = r.a & 0x0FU;
        z.write(address, left ? lowByte((value << 4) | digit) : lowByte((digit << 4) | (value >> 4)));
        r.a = lowByte((r.a & 0xF0U) | (left ? value >> 4 : value & 0x0F));
        r.wz = word(address + 1U);
        setFlags((r.f & kCarry) | signZeroParity(r.a));
    }

    // --- Block instructions ---

    // Runs the instruction again by moving PC back to its ED prefix. Interrupts can be
    // accepted in between, and Y and X leak from PC.
    void repeat() {
        z.idle(5);
        r.pc = word(r.pc - 2U);
        r.wz = word(r.pc + 1U);
        setFlags((r.f & ~kYx) | (highByte(r.pc) & kYx));
    }

    void blockLoad(uint16_t direction, bool repeats) { // LDI, LDD, LDIR, LDDR
        const uint8_t value = z.read(r.hl());
        z.write(r.de(), value);
        z.idle(2);
        setHl(word(r.hl() + direction));
        setDe(word(r.de() + direction));
        setBc(word(r.bc() - 1U));
        const uint8_t sum = lowByte(uint32_t{r.a} + value);
        setFlags((r.f & (kSign | kZero | kCarry)) | (sum & kX) | flagIf((sum & 0x02) != 0, kY) |
                 flagIf(r.bc() != 0, kParity));
        if (repeats && r.bc() != 0) {
            repeat();
        }
    }

    void blockCompare(uint16_t direction, bool repeats) { // CPI, CPD, CPIR, CPDR
        const uint8_t value = z.read(r.hl());
        z.idle(5);
        const uint8_t result = lowByte(uint32_t{r.a} - value);
        const uint8_t half = (r.a ^ value ^ result) & kHalfCarry;
        const uint8_t adjusted = lowByte(result - (half != 0 ? 1U : 0U));
        setHl(word(r.hl() + direction));
        setBc(word(r.bc() - 1U));
        r.wz = word(r.wz + direction);
        setFlags((r.f & kCarry) | kSubtract | half | (result & kSign) |
                 flagIf(result == 0, kZero) | (adjusted & kX) |
                 flagIf((adjusted & 0x02) != 0, kY) | flagIf(r.bc() != 0, kParity));
        if (repeats && r.bc() != 0 && result != 0) {
            repeat();
        }
    }

    // Flags of block I/O: officially undefined, in fact a mix of B, the data and `sum`.
    void blockIoFlags(uint8_t value, uint32_t sum, bool repeats) {
        setFlags(signZero(r.b) | flagIf((value & 0x80) != 0, kSubtract) |
                 flagIf(sum > 0xFF, kHalfCarry | kCarry) | parity(lowByte((sum & 7) ^ r.b)));
        if (!repeats || r.b == 0) {
            return;
        }
        repeat();
        // The interrupted loop also adjusts B internally, which shows in H and P/V.
        uint32_t flags = r.f;
        uint32_t count = r.b;
        if (carry()) {
            const bool negative = (value & 0x80) != 0;
            count += negative ? 0U - 1 : 1U;
            flags = (flags & ~uint32_t{kHalfCarry}) |
                    flagIf((r.b & 0x0F) == (negative ? 0x00 : 0x0F), kHalfCarry);
        }
        setFlags(flags ^ (parity(lowByte(count & 7)) ^ kParity));
    }
    void blockIn(uint16_t direction, bool repeats) { // INI, IND, INIR, INDR
        z.idle(1);
        const uint8_t value = z.readPort(r.bc());
        r.wz = word(r.bc() + direction);
        z.write(r.hl(), value);
        --r.b;
        setHl(word(r.hl() + direction));
        blockIoFlags(value, uint32_t{value} + lowByte(uint32_t{r.c} + direction), repeats);
    }
    void blockOut(uint16_t direction, bool repeats) { // OUTI, OUTD, OTIR, OTDR
        z.idle(1);
        const uint8_t value = z.read(r.hl());
        --r.b;
        r.wz = word(r.bc() + direction);
        z.writePort(r.bc(), value);
        setHl(word(r.hl() + direction));
        blockIoFlags(value, uint32_t{value} + r.l, repeats);
    }

    // --- ED prefix ---

    void loadInterruptRegister(uint8_t value) { // LD A,I and LD A,R
        z.idle(1);
        r.a = value;
        setFlags((r.f & kCarry) | signZero(value) | flagIf(r.iff2, kParity));
        z.afterLoadIff_ = true;
    }

    void executeEd() {
        const uint8_t op = z.fetchOpcode();
        const uint32_t field = op >> 3;
        const uint32_t pairField = op >> 4;
        switch (op) {
        case 0x40: case 0x48: case 0x50: case 0x58:
        case 0x60: case 0x68: case 0x70: case 0x78: { // IN r,(C)
            const uint8_t value = z.readPort(r.bc());
            r.wz = word(r.bc() + 1U);
            if (op != 0x70) { // undocumented IN (C) only sets the flags
                setReg<Index::Hl>(field, value);
            }
            setFlags((r.f & kCarry) | signZeroParity(value));
            break;
        }
        case 0x41: case 0x49: case 0x51: case 0x59:
        case 0x61: case 0x69: case 0x71: case 0x79: // OUT (C),r
            r.wz = word(r.bc() + 1U);
            // Undocumented OUT (C),0. CMOS versions output $FF.
            z.writePort(r.bc(), op == 0x71 ? uint8_t{0} : reg<Index::Hl>(field));
            break;
        case 0x42: case 0x52: case 0x62: case 0x72: // SBC HL,rr
            addWithCarry16(pair<Index::Hl>(pairField), true);
            break;
        case 0x4A: case 0x5A: case 0x6A: case 0x7A: // ADC HL,rr
            addWithCarry16(pair<Index::Hl>(pairField), false);
            break;
        case 0x43: case 0x53: case 0x63: case 0x73:
            storeWord(pair<Index::Hl>(pairField));
            break;
        case 0x4B: case 0x5B: case 0x6B: case 0x7B:
            setPair<Index::Hl>(pairField, loadWord());
            break;
        case 0x44: case 0x4C: case 0x54: case 0x5C:
        case 0x64: case 0x6C: case 0x74: case 0x7C: // NEG
            r.a = subtract(0, r.a, false);
            break;
        case 0x45: case 0x4D: case 0x55: case 0x5D:
        case 0x65: case 0x6D: case 0x75: case 0x7D: // RETN; RETI does the same
            returnFromCall();
            r.iff1 = r.iff2;
            break;
        case 0x46: case 0x4E: case 0x66: case 0x6E: r.interruptMode = 0; break;
        case 0x56: case 0x76: r.interruptMode = 1; break;
        case 0x5E: case 0x7E: r.interruptMode = 2; break;
        case 0x47: z.idle(1); r.i = r.a; break;
        case 0x4F: z.idle(1); r.r = r.a; break;
        case 0x57: loadInterruptRegister(r.i); break;
        case 0x5F: loadInterruptRegister(r.r); break;
        case 0x67: rotateDigits(false); break;
        case 0x6F: rotateDigits(true); break;

        case 0xA0: case 0xB0: blockLoad(kUp, op == 0xB0); break;
        case 0xA8: case 0xB8: blockLoad(kDown, op == 0xB8); break;
        case 0xA1: case 0xB1: blockCompare(kUp, op == 0xB1); break;
        case 0xA9: case 0xB9: blockCompare(kDown, op == 0xB9); break;
        case 0xA2: case 0xB2: blockIn(kUp, op == 0xB2); break;
        case 0xAA: case 0xBA: blockIn(kDown, op == 0xBA); break;
        case 0xA3: case 0xB3: blockOut(kUp, op == 0xB3); break;
        case 0xAB: case 0xBB: blockOut(kDown, op == 0xBB); break;
        default: break; // undefined opcodes do nothing
        }
    }
    static constexpr uint16_t kUp = 1;
    static constexpr uint16_t kDown = 0xFFFF;

    // --- Main opcodes ---

    template <Index I>
    void executePrefixed() {
        const uint8_t op = z.fetchOpcode();
        previousQ = 0; // the prefix counts as an instruction that keeps the flags
        switch (op) {
        case 0xDD:
        case 0xFD: z.pendingPrefix_ = op; break; // only the last prefix counts
        case 0xED: executeEd(); break;           // unaffected by the prefix
        case 0xCB: executeIndexedCb<I>(); break;
        default: executeMain<I>(op); break;
        }
    }

    template <Index I>
    void load(uint8_t op) { // LD r,r'
        const uint32_t to = op >> 3;
        // Next to a memory operand, H and L are never replaced by index halves.
        if ((op & 7) == 6) {
            setReg<Index::Hl>(to, z.read(operandAddress<I>()));
        } else if ((to & 7) == 6) {
            const uint16_t address = operandAddress<I>();
            z.write(address, reg<Index::Hl>(op));
        } else {
            setReg<I>(to, reg<I>(op));
        }
    }

    template <Index I>
    void storeImmediate() { // LD (HL),n
        if constexpr (I == Index::Hl) {
            z.write(r.hl(), z.fetchByte());
        } else {
            r.wz = offset(hl<I>(), z.fetchByte());
            const uint8_t value = z.fetchByte();
            z.idle(2); // overlaps the address calculation
            z.write(r.wz, value);
        }
    }

    template <Index I>
    void executeMain(uint8_t op) {
        if (op >= 0x40 && op < 0x80 && op != 0x76) {
            load<I>(op);
            return;
        }
        if (op >= 0x80 && op < 0xC0) {
            accumulate(op >> 3, readOperand<I>(op));
            return;
        }
        const uint32_t field = op >> 3;
        const uint32_t pairField = op >> 4;
        switch (op) {
        case 0x00: break; // NOP
        case 0x01: case 0x11: case 0x21: case 0x31: setPair<I>(pairField, z.fetchWord()); break;
        case 0x02: storeAccumulator(r.bc()); break;
        case 0x12: storeAccumulator(r.de()); break;
        case 0x0A: loadAccumulator(r.bc()); break;
        case 0x1A: loadAccumulator(r.de()); break;
        case 0x22: storeWord(hl<I>()); break;
        case 0x2A: setHl<I>(loadWord()); break;
        case 0x32: storeAccumulator(z.fetchWord()); break;
        case 0x3A: loadAccumulator(z.fetchWord()); break;
        case 0x03: case 0x13: case 0x23: case 0x33:
            z.idle(2);
            setPair<I>(pairField, word(pair<I>(pairField) + 1U));
            break;
        case 0x0B: case 0x1B: case 0x2B: case 0x3B:
            z.idle(2);
            setPair<I>(pairField, word(pair<I>(pairField) - 1U));
            break;
        case 0x09: case 0x19: case 0x29: case 0x39:
            setHl<I>(add16(hl<I>(), pair<I>(pairField)));
            break;
        case 0x04: case 0x0C: case 0x14: case 0x1C:
        case 0x24: case 0x2C: case 0x34: case 0x3C: stepOperand<I>(field, true); break;
        case 0x05: case 0x0D: case 0x15: case 0x1D:
        case 0x25: case 0x2D: case 0x35: case 0x3D: stepOperand<I>(field, false); break;
        case 0x06: case 0x0E: case 0x16: case 0x1E:
        case 0x26: case 0x2E: case 0x3E: setReg<I>(field, z.fetchByte()); break;
        case 0x36: storeImmediate<I>(); break;
        case 0x07: case 0x0F: case 0x17: case 0x1F: rotateAccumulator(field); break;
        case 0x08: { // EX AF,AF'
            const uint16_t af = r.af();
            setAf(r.afAlt);
            r.afAlt = af;
            break;
        }
        case 0x10: // DJNZ
            z.idle(1);
            --r.b;
            jumpRelative(r.b != 0);
            break;
        case 0x18: jumpRelative(true); break;
        case 0x20: case 0x28: case 0x30: case 0x38: jumpRelative(condition(field & 3)); break;
        case 0x27: decimalAdjust(); break;
        case 0x2F: // CPL
            r.a = lowByte(~uint32_t{r.a});
            setFlags((r.f & (kSign | kZero | kParity | kCarry)) | (r.a & kYx) | kHalfCarry |
                     kSubtract);
            break;
        case 0x37: setCarry(kCarry); break;                        // SCF
        case 0x3F: setCarry(carry() ? kHalfCarry : kCarry); break; // CCF
        case 0x76: z.halted_ = true; break;

        case 0xC0: case 0xC8: case 0xD0: case 0xD8:
        case 0xE0: case 0xE8: case 0xF0: case 0xF8: // RET cc
            z.idle(1);
            if (condition(field)) {
                returnFromCall();
            }
            break;
        case 0xC9: returnFromCall(); break;
        case 0xC1: setBc(z.pop()); break;
        case 0xD1: setDe(z.pop()); break;
        case 0xE1: setHl<I>(z.pop()); break;
        case 0xF1: setAf(z.pop()); break;
        case 0xC5: case 0xD5: case 0xE5: case 0xF5:
            z.idle(1);
            z.push(op == 0xF5 ? r.af() : pair<I>(pairField));
            break;
        case 0xC2: case 0xCA: case 0xD2: case 0xDA:
        case 0xE2: case 0xEA: case 0xF2: case 0xFA: jumpAbsolute(condition(field)); break;
        case 0xC3: jumpAbsolute(true); break;
        case 0xC4: case 0xCC: case 0xD4: case 0xDC:
        case 0xE4: case 0xEC: case 0xF4: case 0xFC: call(condition(field)); break;
        case 0xCD: call(true); break;
        case 0xC6: case 0xCE: case 0xD6: case 0xDE:
        case 0xE6: case 0xEE: case 0xF6: case 0xFE: accumulate(field, z.fetchByte()); break;
        case 0xC7: case 0xCF: case 0xD7: case 0xDF:
        case 0xE7: case 0xEF: case 0xF7: case 0xFF: restart(op & 0x38); break;
        case 0xCB: executeCb(); break;
        case 0xD3: { // OUT (n),A
            const uint8_t port = z.fetchByte();
            z.writePort(word(r.a, port), r.a);
            r.wz = word(r.a, lowByte(port + 1U));
            break;
        }
        case 0xDB: { // IN A,(n)
            const uint16_t port = word(r.a, z.fetchByte());
            r.a = z.readPort(port);
            r.wz = word(port + 1U);
            break;
        }
        case 0xD9: exchangeAlternates(); break;
        case 0xE3: exchangeStackTop<I>(); break;
        case 0xE9: r.pc = hl<I>(); break; // JP (HL)
        case 0xEB: {                      // EX DE,HL: never uses the index registers
            const uint16_t de = r.de();
            setDe(r.hl());
            setHl(de);
            break;
        }
        case 0xF9: z.idle(2); r.sp = hl<I>(); break;
        case 0xF3:
            r.iff1 = false;
            r.iff2 = false;
            break;
        case 0xFB:
            r.iff1 = true;
            r.iff2 = true;
            z.afterEi_ = true;
            break;
        case 0xDD: executePrefixed<Index::Ix>(); break;
        case 0xFD: executePrefixed<Index::Iy>(); break;
        case 0xED: executeEd(); break;
        default: break;
        }
    }
};

void Z80::execute(uint8_t opcode) { Ops(*this).executeMain<Index::Hl>(opcode); }

} // namespace emu
