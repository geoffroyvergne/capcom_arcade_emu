// Instruction handlers and opcode decoding.
//
// Handlers perform their bus accesses in hardware order. idle() stands for the
// internal cycles and prefetch() for the final fetch, whose position relative to
// the operand write is part of each instruction's documented behaviour.

#include "cpu/m68k/m68k.hpp"

#include <bit>
#include <cstddef>
#include <utility>

namespace emu {
namespace {

enum class Size : uint8_t { Byte = 1, Word = 2, Long = 4 };

template <Size S>
constexpr uint32_t kMask = S == Size::Byte ? 0xFFU : S == Size::Word ? 0xFFFFU : 0xFFFFFFFFU;
template <Size S>
constexpr uint32_t kSign = S == Size::Byte ? 0x80U : S == Size::Word ? 0x8000U : 0x80000000U;

constexpr uint32_t signExtend8(uint32_t value) {
    return static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(value)));
}
constexpr uint32_t signExtend16(uint32_t value) {
    return static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(value)));
}

template <Size S>
constexpr void setLow(uint32_t& reg, uint32_t value) {
    reg = (reg & ~kMask<S>) | (value & kMask<S>);
}

enum class Alu { Add, Sub, And, Or, Eor, Cmp };
enum class Unary { Neg, Negx, Not, Clr };
enum class Bit { Test, Change, Clear, Set };
enum class Shift { Arithmetic, Logical, RotateExtend, Rotate };

constexpr uint32_t modeOf(uint16_t op) { return (op >> 3) & 7U; }
constexpr uint32_t regOf(uint16_t op) { return op & 7U; }
constexpr uint32_t reg9Of(uint16_t op) { return (op >> 9) & 7U; }

// Position of an addressing mode in the EA masks below, or 12 if invalid.
constexpr uint32_t eaIndex(uint32_t mode, uint32_t reg) {
    return mode < 7 ? mode : (reg < 5 ? 7 + reg : 12);
}

// Sets of addressing modes accepted by instructions, one bit per eaIndex().
constexpr uint32_t kEaDn = 1U << 0;
constexpr uint32_t kEaAn = 1U << 1;
constexpr uint32_t kEaPostInc = 1U << 3;
constexpr uint32_t kEaPreDec = 1U << 4;
constexpr uint32_t kEaImmediate = 1U << 11;
constexpr uint32_t kEaAll = 0xFFF;
constexpr uint32_t kEaData = kEaAll & ~kEaAn;
constexpr uint32_t kEaAlterable = 0x1FF;
constexpr uint32_t kEaDataAlterable = kEaAlterable & ~kEaAn;
constexpr uint32_t kEaMemoryAlterable = kEaDataAlterable & ~kEaDn;
constexpr uint32_t kEaControl = 0x7E4;
constexpr uint32_t kEaControlAlterable = kEaControl & kEaAlterable;

constexpr bool eaIn(uint16_t op, uint32_t allowed) {
    return ((allowed >> eaIndex(modeOf(op), regOf(op))) & 1U) != 0;
}
constexpr bool isMemoryOperand(uint16_t op) {
    return eaIn(op, kEaAll & ~(kEaDn | kEaAn | kEaImmediate));
}

// Total cycles of DIVU and DIVS, excluding the operand fetch. The microcode's
// shift-and-subtract loop depends on the quotient bits (algorithm by Jorge Cwik).
uint32_t divuCycles(uint32_t dividend, uint32_t divisor) {
    if ((dividend >> 16) >= divisor) {
        return 10;
    }
    uint32_t halfCycles = 38;
    const uint32_t shifted = divisor << 16;
    for (uint32_t i = 0; i < 15; ++i) {
        const bool carry = (dividend & 0x80000000U) != 0;
        dividend <<= 1;
        if (carry) {
            dividend -= shifted;
        } else if (dividend >= shifted) {
            dividend -= shifted;
            halfCycles += 1;
        } else {
            halfCycles += 2;
        }
    }
    return halfCycles * 2;
}

uint32_t magnitude(uint32_t value) { return (value & 0x80000000U) != 0 ? 0U - value : value; }

uint32_t divsCycles(uint32_t dividend, uint32_t divisor) {
    const bool negativeDividend = (dividend & 0x80000000U) != 0;
    const bool negativeDivisor = (divisor & 0x80000000U) != 0;
    uint32_t halfCycles = negativeDividend ? 7 : 6;
    if ((magnitude(dividend) >> 16) >= magnitude(divisor)) {
        return (halfCycles + 2) * 2;
    }
    halfCycles += 55;
    if (!negativeDivisor) {
        halfCycles = negativeDividend ? halfCycles + 1 : halfCycles - 1;
    }
    const uint32_t quotient = magnitude(dividend) / magnitude(divisor);
    // One extra step per zero among the quotient's upper 15 bits.
    halfCycles += 15 - static_cast<uint32_t>(std::popcount((quotient >> 1) & 0x7FFFU));
    return halfCycles * 2;
}

} // namespace

struct M68000::Ops {
    // --- Condition codes ---

    static bool flag(const M68000& c, uint16_t bit) { return (c.regs_.sr & bit) != 0; }
    static void setFlag(M68000& c, uint16_t bit, bool on) {
        c.regs_.sr = static_cast<uint16_t>(on ? c.regs_.sr | bit : c.regs_.sr & ~bit);
    }
    static void setCcr(M68000& c, uint32_t value) {
        c.regs_.sr = static_cast<uint16_t>((c.regs_.sr & 0xFF00) | (value & 0x1F));
    }

    template <Size S>
    static void setNz(M68000& c, uint32_t result) {
        setFlag(c, kNegative, (result & kSign<S>) != 0);
        setFlag(c, kZero, (result & kMask<S>) == 0);
    }
    template <Size S>
    static void setLogicFlags(M68000& c, uint32_t result) {
        setNz<S>(c, result);
        setFlag(c, kOverflow, false);
        setFlag(c, kCarry, false);
    }

    static bool condition(const M68000& c, uint32_t code) {
        const bool carry = flag(c, kCarry);
        const bool overflow = flag(c, kOverflow);
        const bool zero = flag(c, kZero);
        const bool negative = flag(c, kNegative);
        switch (code & 15U) {
        case 0: return true;                               // T
        case 1: return false;                              // F
        case 2: return !carry && !zero;                    // HI
        case 3: return carry || zero;                      // LS
        case 4: return !carry;                             // CC
        case 5: return carry;                              // CS
        case 6: return !zero;                              // NE
        case 7: return zero;                               // EQ
        case 8: return !overflow;                          // VC
        case 9: return overflow;                           // VS
        case 10: return !negative;                         // PL
        case 11: return negative;                          // MI
        case 12: return negative == overflow;              // GE
        case 13: return negative != overflow;              // LT
        case 14: return !zero && negative == overflow;     // GT
        default: return zero || negative != overflow;      // LE
        }
    }

    // --- Arithmetic. Sets every flag but X, which callers copy from C if needed. ---

    template <Size S>
    static uint32_t add(M68000& c, uint32_t source, uint32_t dest, uint32_t carryIn = 0) {
        const uint32_t result = (dest + source + carryIn) & kMask<S>;
        const uint32_t carries = (source & dest) | (~result & (source | dest));
        setNz<S>(c, result);
        setFlag(c, kCarry, (carries & kSign<S>) != 0);
        setFlag(c, kOverflow, ((source ^ result) & (dest ^ result) & kSign<S>) != 0);
        return result;
    }

