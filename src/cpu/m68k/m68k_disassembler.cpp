#include "cpu/m68k/m68k_disassembler.hpp"

#include <array>
#include <cstdio>
#include <string_view>

namespace emu {
namespace {

// Sets of addressing modes, one bit per mode in this order:
// Dn An (An) (An)+ -(An) d(An) d(An,Xn) abs.w abs.l d(PC) d(PC,Xn) #imm
constexpr uint32_t kAll = 0xFFF;
constexpr uint32_t kAn = 0x002;
constexpr uint32_t kPostInc = 0x008;
constexpr uint32_t kPreDec = 0x010;
constexpr uint32_t kImmediate = 0x800;
constexpr uint32_t kData = kAll & ~kAn;
constexpr uint32_t kAlterable = 0x1FF;
constexpr uint32_t kDataAlterable = kAlterable & ~kAn;
constexpr uint32_t kMemoryAlterable = kDataAlterable & ~1U;
constexpr uint32_t kControl = 0x7E4;

constexpr std::array<std::string_view, 16> kConditions{"t",  "f",  "hi", "ls", "cc", "cs",
                                                       "ne", "eq", "vc", "vs", "pl", "mi",
                                                       "ge", "lt", "gt", "le"};
constexpr std::array<char, 3> kSizes{'b', 'w', 'l'};

std::string hex(uint32_t value, int digits = 1) {
    std::array<char, 12> text{};
    std::snprintf(text.data(), text.size(), "$%0*x", digits, static_cast<unsigned int>(value));
    return text.data();
}
std::string signedHex(int32_t value) {
    return value < 0 ? "-" + hex(static_cast<uint32_t>(-value)) : hex(static_cast<uint32_t>(value));
}
std::string dataRegister(uint32_t number) { return "d" + std::to_string(number & 7); }
std::string addressRegister(uint32_t number) { return "a" + std::to_string(number & 7); }

class Decoder {
public:
    Decoder(uint32_t address, const std::function<uint16_t(uint32_t)>& readWord)
        : address_(address), next_(address), readWord_(readWord), op_(fetch()) {}

    Disassembly decode() {
        std::string text = instruction();
        if (text.empty()) {
            return {"dc.w    " + hex(op_, 4), 2};
        }
        return {text, next_ - address_};
    }

private:
    uint16_t fetch() {
        const uint16_t word = readWord_(next_);
        next_ += 2;
        return word;
    }
    uint32_t fetchLong() {
        const uint32_t high = fetch();
        return (high << 16) | fetch();
    }

    uint32_t mode() const { return (op_ >> 3) & 7U; }
    uint32_t reg() const { return op_ & 7U; }
    uint32_t reg9() const { return (op_ >> 9) & 7U; }
    uint32_t size() const { return (op_ >> 6) & 3U; } // 0 byte, 1 word, 2 long, 3 other
    bool bit8() const { return (op_ & 0x100) != 0; }

    static bool accepts(uint32_t mode, uint32_t reg, uint32_t allowed) {
        const uint32_t index = mode < 7 ? mode : 7 + reg;
        return ((allowed >> index) & 1U) != 0;
    }
    bool accepts(uint32_t allowed) const { return accepts(mode(), reg(), allowed); }
    // An cannot be accessed as a byte.
    bool acceptsSized(uint32_t allowed) const {
        return accepts(size() == 0 ? allowed & ~kAn : allowed);
    }

    static std::string line(std::string mnemonic, const std::string& operands = {}) {
        if (operands.empty()) {
            return mnemonic;
        }
        mnemonic.resize(mnemonic.size() < 8 ? 8 : mnemonic.size() + 1, ' ');
        return mnemonic + operands;
    }
    static std::string sized(std::string_view mnemonic, uint32_t size) {
        return std::string(mnemonic) + '.' + kSizes[size];
    }

    std::string immediate(uint32_t size) {
        if (size == 2) {
            return "#" + hex(fetchLong());
        }
        const uint16_t word = fetch();
        return "#" + hex(size == 0 ? word & 0xFFU : word);
    }

    std::string indexed(const std::string& base, uint32_t origin, bool pcRelative) {
        const uint16_t extension = fetch();
        const auto displacement = static_cast<int8_t>(extension);
        const uint32_t number = extension >> 12;
        const std::string index = (number >= 8 ? addressRegister(number) : dataRegister(number)) +
                                  ((extension & 0x800) != 0 ? ".l" : ".w");
        const std::string offset =
            pcRelative ? hex(origin + static_cast<uint32_t>(int32_t{displacement}))
                       : signedHex(displacement);
        return offset + "(" + base + "," + index + ")";
    }