    template <Size S>
    static uint32_t sub(M68000& c, uint32_t source, uint32_t dest, uint32_t borrowIn = 0) {
        const uint32_t result = (dest - source - borrowIn) & kMask<S>;
        const uint32_t borrows = (source & ~dest) | (result & (source | ~dest));
        setNz<S>(c, result);
        setFlag(c, kCarry, (borrows & kSign<S>) != 0);
        setFlag(c, kOverflow, ((source ^ dest) & (result ^ dest) & kSign<S>) != 0);
        return result;
    }

    static void copyCarryToExtend(M68000& c) { setFlag(c, kExtend, flag(c, kCarry)); }

    template <Alu A, Size S>
    static uint32_t alu(M68000& c, uint32_t source, uint32_t dest) {
        uint32_t result = 0;
        if constexpr (A == Alu::Add) {
            result = add<S>(c, source, dest);
            copyCarryToExtend(c);
        } else if constexpr (A == Alu::Sub) {
            result = sub<S>(c, source, dest);
            copyCarryToExtend(c);
        } else if constexpr (A == Alu::Cmp) {
            result = sub<S>(c, source, dest);
        } else {
            result = A == Alu::And ? dest & source : A == Alu::Or ? dest | source : dest ^ source;
            setLogicFlags<S>(c, result);
        }
        return result;
    }

    // ADDX, SUBX and NEGX only ever clear Z, for multi-precision comparisons.
    template <bool IsAdd, Size S>
    static uint32_t extended(M68000& c, uint32_t source, uint32_t dest) {
        const bool wasZero = flag(c, kZero);
        const uint32_t extend = flag(c, kExtend) ? 1 : 0;
        const uint32_t result =
            IsAdd ? add<S>(c, source, dest, extend) : sub<S>(c, source, dest, extend);
        copyCarryToExtend(c);
        setFlag(c, kZero, wasZero && result == 0);
        return result;
    }

    // Decimal operations, including the officially undefined N and V flags.
    static void setDecimalFlags(M68000& c, uint32_t result, bool carry, bool overflow) {
        setFlag(c, kCarry, carry);
        setFlag(c, kExtend, carry);
        setFlag(c, kOverflow, overflow);
        setFlag(c, kNegative, (result & 0x80) != 0);
        if ((result & 0xFF) != 0) {
            setFlag(c, kZero, false);
        }
    }
    static uint32_t addDecimal(M68000& c, uint32_t source, uint32_t dest) {
        const uint32_t binary = source + dest + (flag(c, kExtend) ? 1 : 0);
        const uint32_t carries = ((source & dest) | (~binary & (source | dest))) & 0x88;
        const uint32_t decimalCarries = (((binary + 0x66) ^ binary) & 0x110) >> 1;
        const uint32_t digits = carries | decimalCarries;
        const uint32_t result = binary + digits - (digits >> 2);
        setDecimalFlags(c, result, ((carries | (binary & ~result)) & 0x80) != 0,
                        (~binary & result & 0x80) != 0);
        return result & 0xFF;
    }
    static uint32_t subDecimal(M68000& c, uint32_t source, uint32_t dest) {
        const uint32_t binary = dest - source - (flag(c, kExtend) ? 1 : 0);
        const uint32_t borrows = ((~dest & source) | (binary & (~dest | source))) & 0x88;
        const uint32_t result = binary - (borrows - (borrows >> 2));
        setDecimalFlags(c, result, ((borrows | (~binary & result)) & 0x80) != 0,
                        (binary & ~result & 0x80) != 0);
        return result & 0xFF;
    }

    // --- Operands ---

    template <Size S>
    static uint32_t readMemory(M68000& c, uint32_t address, Space space = Space::Data) {
        if constexpr (S == Size::Byte) {
            return c.read8(address, space);
        } else if constexpr (S == Size::Word) {
            return c.read16(address, space);
        } else {
            return c.read32(address, space);
        }
    }

    template <Size S>
    static void writeMemory(M68000& c, uint32_t address, uint32_t value) {
        if constexpr (S == Size::Byte) {
            c.write8(address, static_cast<uint8_t>(value));
        } else {
            if constexpr (S == Size::Long) {
                c.write16(address, static_cast<uint16_t>(value >> 16));
                address += 2;
            }
            c.write16(address, static_cast<uint16_t>(value));
        }
    }
    // Read-modify-write instructions store the low word of a long first.
    template <Size S>
    static void writeBack(M68000& c, uint32_t address, uint32_t value) {
        if constexpr (S == Size::Long) {
            c.write16(address + 2, static_cast<uint16_t>(value));
            c.write16(address, static_cast<uint16_t>(value >> 16));
        } else {
            writeMemory<S>(c, address, value);
        }
    }

    // PC-relative operands are read from program space.
    static Space operandSpace(uint16_t op) {
        return modeOf(op) == 7 && regOf(op) >= 2 ? Space::Program : Space::Data;
    }

    // A7 stays even: byte accesses move it by 2.
    template <Size S>
    static uint32_t stepOf(uint32_t reg) {
        return S == Size::Byte && reg == 7 ? 2 : static_cast<uint32_t>(S);
    }

    // Base + 8-bit displacement + index register, from a brief extension word.
    static uint32_t indexed(const M68000& c, uint32_t base, uint16_t extension) {
        const uint32_t reg = (extension >> 12) & 7U;
        uint32_t index = (extension & 0x8000) != 0 ? c.regs_.a[reg] : c.regs_.d[reg];
        if ((extension & 0x0800) == 0) {
            index = signExtend16(index);
        }
        return base + signExtend8(extension) + index;
    }

    static uint32_t fetchLong(M68000& c) {
        const uint32_t high = c.fetchExtension();
        return (high << 16) | c.fetchExtension();
    }

    // Address of a memory operand, with the cycles needed to compute it.
    template <Size S>
    static uint32_t address(M68000& c, uint32_t mode, uint32_t reg) {
        uint32_t& an = c.regs_.a[reg];
        switch (mode) {
        case 2:
            return an;
        case 3: {
            const uint32_t result = an;
            an += stepOf<S>(reg);
            return result;
        }
        case 4:
            c.idle(2);
            an -= stepOf<S>(reg);
            return an;
        case 5:
            return an + signExtend16(c.fetchExtension());
        case 6:
            c.idle(2);
            return indexed(c, an, c.fetchExtension());
        default:
            break;
        }
        switch (reg) {
        case 0:
            return signExtend16(c.fetchExtension());
        case 1:
            return fetchLong(c);
        case 2: {
            const uint32_t base = c.regs_.pc;
            return base + signExtend16(c.fetchExtension());
        }
        default: {
            const uint32_t base = c.regs_.pc;
            c.idle(2);
            return indexed(c, base, c.fetchExtension());
        }
        }
    }

    template <Size S>
    static uint32_t fetchImmediate(M68000& c) {
        return S == Size::Long ? fetchLong(c) : c.fetchExtension() & kMask<S>;
    }

    struct Operand {
        uint32_t value;
        uint32_t address; // memory operands only
    };

    template <Size S>
    static Operand readOperand(M68000& c, uint16_t op) {
        const uint32_t mode = modeOf(op);
        const uint32_t reg = regOf(op);
        if (mode == 0) {
            return {c.regs_.d[reg] & kMask<S>, 0};
        }
        if (mode == 1) {
            return {c.regs_.a[reg] & kMask<S>, 0};
        }
        if (mode == 7 && reg == 4) {
            return {fetchImmediate<S>(c), 0};
        }
        if (S == Size::Long && mode == 3) { // incremented only once the read succeeds
            const uint32_t where = c.regs_.a[reg];
            const uint32_t value = c.read32(where);
            c.regs_.a[reg] += 4;
            return {value, where};
        }
        const uint32_t where = address<S>(c, mode, reg);
        if (mode == 4) {
            c.faultPcOffset_ = S == Size::Long ? 0 : 2;
        } else if (mode >= 5 && !(mode == 7 && reg < 2)) { // modes with a displacement
            c.faultPcOffset_ = 0U - 2;
        }
        return {readMemory<S>(c, where, operandSpace(op)), where};
    }
    template <Size S>
    static uint32_t readEa(M68000& c, uint16_t op) {
        return readOperand<S>(c, op).value;
    }

    // Final prefetch and store shared by read-modify-write instructions.
    template <Size S>
    static void finish(M68000& c, uint16_t op, const Operand& operand, uint32_t result,
                       uint32_t longRegisterIdle) {
        c.prefetch();
        if (modeOf(op) == 0) {
            setLow<S>(c.regs_.d[regOf(op)], result);
            if constexpr (S == Size::Long) {
                c.idle(longRegisterIdle);
            }
        } else {
            writeBack<S>(c, operand.address, result);
        }
    }

    // --- Data movement ---

    template <Size S>
    static void move(M68000& c, uint16_t op) {
        const uint32_t value = readEa<S>(c, op);
        const uint32_t mode = (op >> 6) & 7U;
        const uint32_t reg = reg9Of(op);
        uint32_t& an = c.regs_.a[reg];
        c.faultPcOffset_ = 0;

        if (mode == 0) {
            setLogicFlags<S>(c, value);
            setLow<S>(c.regs_.d[reg], value);
            c.prefetch();
        } else if (mode == 4) {
            setLogicFlags<S>(c, value);
            c.prefetch();
            if constexpr (S == Size::Long) {
                c.write16(an - 2, static_cast<uint16_t>(value));
                c.write16(an - 4, static_cast<uint16_t>(value >> 16));
                an -= 4;
            } else {
                c.opcode_ = c.ir_; // already replaced, as an address error frame shows
                an -= stepOf<S>(reg);
                writeMemory<S>(c, an, value);
            }
        } else if (mode == 7 && reg == 1 && isMemoryOperand(op)) {
            // Writes before the second address word is replaced in the queue.
            const uint32_t high = c.fetchExtension();
            moveStore<S>(c, op, (high << 16) | c.irc_, value);
            c.fetchExtension();
            c.prefetch();
        } else if (mode == 2 || mode == 3) {
            c.faultPcOffset_ = 2;
            moveStore<S>(c, op, an, value);
            if (mode == 3) {
                an += stepOf<S>(reg);
            }
            c.prefetch();
        } else {
            moveStore<S>(c, op, address<S>(c, mode, reg), value);
            c.prefetch();
        }
    }

    template <Size S>
    static void moveStore(M68000& c, uint16_t op, uint32_t where, uint32_t value) {
        if (S == Size::Long && (where & 1) != 0) {
            setFaultedMoveFlags(c, op, value);
        } else {
            setLogicFlags<S>(c, value);
        }
        writeMemory<S>(c, where, value);
    }

    // MOVE.L tests its operand in two halves, in parallel with the other work. An address
    // error on the write stacks whatever flags are ready by then.
    static void setFaultedMoveFlags(M68000& c, uint16_t op, uint32_t value) {
        const uint32_t mode = (op >> 6) & 7U;
        const bool fromMemory = isMemoryOperand(op);
        const bool isAbsoluteLong = mode == 7 && reg9Of(op) == 1;
        if (mode == 2 || mode == 3 || (isAbsoluteLong && fromMemory)) {
            if (fromMemory) {
                setLogicFlags<Size::Word>(c, value);
            }
        } else if (mode == 7 || fromMemory) {
            setLogicFlags<Size::Long>(c, value);
        } else {
            setNz<Size::Long>(c, value);
        }
    }

    template <Size S>
    static void movea(M68000& c, uint16_t op) {
        const uint32_t value = readEa<S>(c, op);
        c.regs_.a[reg9Of(op)] = S == Size::Word ? signExtend16(value) : value;
        c.prefetch();
    }

    static void moveq(M68000& c, uint16_t op) {
        const uint32_t value = signExtend8(op);
        c.regs_.d[reg9Of(op)] = value;
        setLogicFlags<Size::Long>(c, value);
        c.prefetch();
    }

    static void lea(M68000& c, uint16_t op) {
        const uint32_t where = address<Size::Long>(c, modeOf(op), regOf(op));
        c.regs_.a[reg9Of(op)] = where;
        if (isIndexed(op)) {
            c.idle(2);
        }
        c.prefetch();
    }

    static bool isIndexed(uint16_t op) {
        return modeOf(op) == 6 || (modeOf(op) == 7 && regOf(op) == 3);
    }

    static void pea(M68000& c, uint16_t op) {
        const uint32_t where = address<Size::Long>(c, modeOf(op), regOf(op));
        if (isIndexed(op)) {
            c.idle(2);
        }
        if (modeOf(op) == 7 && regOf(op) < 2) { // absolute modes push first
            c.push32(where);
            c.prefetch();
        } else {
            c.prefetch();
            c.push32(where);
        }
    }

    template <Size S>
    static void movemToMemory(M68000& c, uint16_t op) {
        const uint32_t mask = c.fetchExtension();
        c.faultPcOffset_ = 2;
        const uint32_t reg = regOf(op);
        const auto registerAt = [&c](uint32_t i) {
            return i < 8 ? c.regs_.d[i] : c.regs_.a[i - 8];
        };
        if (modeOf(op) == 4) { // reversed mask, stored downwards from A7 to D0
            uint32_t where = c.regs_.a[reg];
            for (uint32_t i = 0; i < 16; ++i) {
                if (((mask >> i) & 1U) != 0) {
                    where -= static_cast<uint32_t>(S);
                    writeBack<S>(c, where, registerAt(15 - i));
                }
            }
            c.regs_.a[reg] = where;
        } else {
            uint32_t where = address<S>(c, modeOf(op), reg);
            for (uint32_t i = 0; i < 16; ++i) {
                if (((mask >> i) & 1U) != 0) {
                    writeMemory<S>(c, where, registerAt(i));
                    where += static_cast<uint32_t>(S);
                }
            }
        }
        c.prefetch();
    }

    template <Size S>
    static void movemToRegisters(M68000& c, uint16_t op) {
        const uint32_t mask = c.fetchExtension();
        c.faultPcOffset_ = 2;
        const uint32_t reg = regOf(op);
        const bool postIncrement = modeOf(op) == 3;
        const Space space = operandSpace(op);
        uint32_t where = postIncrement ? c.regs_.a[reg] : address<S>(c, modeOf(op), reg);
        for (uint32_t i = 0; i < 16; ++i) {
            if (((mask >> i) & 1U) != 0) {
                uint32_t value = readMemory<S>(c, where, space);
                if constexpr (S == Size::Word) {
                    value = signExtend16(value);
                }
                (i < 8 ? c.regs_.d[i] : c.regs_.a[i - 8]) = value;
                where += static_cast<uint32_t>(S);
            }
        }
        c.read16(where, space); // the chip always reads one word too many
        if (postIncrement) {
            c.regs_.a[reg] = where;
        }
        c.prefetch();
    }

    // Transfers a register to or from every other byte, for 8-bit peripherals.
    template <Size S, bool ToMemory>
    static void movep(M68000& c, uint16_t op) {
        uint32_t where = c.regs_.a[regOf(op)] + signExtend16(c.fetchExtension());
        uint32_t& dn = c.regs_.d[reg9Of(op)];
        uint32_t value = 0;
        for (uint32_t shift = static_cast<uint32_t>(S) * 8; shift != 0; where += 2) {
            shift -= 8;
            if constexpr (ToMemory) {
                c.write8(where, static_cast<uint8_t>(dn >> shift));
            } else {
                value |= uint32_t{c.read8(where)} << shift;
            }
        }
        if constexpr (!ToMemory) {
            setLow<S>(dn, value);
        }
        c.prefetch();
    }