    // PC-relative operands show the resulting address instead of the displacement.
    std::string operand(uint32_t mode, uint32_t reg, uint32_t size) {
        const std::string an = addressRegister(reg);
        switch (mode) {
        case 0: return dataRegister(reg);
        case 1: return an;
        case 2: return "(" + an + ")";
        case 3: return "(" + an + ")+";
        case 4: return "-(" + an + ")";
        case 5: return signedHex(static_cast<int16_t>(fetch())) + "(" + an + ")";
        case 6: return indexed(an, 0, false);
        default: break;
        }
        const uint32_t origin = next_;
        switch (reg) {
        case 0: return hex(extend(fetch()) & 0xFFFFFF) + ".w";
        case 1: return hex(fetchLong());
        case 2: return hex(origin + extend(fetch())) + "(pc)";
        case 3: return indexed("pc", origin, true);
        default: return immediate(size);
        }
    }
    std::string operand(uint32_t size) { return operand(mode(), reg(), size); }

    static uint32_t extend(uint16_t value) {
        return static_cast<uint32_t>(int32_t{static_cast<int16_t>(value)});
    }

    // An empty result means that the opcode is illegal.
    std::string instruction() {
        switch (op_ >> 12) {
        case 0x0: return bit8() ? bitDynamic() : immediateGroup();
        case 0x1: return move(0);
        case 0x2: return move(2);
        case 0x3: return move(1);
        case 0x4: return miscellaneous();
        case 0x5: return quick();
        case 0x6: return branch();
        case 0x7:
            return bit8() ? ""
                          : line("moveq", "#" + signedHex(static_cast<int8_t>(op_)) + "," +
                                              dataRegister(reg9()));
        case 0x8: return logic("or", "divu.w", "divs.w", "sbcd");
        case 0x9: return addSubtract("sub");
        case 0xB: return compare();
        case 0xC: return logic("and", "mulu.w", "muls.w", "abcd");
        case 0xD: return addSubtract("add");
        case 0xE: return shift();
        default: return ""; // lines A and F
        }
    }

    std::string bitDynamic() {
        static constexpr std::array<std::string_view, 4> kNames{"btst", "bchg", "bclr", "bset"};
        const std::string dn = dataRegister(reg9());
        if (mode() == 1) {
            const std::string memory = operand(5, reg(), 1);
            const std::string name = (size() & 1) != 0 ? "movep.l" : "movep.w";
            return line(name, size() < 2 ? memory + "," + dn : dn + "," + memory);
        }
        if (!accepts(size() == 0 ? kData : kDataAlterable)) {
            return "";
        }
        return line(std::string(kNames[size()]), dn + "," + operand(0));
    }

    std::string immediateGroup() {
        static constexpr std::array<std::string_view, 8> kNames{"ori",  "andi", "subi", "addi",
                                                                "",     "eori", "cmpi", ""};
        static constexpr std::array<std::string_view, 4> kBits{"btst", "bchg", "bclr", "bset"};
        const uint32_t operation = reg9();
        if (operation == 4) {
            if (!accepts(size() == 0 ? kData & ~kImmediate : kDataAlterable)) {
                return "";
            }
            const std::string number = immediate(0);
            return line(std::string(kBits[size()]), number + "," + operand(0));
        }
        if (operation == 7 || size() == 3) {
            return "";
        }
        const bool isLogic = operation == 0 || operation == 1 || operation == 5;
        if (isLogic && (op_ & 0x3F) == 0x3C && size() != 2) {
            return line(std::string(kNames[operation]),
                        immediate(size()) + (size() == 0 ? ",ccr" : ",sr"));
        }
        if (!accepts(kDataAlterable)) {
            return "";
        }
        const std::string source = immediate(size());
        return line(sized(kNames[operation], size()), source + "," + operand(size()));
    }

    std::string move(uint32_t size) {
        const uint32_t destMode = (op_ >> 6) & 7U;
        const uint32_t allowed = size == 0 ? kDataAlterable : kAlterable;
        if (!accepts(size == 0 ? kData : kAll) || !accepts(destMode, reg9(), allowed)) {
            return "";
        }
        const std::string source = operand(size);
        return line(sized(destMode == 1 ? "movea" : "move", size),
                    source + "," + operand(destMode, reg9(), size));
    }