    static void exg(M68000& c, uint16_t op) {
        const uint32_t x = reg9Of(op);
        const uint32_t y = regOf(op);
        switch ((op >> 3) & 0x1FU) {
        case 0x08: std::swap(c.regs_.d[x], c.regs_.d[y]); break;
        case 0x09: std::swap(c.regs_.a[x], c.regs_.a[y]); break;
        default: std::swap(c.regs_.d[x], c.regs_.a[y]); break;
        }
        c.prefetch();
        c.idle(2);
    }

    static void swap(M68000& c, uint16_t op) {
        uint32_t& dn = c.regs_.d[regOf(op)];
        dn = std::rotl(dn, 16);
        setLogicFlags<Size::Long>(c, dn);
        c.prefetch();
    }

    template <Size S>
    static void ext(M68000& c, uint16_t op) {
        uint32_t& dn = c.regs_.d[regOf(op)];
        setLow<S>(dn, S == Size::Word ? signExtend8(dn) : signExtend16(dn));
        setLogicFlags<S>(c, dn);
        c.prefetch();
    }

    // --- Two-operand arithmetic and logic ---

    template <Alu A, Size S>
    static void aluToRegister(M68000& c, uint16_t op) {
        const uint32_t source = readEa<S>(c, op);
        uint32_t& dn = c.regs_.d[reg9Of(op)];
        const uint32_t result = alu<A, S>(c, source, dn & kMask<S>);
        if constexpr (A != Alu::Cmp) {
            setLow<S>(dn, result);
        }
        c.prefetch();
        if constexpr (S == Size::Long) {
            c.idle(A == Alu::Cmp || isMemoryOperand(op) ? 2 : 4);
        }
    }

    template <Alu A, Size S> // also EOR Dn,Dn
    static void aluToMemory(M68000& c, uint16_t op) {
        const Operand operand = readOperand<S>(c, op);
        const uint32_t source = c.regs_.d[reg9Of(op)] & kMask<S>;
        finish<S>(c, op, operand, alu<A, S>(c, source, operand.value), 4);
    }

    template <Alu A, Size S>
    static void aluImmediate(M68000& c, uint16_t op) {
        const uint32_t source = fetchImmediate<S>(c);
        const Operand operand = readOperand<S>(c, op);
        const uint32_t result = alu<A, S>(c, source, operand.value);
        if constexpr (A == Alu::Cmp) {
            c.prefetch();
            if (S == Size::Long && modeOf(op) == 0) {
                c.idle(2);
            }
        } else {
            finish<S>(c, op, operand, result, 4);
        }
    }

    template <Alu A, Size S>
    static void aluQuick(M68000& c, uint16_t op) {
        const uint32_t source = reg9Of(op) == 0 ? 8 : reg9Of(op);
        if (modeOf(op) == 1) { // whole register, no flags
            uint32_t& an = c.regs_.a[regOf(op)];
            an = A == Alu::Add ? an + source : an - source;
            c.prefetch();
            c.idle(4);
            return;
        }
        const Operand operand = readOperand<S>(c, op);
        finish<S>(c, op, operand, alu<A, S>(c, source, operand.value), 4);
    }

    template <Alu A, Size S>
    static void aluAddress(M68000& c, uint16_t op) {
        uint32_t source = readEa<S>(c, op);
        if constexpr (S == Size::Word) {
            source = signExtend16(source);
        }
        uint32_t& an = c.regs_.a[reg9Of(op)];
        c.prefetch();
        if constexpr (A == Alu::Cmp) {
            sub<Size::Long>(c, source, an);
            c.idle(2);
        } else {
            an = A == Alu::Add ? an + source : an - source;
            c.idle(S == Size::Long && isMemoryOperand(op) ? 2 : 4);
        }
    }

    template <bool IsAdd, Size S>
    static void extendedRegister(M68000& c, uint16_t op) {
        uint32_t& dest = c.regs_.d[reg9Of(op)];
        const uint32_t source = c.regs_.d[regOf(op)] & kMask<S>;
        setLow<S>(dest, extended<IsAdd, S>(c, source, dest & kMask<S>));
        c.prefetch();
        if constexpr (S == Size::Long) {
            c.idle(4);
        }
    }

    template <Size S>
    static uint32_t readPreDecrement(M68000& c, uint32_t reg) {
        uint32_t& an = c.regs_.a[reg];
        c.faultPcOffset_ = 2;
        if constexpr (S == Size::Long) {
            const uint32_t low = c.read16(an - 2);
            const uint32_t high = c.read16(an - 4);
            an -= 4;
            return (high << 16) | low;
        } else {
            an -= stepOf<S>(reg);
            return readMemory<S>(c, an);
        }
    }

    template <bool IsAdd, Size S>
    static void extendedMemory(M68000& c, uint16_t op) {
        c.idle(2);
        const uint32_t source = readPreDecrement<S>(c, regOf(op));
        const uint32_t dest = readPreDecrement<S>(c, reg9Of(op));
        const uint32_t where = c.regs_.a[reg9Of(op)];
        const uint32_t result = extended<IsAdd, S>(c, source, dest);
        if constexpr (S == Size::Long) {
            c.write16(where + 2, static_cast<uint16_t>(result));
            c.prefetch();
            c.write16(where, static_cast<uint16_t>(result >> 16));
        } else {
            c.prefetch();
            writeMemory<S>(c, where, result);
        }
    }

    template <bool IsAdd>
    static uint32_t decimal(M68000& c, uint32_t source, uint32_t dest) {
        return IsAdd ? addDecimal(c, source, dest) : subDecimal(c, source, dest);
    }

    template <bool IsAdd>
    static void decimalRegister(M68000& c, uint16_t op) {
        uint32_t& dest = c.regs_.d[reg9Of(op)];
        const uint32_t source = c.regs_.d[regOf(op)] & 0xFF;
        setLow<Size::Byte>(dest, decimal<IsAdd>(c, source, dest & 0xFF));
        c.prefetch();
        c.idle(2);
    }

    template <bool IsAdd>
    static void decimalMemory(M68000& c, uint16_t op) {
        c.idle(2);
        const uint32_t source = readPreDecrement<Size::Byte>(c, regOf(op));
        const uint32_t dest = readPreDecrement<Size::Byte>(c, reg9Of(op));
        const uint32_t result = decimal<IsAdd>(c, source, dest);
        c.prefetch();
        c.write8(c.regs_.a[reg9Of(op)], static_cast<uint8_t>(result));
    }

    template <Size S>
    static void cmpm(M68000& c, uint16_t op) {
        uint32_t& ay = c.regs_.a[regOf(op)];
        uint32_t& ax = c.regs_.a[reg9Of(op)];
        c.faultPcOffset_ = 2;
        // Ay is incremented during the read, one word at a time; Ax after it.
        const uint32_t from = ay;
        ay += S == Size::Long ? 2 : stepOf<S>(regOf(op));
        const uint32_t source = readMemory<S>(c, from);
        ay += S == Size::Long ? 2 : 0;
        const uint32_t dest = readMemory<S>(c, ax);
        ax += stepOf<S>(reg9Of(op));
        sub<S>(c, source, dest);
        c.prefetch();
    }

    // --- Multiply and divide ---

    template <bool Signed>
    static void mul(M68000& c, uint16_t op) {
        const uint32_t source = readEa<Size::Word>(c, op);
        uint32_t& dn = c.regs_.d[reg9Of(op)];
        c.prefetch();
        // Two cycles per 1 bit (MULU) or per bit change (MULS) in the source.
        const uint32_t steps = Signed ? (source ^ (source << 1)) & 0xFFFF : source;
        c.idle(34 + 2 * static_cast<uint32_t>(std::popcount(steps)));
        dn = Signed ? signExtend16(source) * signExtend16(dn) : source * (dn & 0xFFFF);
        setLogicFlags<Size::Long>(c, dn);
    }

    template <bool Signed>
    static void div(M68000& c, uint16_t op) {
        const uint32_t source = readEa<Size::Word>(c, op);
        uint32_t& dn = c.regs_.d[reg9Of(op)];
        if (source == 0) {
            setLogicFlags<Size::Long>(c, dn);
            c.raise(kVectorZeroDivide, c.regs_.pc, 8);
            return;
        }

        const uint32_t dividend = dn;
        const uint32_t divisor = Signed ? signExtend16(source) : source;
        uint32_t quotient = 0;
        uint32_t remainder = 0;
        bool overflow = false;
        if constexpr (Signed) {
            // On magnitudes, so that INT32_MIN / -1 is well defined.
            const bool negative = ((dividend ^ divisor) & 0x80000000U) != 0;
            quotient = magnitude(dividend) / magnitude(divisor);
            remainder = magnitude(dividend) % magnitude(divisor);
            overflow = quotient > (negative ? 0x8000U : 0x7FFFU);
            quotient = negative ? 0U - quotient : quotient;
            remainder = (dividend & 0x80000000U) != 0 ? 0U - remainder : remainder;
        } else {
            quotient = dividend / divisor;
            remainder = dividend % divisor;
            overflow = quotient > 0xFFFF;
        }

        setFlag(c, kCarry, false);
        setFlag(c, kOverflow, overflow);
        if (overflow) { // Dn is unchanged; N and Z are officially undefined
            setFlag(c, kNegative, true);
            setFlag(c, kZero, false);
        } else {
            setNz<Size::Word>(c, quotient);
            dn = (remainder << 16) | (quotient & 0xFFFF);
        }
        c.idle((Signed ? divsCycles(dividend, divisor) : divuCycles(dividend, divisor)) - 4);
        c.prefetch();
    }

    static void chk(M68000& c, uint16_t op) {
        const uint32_t bound = signExtend16(readEa<Size::Word>(c, op));
        const uint32_t value = signExtend16(c.regs_.d[reg9Of(op)]);
        const bool negative = (value & 0x80000000U) != 0;
        const bool tooHigh = static_cast<int32_t>(value) > static_cast<int32_t>(bound);
        // The upper bound is tested first, but a comparison that overflows also leaves
        // through the shorter path.
        sub<Size::Word>(c, bound & 0xFFFF, value & 0xFFFF);
        const bool slowPath = flag(c, kZero) || (flag(c, kNegative) && !flag(c, kOverflow));
        setFlag(c, kZero, value == 0);
        setFlag(c, kOverflow, false);
        setFlag(c, kCarry, false);
        setFlag(c, kNegative, negative);
        if (negative || tooHigh) {
            c.raise(kVectorChk, c.regs_.pc, slowPath ? 10 : 8);
            return;
        }
        c.prefetch();
        c.idle(6);
    }

    // --- One-operand instructions ---

    template <Unary U, Size S>
    static void unary(M68000& c, uint16_t op) {
        const Operand operand = readOperand<S>(c, op); // CLR reads too
        uint32_t result = 0;
        if constexpr (U == Unary::Neg) {
            result = sub<S>(c, operand.value, 0);
            copyCarryToExtend(c);
        } else if constexpr (U == Unary::Negx) {
            result = extended<false, S>(c, operand.value, 0);
        } else {
            result = U == Unary::Not ? ~operand.value : 0;
            setLogicFlags<S>(c, result);
        }
        finish<S>(c, op, operand, result, 2);
    }

    static void nbcd(M68000& c, uint16_t op) {
        const Operand operand = readOperand<Size::Byte>(c, op);
        finish<Size::Byte>(c, op, operand, subDecimal(c, operand.value, 0), 0);
        if (modeOf(op) == 0) {
            c.idle(2);
        }
    }

    template <Size S>
    static void tst(M68000& c, uint16_t op) {
        setLogicFlags<S>(c, readEa<S>(c, op));
        c.prefetch();
    }

    static void tas(M68000& c, uint16_t op) {
        const Operand operand = readOperand<Size::Byte>(c, op);
        setLogicFlags<Size::Byte>(c, operand.value);
        const uint32_t result = operand.value | 0x80;
        if (modeOf(op) == 0) {
            setLow<Size::Byte>(c.regs_.d[regOf(op)], result);
        } else { // indivisible read-modify-write bus cycle
            c.idle(2);
            c.write8(operand.address, static_cast<uint8_t>(result));
        }
        c.prefetch();
    }

    static void scc(M68000& c, uint16_t op) {
        const Operand operand = readOperand<Size::Byte>(c, op);
        const bool met = condition(c, op >> 8);
        finish<Size::Byte>(c, op, operand, met ? 0xFF : 0, 0);
        if (met && modeOf(op) == 0) {
            c.idle(2);
        }
    }

    // --- Bits ---

    template <Bit B>
    static void bitOperation(M68000& c, uint16_t op, uint32_t number) {
        if (modeOf(op) == 0) {
            number &= 31;
            const uint32_t bit = 1U << number;
            uint32_t& dn = c.regs_.d[regOf(op)];
            setFlag(c, kZero, (dn & bit) == 0);
            dn = modifyBit<B>(dn, bit);
            c.prefetch();
            if constexpr (B == Bit::Test) {
                c.idle(2);
            } else {
                c.idle((B == Bit::Clear ? 4U : 2U) + (number >= 16 ? 2U : 0U));
            }
            return;
        }
        const uint32_t bit = 1U << (number & 7);
        const Operand operand = readOperand<Size::Byte>(c, op);
        setFlag(c, kZero, (operand.value & bit) == 0);
        c.prefetch();
        if constexpr (B == Bit::Test) {
            if (eaIn(op, kEaImmediate)) {
                c.idle(2);
            }
        } else {
            c.write8(operand.address, static_cast<uint8_t>(modifyBit<B>(operand.value, bit)));
        }
    }
    template <Bit B>
    static uint32_t modifyBit(uint32_t value, uint32_t bit) {
        switch (B) {
        case Bit::Change: return value ^ bit;
        case Bit::Clear: return value & ~bit;
        case Bit::Set: return value | bit;
        default: return value;
        }
    }
    template <Bit B>
    static void bitDynamic(M68000& c, uint16_t op) {
        bitOperation<B>(c, op, c.regs_.d[reg9Of(op)]);
    }
    template <Bit B>
    static void bitStatic(M68000& c, uint16_t op) {
        bitOperation<B>(c, op, c.fetchExtension());
    }

    // --- Shifts and rotates ---

    template <Shift K, bool Left, Size S>
    static uint32_t shift(M68000& c, uint32_t value, uint32_t count) {
        constexpr uint32_t kTop = kSign<S>;
        bool carry = K == Shift::RotateExtend && flag(c, kExtend);
        bool extend = flag(c, kExtend);
        bool overflow = false;
        for (; count != 0; --count) {
            const bool top = (value & kTop) != 0;
            carry = Left ? top : (value & 1U) != 0;
            bool fill = false; // bit shifted in
            if constexpr (K == Shift::Rotate) {
                fill = carry;
            } else if constexpr (K == Shift::RotateExtend) {
                fill = extend;
            } else if constexpr (K == Shift::Arithmetic && !Left) {
                fill = top;
            }
            if constexpr (Left) {
                value = ((value << 1) | (fill ? 1U : 0U)) & kMask<S>;
            } else {
                value = (value >> 1) | (fill ? kTop : 0U);
            }
            if constexpr (K == Shift::Arithmetic) {
                overflow = overflow || ((value & kTop) != 0) != top;
            }
            if constexpr (K != Shift::Rotate) {
                extend = carry;
            }
        }
        setNz<S>(c, value);
        setFlag(c, kCarry, carry);
        setFlag(c, kExtend, extend);
        setFlag(c, kOverflow, overflow);
        return value;
    }