    std::string miscellaneous() {
        if (bit8()) {
            if (size() == 2 && accepts(kData)) {
                const std::string bound = operand(1);
                return line("chk.w", bound + "," + dataRegister(reg9()));
            }
            if (size() == 3 && accepts(kControl)) {
                const std::string source = operand(2);
                return line("lea", source + "," + addressRegister(reg9()));
            }
            return "";
        }
        const uint32_t group = (op_ >> 9) & 7U;
        if (group < 4) {
            static constexpr std::array<std::string_view, 4> kNames{"negx", "clr", "neg", "not"};
            if (size() != 3) {
                return accepts(kDataAlterable)
                           ? line(sized(kNames[group], size()), operand(size()))
                           : "";
            }
            if (group == 0) {
                return accepts(kDataAlterable) ? line("move.w", "sr," + operand(1)) : "";
            }
            if (group == 1 || !accepts(kData)) {
                return "";
            }
            return line("move.w", operand(1) + (group == 2 ? ",ccr" : ",sr"));
        }
        switch (group) {
        case 4: return extendOrSave();
        case 5:
            if (!accepts(kDataAlterable)) {
                return "";
            }
            return size() == 3 ? line("tas", operand(0)) : line(sized("tst", size()), operand(size()));
        case 6: {
            if (size() < 2 || !accepts(kControl | kPostInc)) {
                return "";
            }
            const uint16_t mask = fetch();
            return line(sized("movem", size() - 1), operand(1) + "," + registerList(mask));
        }
        default: return control();
        }
    }

    std::string extendOrSave() { // $48xx
        if (size() == 0) {
            return accepts(kDataAlterable) ? line("nbcd", operand(0)) : "";
        }
        if (size() == 1) {
            return mode() == 0        ? line("swap", dataRegister(reg()))
                   : accepts(kControl) ? line("pea", operand(2))
                                       : "";
        }
        if (mode() == 0) {
            return line(sized("ext", size() - 1), dataRegister(reg()));
        }
        if (!accepts((kControl & kAlterable) | kPreDec)) {
            return "";
        }
        uint32_t mask = fetch();
        if (mode() == 4) { // stored in reverse order
            uint32_t reversed = 0;
            for (uint32_t i = 0; i < 16; ++i) {
                reversed |= ((mask >> i) & 1U) << (15 - i);
            }
            mask = reversed;
        }
        return line(sized("movem", size() - 1), registerList(mask) + "," + operand(1));
    }

    // For example d0-d3/a0/a6.
    static std::string registerList(uint32_t mask) {
        std::string text;
        for (uint32_t bank = 0; bank < 2; ++bank) {
            const uint32_t bits = (mask >> (bank * 8)) & 0xFF;
            for (uint32_t first = 0; first < 8; ++first) {
                if (((bits >> first) & 1U) == 0) {
                    continue;
                }
                uint32_t last = first;
                while (last < 7 && ((bits >> (last + 1)) & 1U) != 0) {
                    ++last;
                }
                const auto name = [bank](uint32_t number) {
                    return bank == 0 ? dataRegister(number) : addressRegister(number);
                };
                text += (text.empty() ? "" : "/") + name(first);
                if (last != first) {
                    text += "-" + name(last);
                }
                first = last;
            }
        }
        return text.empty() ? "#0" : text;
    }

    std::string control() { // $4Exx
        if (size() >= 2) {
            return accepts(kControl) ? line(size() == 2 ? "jsr" : "jmp", operand(2)) : "";
        }
        if (size() == 0) {
            return "";
        }
        const std::string an = addressRegister(reg());
        switch (mode()) {
        case 0:
        case 1: return line("trap", "#" + std::to_string(op_ & 15));
        case 2: return line("link", an + ",#" + signedHex(static_cast<int16_t>(fetch())));
        case 3: return line("unlk", an);
        case 4: return line("move.l", an + ",usp");
        case 5: return line("move.l", "usp," + an);
        case 6: break;
        default: return "";
        }
        switch (reg()) {
        case 0: return "reset";
        case 1: return "nop";
        case 2: return line("stop", immediate(1));
        case 3: return "rte";
        case 5: return "rts";
        case 6: return "trapv";
        case 7: return "rtr";
        default: return "";
        }
    }

    std::string quick() {
        const std::string condition(kConditions[(op_ >> 8) & 15]);
        if (size() == 3) {
            if (mode() == 1) {
                const uint32_t origin = next_;
                const uint32_t target = origin + extend(fetch());
                const std::string name = condition == "f" ? "dbra" : "db" + condition;
                return line(name, dataRegister(reg()) + "," + hex(target, 6));
            }
            return accepts(kDataAlterable) ? line("s" + condition, operand(0)) : "";
        }
        if (!acceptsSized(kAlterable)) {
            return "";
        }
        const std::string value = "#" + std::to_string(reg9() == 0 ? 8 : reg9());
        return line(sized(bit8() ? "subq" : "addq", size()), value + "," + operand(size()));
    }