    template <Shift K, bool Left, Size S>
    static void shiftRegister(M68000& c, uint16_t op) {
        const uint32_t field = reg9Of(op);
        const bool countInRegister = (op & 0x20) != 0;
        const uint32_t count = countInRegister ? c.regs_.d[field] & 63 : (field == 0 ? 8 : field);
        uint32_t& dn = c.regs_.d[regOf(op)];
        setLow<S>(dn, shift<K, Left, S>(c, dn & kMask<S>, count));
        c.prefetch();
        c.idle((S == Size::Long ? 4 : 2) + 2 * count);
    }

    template <Shift K, bool Left>
    static void shiftMemory(M68000& c, uint16_t op) {
        const Operand operand = readOperand<Size::Word>(c, op);
        const uint32_t result = shift<K, Left, Size::Word>(c, operand.value, 1);
        c.prefetch();
        c.write16(operand.address, static_cast<uint16_t>(result));
    }

    // --- Program flow ---

    static uint32_t branchTarget(const M68000& c, uint16_t op) {
        const uint32_t displacement = op & 0xFFU;
        return c.regs_.pc + (displacement == 0 ? signExtend16(c.irc_) : signExtend8(displacement));
    }

    static void bcc(M68000& c, uint16_t op) { // also BRA
        if (condition(c, op >> 8)) {
            c.idle(2);
            c.jump(branchTarget(c, op));
            return;
        }
        c.idle(4);
        if ((op & 0xFF) == 0) {
            c.fetchExtension();
        }
        c.prefetch();
    }

    static void bsr(M68000& c, uint16_t op) {
        const uint32_t target = branchTarget(c, op);
        c.idle(2);
        c.push32(c.regs_.pc + ((op & 0xFF) == 0 ? 2 : 0));
        c.faultPcOffset_ = target - c.regs_.pc;
        c.jump(target);
    }

    static void dbcc(M68000& c, uint16_t op) {
        if (condition(c, op >> 8)) {
            c.idle(4);
            c.fetchExtension();
            c.prefetch();
            return;
        }
        uint32_t& dn = c.regs_.d[regOf(op)];
        const uint32_t target = c.regs_.pc + signExtend16(c.irc_);
        c.idle(2);
        c.faultPcOffset_ = 2;
        if ((dn & 0xFFFF) != 0) {
            c.beginJump(target);
            setLow<Size::Word>(dn, dn - 1);
            c.prefetch();
            return;
        }
        c.read16(target, Space::Program); // fetched before the counter is tested
        setLow<Size::Word>(dn, dn - 1);
        c.fetchExtension();
        c.prefetch();
    }

    struct JumpTarget {
        uint32_t address;
        uint32_t returnPc;
    };

    // JMP and JSR do not refill the queue behind the extension words they use.
    static JumpTarget jumpTarget(M68000& c, uint16_t op) {
        const uint32_t pc = c.regs_.pc;
        const uint32_t mode = modeOf(op);
        const uint32_t an = c.regs_.a[regOf(op)];
        if (mode == 2) {
            return {an, pc};
        }
        if (mode == 7 && regOf(op) == 1) {
            const uint32_t high = c.fetchExtension();
            c.faultPcOffset_ = 0U - 2;
            return {(high << 16) | c.irc_, pc + 4};
        }
        if (isIndexed(op)) {
            c.idle(6);
            return {indexed(c, mode == 6 ? an : pc, c.irc_), pc + 2};
        }
        c.idle(2);
        const uint32_t base = mode == 5 ? an : regOf(op) == 2 ? pc : 0;
        return {base + signExtend16(c.irc_), pc + 2};
    }

    static void jmp(M68000& c, uint16_t op) { c.jump(jumpTarget(c, op).address); }

    static void jsr(M68000& c, uint16_t op) {
        const JumpTarget target = jumpTarget(c, op);
        c.faultPcOffset_ = target.returnPc - c.regs_.pc;
        c.beginJump(target.address);
        c.push32(target.returnPc);
        c.prefetch();
    }

    static void rts(M68000& c, uint16_t) { c.jump(c.pop32()); }

    static void rtr(M68000& c, uint16_t) {
        const ReturnFrame frame = popReturnFrame(c);
        setCcr(c, frame.status);
        c.jump(frame.pc);
    }

    static void link(M68000& c, uint16_t op) {
        const uint32_t displacement = signExtend16(c.fetchExtension());
        const uint32_t reg = regOf(op);
        // LINK A7 pushes the already decremented stack pointer (Programmer's Reference
        // Manual: "SP - 4 -> SP; An -> (SP)").
        c.push32(c.regs_.a[reg] - (reg == 7 ? 4 : 0));
        c.regs_.a[reg] = c.regs_.a[7];
        c.regs_.a[7] += displacement;
        c.prefetch();
    }

    static void unlk(M68000& c, uint16_t op) {
        const uint32_t reg = regOf(op);
        const uint32_t frame = c.regs_.a[reg];
        c.faultPcOffset_ = 2;
        const uint32_t value = c.read32(frame);
        c.regs_.a[7] = frame + 4;
        c.regs_.a[reg] = value;
        c.prefetch();
    }

    static void nop(M68000& c, uint16_t) { c.prefetch(); }

    static void trap(M68000& c, uint16_t op) {
        c.raise(kVectorTrap + (op & 15U), c.regs_.pc, 4);
    }

    static void trapv(M68000& c, uint16_t) {
        const uint32_t returnPc = c.regs_.pc;
        c.prefetch();
        if (flag(c, kOverflow)) {
            c.raise(kVectorTrapv, returnPc, 0);
        }
    }

    // --- Status register and system control ---

    // These exceptions replace the instruction, so it is not traced.
    static void abandon(M68000& c, uint32_t vector) {
        c.tracePending_ = false;
        c.raise(vector, c.instructionPc_, 4);
    }
    static void illegal(M68000& c, uint16_t) { abandon(c, kVectorIllegal); }
    static void lineA(M68000& c, uint16_t) { abandon(c, kVectorLineA); }
    static void lineF(M68000& c, uint16_t) { abandon(c, kVectorLineF); }

    template <Handler H>
    static void privileged(M68000& c, uint16_t op) {
        if (c.regs_.isSupervisor()) {
            H(c, op);
        } else {
            abandon(c, kVectorPrivilege);
        }
    }

    // The queue is refetched after SR changes, as they may switch address spaces.
    static void refetch(M68000& c) {
        c.beginJump(c.regs_.pc);
        c.prefetch();
    }

    template <Alu A, bool WholeSr>
    static void logicToStatus(M68000& c, uint16_t) {
        const uint16_t source = c.fetchExtension();
        c.idle(8);
        const uint16_t sr = c.regs_.sr;
        const auto result = static_cast<uint16_t>(A == Alu::And  ? sr & source
                                                  : A == Alu::Or ? sr | source
                                                                 : sr ^ source);
        if constexpr (WholeSr) {
            c.setSr(result);
        } else {
            setCcr(c, result);
        }
        refetch(c);
    }

    static void moveFromSr(M68000& c, uint16_t op) { // not privileged on the 68000
        const Operand operand = readOperand<Size::Word>(c, op);
        finish<Size::Word>(c, op, operand, c.regs_.sr, 0);
        if (modeOf(op) == 0) {
            c.idle(2);
        }
    }

    template <bool WholeSr>
    static void moveToStatus(M68000& c, uint16_t op) {
        const uint32_t value = readEa<Size::Word>(c, op);
        c.idle(4);
        if constexpr (WholeSr) {
            c.setSr(static_cast<uint16_t>(value));
        } else {
            setCcr(c, value);
        }
        refetch(c);
    }

    static void moveToUsp(M68000& c, uint16_t op) {
        c.regs_.inactiveSp = c.regs_.a[regOf(op)];
        c.prefetch();
    }
    static void moveFromUsp(M68000& c, uint16_t op) {
        c.regs_.a[regOf(op)] = c.regs_.inactiveSp;
        c.prefetch();
    }

    static void reset(M68000& c, uint16_t) {
        c.idle(128);
        c.prefetch();
    }

    static void stop(M68000& c, uint16_t) {
        c.setSr(c.irc_);
        c.regs_.pc += 4; // the queue is refilled by the exception that ends the wait
        c.stopped_ = true;
        c.idle(4);
    }

    static void rte(M68000& c, uint16_t) {
        const ReturnFrame frame = popReturnFrame(c);
        c.setSr(frame.status);
        c.jump(frame.pc);
    }

    struct ReturnFrame {
        uint16_t status;
        uint32_t pc;
    };
    static ReturnFrame popReturnFrame(M68000& c) {
        uint32_t& sp = c.regs_.a[7];
        const uint16_t status = c.read16(sp);
        const uint32_t pc = c.read32(sp + 2);
        sp += 6;
        return {status, pc};
    }

    // --- Decoding: runs once per opcode, to fill the table ---

    // Instantiates a handler for the usual size field: 0 byte, 1 word, 2 long.
    template <typename Make>
    static Handler bySize(uint32_t field, Make make) {
        switch (field) {
        case 0: return make.template operator()<Size::Byte>();
        case 1: return make.template operator()<Size::Word>();
        default: return make.template operator()<Size::Long>();
        }
    }

    static bool sizedEaIn(uint16_t op, uint32_t size, uint32_t allowed) {
        return eaIn(op, size == 0 ? allowed & ~kEaAn : allowed); // no byte access to An
    }

    static Handler decode(uint16_t op) {
        switch (op >> 12) {
        case 0x0: return (op & 0x100) != 0 ? decodeBitDynamic(op) : decodeImmediate(op);
        case 0x1:
        case 0x2:
        case 0x3: return decodeMove(op);
        case 0x4: return decodeMiscellaneous(op);
        case 0x5: return decodeQuick(op);
        case 0x6: return (op & 0xF00) == 0x100 ? &bsr : &bcc;
        case 0x7: return (op & 0x100) == 0 ? &moveq : &illegal;
        case 0x8:
        case 0xC: return decodeLogicMultiply(op);
        case 0x9: return decodeAddSub<Alu::Sub>(op);
        case 0xA: return &lineA;
        case 0xB: return decodeCompare(op);
        case 0xD: return decodeAddSub<Alu::Add>(op);
        case 0xE: return decodeShift(op);
        default: return &lineF;
        }
    }

    template <Alu A>
    static Handler decodeAluImmediate(uint16_t op, uint32_t size) {
        if (A != Alu::Cmp && A != Alu::Add && A != Alu::Sub && (op & 0x3F) == 0x3C) {
            return size == 0   ? &logicToStatus<A, false>
                   : size == 1 ? &privileged<&logicToStatus<A, true>>
                               : &illegal;
        }
        if (!eaIn(op, kEaDataAlterable)) {
            return &illegal;
        }
        return bySize(size, []<Size S>() -> Handler { return &aluImmediate<A, S>; });
    }

    static Handler decodeImmediate(uint16_t op) {
        const uint32_t size = (op >> 6) & 3U;
        const uint32_t operation = reg9Of(op);
        if (operation == 4) {
            switch (size) {
            case 0: return eaIn(op, kEaData & ~kEaImmediate) ? &bitStatic<Bit::Test> : &illegal;
            case 1: return eaIn(op, kEaDataAlterable) ? &bitStatic<Bit::Change> : &illegal;
            case 2: return eaIn(op, kEaDataAlterable) ? &bitStatic<Bit::Clear> : &illegal;
            default: return eaIn(op, kEaDataAlterable) ? &bitStatic<Bit::Set> : &illegal;
            }
        }
        if (size == 3) {
            return &illegal;
        }
        switch (operation) {
        case 0: return decodeAluImmediate<Alu::Or>(op, size);
        case 1: return decodeAluImmediate<Alu::And>(op, size);
        case 2: return decodeAluImmediate<Alu::Sub>(op, size);
        case 3: return decodeAluImmediate<Alu::Add>(op, size);
        case 5: return decodeAluImmediate<Alu::Eor>(op, size);
        case 6: return decodeAluImmediate<Alu::Cmp>(op, size);
        default: return &illegal;
        }
    }

    static Handler decodeBitDynamic(uint16_t op) {
        const uint32_t operation = (op >> 6) & 3U;
        if (modeOf(op) == 1) {
            switch (operation) {
            case 0: return &movep<Size::Word, false>;
            case 1: return &movep<Size::Long, false>;
            case 2: return &movep<Size::Word, true>;
            default: return &movep<Size::Long, true>;
            }
        }
        if (!eaIn(op, operation == 0 ? kEaData : kEaDataAlterable)) {
            return &illegal;
        }
        switch (operation) {
        case 0: return &bitDynamic<Bit::Test>;
        case 1: return &bitDynamic<Bit::Change>;
        case 2: return &bitDynamic<Bit::Clear>;
        default: return &bitDynamic<Bit::Set>;
        }
    }

    static Handler decodeMove(uint16_t op) {
        // MOVE has its own size encoding: 1 byte, 3 word, 2 long.
        const uint32_t size = (op >> 12) == 1 ? 0 : (op >> 12) == 3 ? 1 : 2;
        const uint32_t destMode = (op >> 6) & 7U;
        if (!sizedEaIn(op, size, kEaAll)) {
            return &illegal;
        }
        if (destMode == 1) {
            return size == 0   ? &illegal
                   : size == 1 ? &movea<Size::Word>
                               : &movea<Size::Long>;
        }
        if (((kEaDataAlterable >> eaIndex(destMode, reg9Of(op))) & 1U) == 0) {
            return &illegal;
        }
        return bySize(size, []<Size S>() -> Handler { return &move<S>; });
    }