    std::string branch() {
        const uint32_t code = (op_ >> 8) & 15;
        const uint32_t origin = next_;
        const auto shortDisplacement = static_cast<int8_t>(op_);
        const bool isShort = shortDisplacement != 0;
        const uint32_t target =
            origin + (isShort ? static_cast<uint32_t>(int32_t{shortDisplacement}) : extend(fetch()));
        const std::string name = code == 0   ? "bra"
                                 : code == 1 ? "bsr"
                                             : "b" + std::string(kConditions[code]);
        return line(name + (isShort ? ".s" : ".w"), hex(target, 6));
    }

    std::string registerOrPreDecrement() const { // Dy,Dx or -(Ay),-(Ax)
        return mode() == 0
                   ? dataRegister(reg()) + "," + dataRegister(reg9())
                   : "-(" + addressRegister(reg()) + "),-(" + addressRegister(reg9()) + ")";
    }

    // Shared by OR, AND, ADD, SUB, CMP and EOR once the operands are known to be valid.
    std::string twoOperand(std::string_view name) {
        const std::string dn = dataRegister(reg9());
        const std::string ea = operand(size());
        return line(sized(name, size()), bit8() ? dn + "," + ea : ea + "," + dn);
    }

    std::string logic(std::string_view name, std::string_view unsignedName,
                      std::string_view signedName, std::string_view decimalName) {
        if (size() == 3) {
            if (!accepts(kData)) {
                return "";
            }
            return line(std::string(bit8() ? signedName : unsignedName),
                        operand(1) + "," + dataRegister(reg9()));
        }
        if (bit8() && mode() < 2) {
            if (size() == 0) {
                return line(std::string(decimalName), registerOrPreDecrement());
            }
            if ((op_ >> 12) != 0xC || (size() == 2 && mode() == 0)) {
                return "";
            }
            const bool addressPair = size() == 1 && mode() == 1;
            return line("exg", (addressPair ? addressRegister(reg9()) : dataRegister(reg9())) + "," +
                                   (mode() == 1 ? addressRegister(reg()) : dataRegister(reg())));
        }
        return accepts(bit8() ? kMemoryAlterable : kData) ? twoOperand(name) : "";
    }

    std::string addressOperation(std::string_view name) { // ADDA, SUBA, CMPA
        if (!accepts(kAll)) {
            return "";
        }
        const uint32_t width = bit8() ? 2 : 1;
        const std::string source = operand(width);
        return line(sized(name, width), source + "," + addressRegister(reg9()));
    }

    std::string addSubtract(const std::string& name) {
        if (size() == 3) {
            return addressOperation(name + "a");
        }
        if (bit8() && mode() < 2) {
            return line(sized(name + "x", size()), registerOrPreDecrement());
        }
        return acceptsSized(bit8() ? kMemoryAlterable : kAll) ? twoOperand(name) : "";
    }

    std::string compare() {
        if (size() == 3) {
            return addressOperation("cmpa");
        }
        if (!bit8()) {
            return acceptsSized(kAll) ? twoOperand("cmp") : "";
        }
        if (mode() == 1) {
            return line(sized("cmpm", size()),
                        "(" + addressRegister(reg()) + ")+,(" + addressRegister(reg9()) + ")+");
        }
        return accepts(kDataAlterable) ? twoOperand("eor") : "";
    }

    std::string shift() {
        static constexpr std::array<std::string_view, 4> kNames{"as", "ls", "rox", "ro"};
        const bool memory = size() == 3;
        const std::string name =
            std::string(kNames[(op_ >> (memory ? 9 : 3)) & 3]) + (bit8() ? 'l' : 'r');
        if (memory) {
            return (op_ & 0x800) == 0 && accepts(kMemoryAlterable) ? line(name + ".w", operand(1))
                                                                   : "";
        }
        const std::string count = (op_ & 0x20) != 0
                                      ? dataRegister(reg9())
                                      : "#" + std::to_string(reg9() == 0 ? 8 : reg9());
        return line(sized(name, size()), count + "," + dataRegister(reg()));
    }

    uint32_t address_;
    uint32_t next_;
    const std::function<uint16_t(uint32_t)>& readWord_;
    uint16_t op_;
};

} // namespace

Disassembly disassembleM68k(uint32_t address,
                            const std::function<uint16_t(uint32_t address)>& readWord) {
    return Decoder(address, readWord).decode();
}

} // namespace emu