    static Handler decodeMiscellaneous(uint16_t op) {
        const uint32_t size = (op >> 6) & 3U;
        if ((op & 0x100) != 0) {
            if (size == 2 && eaIn(op, kEaData)) {
                return &chk;
            }
            return size == 3 && eaIn(op, kEaControl) ? &lea : &illegal;
        }
        const bool dataAlterable = eaIn(op, kEaDataAlterable);
        switch ((op >> 8) & 15U) {
        case 0x0:
            return !dataAlterable ? &illegal
                   : size == 3    ? &moveFromSr
                                  : decodeUnary<Unary::Negx>(size);
        case 0x2: return dataAlterable && size != 3 ? decodeUnary<Unary::Clr>(size) : &illegal;
        case 0x4:
            if (size == 3) {
                return eaIn(op, kEaData) ? &moveToStatus<false> : &illegal;
            }
            return dataAlterable ? decodeUnary<Unary::Neg>(size) : &illegal;
        case 0x6:
            if (size == 3) {
                return eaIn(op, kEaData) ? &privileged<&moveToStatus<true>> : &illegal;
            }
            return dataAlterable ? decodeUnary<Unary::Not>(size) : &illegal;
        case 0x8:
            if (size == 0) {
                return dataAlterable ? &nbcd : &illegal;
            }
            if (size == 1) {
                return modeOf(op) == 0 ? &swap : eaIn(op, kEaControl) ? &pea : &illegal;
            }
            if (modeOf(op) == 0) {
                return size == 2 ? &ext<Size::Word> : &ext<Size::Long>;
            }
            if (!eaIn(op, kEaControlAlterable | kEaPreDec)) {
                return &illegal;
            }
            return size == 2 ? &movemToMemory<Size::Word> : &movemToMemory<Size::Long>;
        case 0xA:
            if (!dataAlterable) {
                return &illegal;
            }
            return size == 3 ? &tas : bySize(size, []<Size S>() -> Handler { return &tst<S>; });
        case 0xC:
            if (size < 2 || !eaIn(op, kEaControl | kEaPostInc)) {
                return &illegal;
            }
            return size == 2 ? &movemToRegisters<Size::Word> : &movemToRegisters<Size::Long>;
        case 0xE:
            if (size == 1) {
                return decodeControl(op);
            }
            if (size == 0 || !eaIn(op, kEaControl)) {
                return &illegal;
            }
            return size == 2 ? &jsr : &jmp;
        default: return &illegal;
        }
    }

    template <Unary U>
    static Handler decodeUnary(uint32_t size) {
        return bySize(size, []<Size S>() -> Handler { return &unary<U, S>; });
    }

    static Handler decodeControl(uint16_t op) { // $4E40-$4E7F
        switch (modeOf(op)) {
        case 0:
        case 1: return &trap;
        case 2: return &link;
        case 3: return &unlk;
        case 4: return &privileged<&moveToUsp>;
        case 5: return &privileged<&moveFromUsp>;
        case 6: break;
        default: return &illegal;
        }
        switch (regOf(op)) {
        case 0: return &privileged<&reset>;
        case 1: return &nop;
        case 2: return &privileged<&stop>;
        case 3: return &privileged<&rte>;
        case 5: return &rts;
        case 6: return &trapv;
        case 7: return &rtr;
        default: return &illegal;
        }
    }

    static Handler decodeQuick(uint16_t op) {
        const uint32_t size = (op >> 6) & 3U;
        if (size == 3) {
            return modeOf(op) == 1 ? &dbcc : eaIn(op, kEaDataAlterable) ? &scc : &illegal;
        }
        if (!sizedEaIn(op, size, kEaAlterable)) {
            return &illegal;
        }
        return (op & 0x100) == 0
                   ? bySize(size, []<Size S>() -> Handler { return &aluQuick<Alu::Add, S>; })
                   : bySize(size, []<Size S>() -> Handler { return &aluQuick<Alu::Sub, S>; });
    }

    template <Alu A>
    static Handler decodeAluToRegister(uint32_t size) {
        return bySize(size, []<Size S>() -> Handler { return &aluToRegister<A, S>; });
    }
    template <Alu A>
    static Handler decodeAluToMemory(uint32_t size) {
        return bySize(size, []<Size S>() -> Handler { return &aluToMemory<A, S>; });
    }

    template <Alu A>
    static Handler decodeAluAddress(uint16_t op) {
        if (!eaIn(op, kEaAll)) {
            return &illegal;
        }
        return (op & 0x100) == 0 ? &aluAddress<A, Size::Word> : &aluAddress<A, Size::Long>;
    }

    static Handler decodeLogicMultiply(uint16_t op) { // $8xxx and $Cxxx
        const bool isAnd = (op >> 12) == 0xC;
        const uint32_t size = (op >> 6) & 3U;
        const bool upper = (op & 0x100) != 0;
        if (size == 3) {
            if (!eaIn(op, kEaData)) {
                return &illegal;
            }
            return isAnd ? (upper ? &mul<true> : &mul<false>) : (upper ? &div<true> : &div<false>);
        }
        if (!upper) {
            return !eaIn(op, kEaData) ? &illegal
                   : isAnd            ? decodeAluToRegister<Alu::And>(size)
                                      : decodeAluToRegister<Alu::Or>(size);
        }
        if (modeOf(op) < 2) {
            const bool memory = modeOf(op) == 1;
            if (size == 0) {
                return isAnd ? (memory ? &decimalMemory<true> : &decimalRegister<true>)
                             : (memory ? &decimalMemory<false> : &decimalRegister<false>);
            }
            return isAnd && (size == 1 || memory) ? &exg : &illegal;
        }
        return !eaIn(op, kEaMemoryAlterable) ? &illegal
               : isAnd                       ? decodeAluToMemory<Alu::And>(size)
                                             : decodeAluToMemory<Alu::Or>(size);
    }

    template <Alu A>
    static Handler decodeAddSub(uint16_t op) {
        constexpr bool kIsAdd = A == Alu::Add;
        const uint32_t size = (op >> 6) & 3U;
        if (size == 3) {
            return decodeAluAddress<A>(op);
        }
        if ((op & 0x100) == 0) {
            return sizedEaIn(op, size, kEaAll) ? decodeAluToRegister<A>(size) : &illegal;
        }
        if (modeOf(op) == 0) {
            return bySize(size,
                          []<Size S>() -> Handler { return &extendedRegister<kIsAdd, S>; });
        }
        if (modeOf(op) == 1) {
            return bySize(size, []<Size S>() -> Handler { return &extendedMemory<kIsAdd, S>; });
        }
        return eaIn(op, kEaMemoryAlterable) ? decodeAluToMemory<A>(size) : &illegal;
    }

    static Handler decodeCompare(uint16_t op) { // CMP, CMPA, CMPM and EOR
        const uint32_t size = (op >> 6) & 3U;
        if (size == 3) {
            return decodeAluAddress<Alu::Cmp>(op);
        }
        if ((op & 0x100) == 0) {
            return sizedEaIn(op, size, kEaAll) ? decodeAluToRegister<Alu::Cmp>(size) : &illegal;
        }
        if (modeOf(op) == 1) {
            return bySize(size, []<Size S>() -> Handler { return &cmpm<S>; });
        }
        return eaIn(op, kEaDataAlterable) ? decodeAluToMemory<Alu::Eor>(size) : &illegal;
    }

    template <Shift K>
    static Handler decodeShiftKind(uint16_t op) {
        const bool left = (op & 0x100) != 0;
        const uint32_t size = (op >> 6) & 3U;
        if (size == 3) {
            return left ? &shiftMemory<K, true> : &shiftMemory<K, false>;
        }
        return left ? bySize(size, []<Size S>() -> Handler { return &shiftRegister<K, true, S>; })
                    : bySize(size, []<Size S>() -> Handler { return &shiftRegister<K, false, S>; });
    }

    static Handler decodeShift(uint16_t op) {
        const bool memory = ((op >> 6) & 3U) == 3;
        if (memory && ((op & 0x800) != 0 || !eaIn(op, kEaMemoryAlterable))) {
            return &illegal;
        }
        switch ((op >> (memory ? 9 : 3)) & 3U) {
        case 0: return decodeShiftKind<Shift::Arithmetic>(op);
        case 1: return decodeShiftKind<Shift::Logical>(op);
        case 2: return decodeShiftKind<Shift::RotateExtend>(op);
        default: return decodeShiftKind<Shift::Rotate>(op);
        }
    }
};

const M68000::OpcodeTable& M68000::opcodeTable() {
    // Immutable and shared by all instances; built on first use.
    static const OpcodeTable table = [] {
        OpcodeTable result{};
        for (std::size_t opcode = 0; opcode < result.size(); ++opcode) {
            result[opcode] = Ops::decode(static_cast<uint16_t>(opcode));
        }
        return result;
    }();
    return table;
}

} // namespace emu
