#include "cpu/m68k/m68k.hpp"

#include <algorithm>
#include <stdexcept>

namespace emu {
namespace {

constexpr uint32_t kAddressMask = 0x00FFFFFF; // 24 address lines
constexpr uint16_t kSrMask = 0xA71F;          // implemented SR bits
constexpr uint32_t kBusCycles = 4;

} // namespace

// --- Bus ---

uint8_t M68000::read8(uint32_t address, Space space) {
    idle(kBusCycles);
    address &= kAddressMask;
    return space == Space::Program ? bus_.fetch8(address) : bus_.read8(address);
}

uint16_t M68000::read16(uint32_t address, Space space) {
    if ((address & 1) != 0) {
        throw AddressError{address, space, true};
    }
    idle(kBusCycles);
    address &= kAddressMask;
    return space == Space::Program ? bus_.fetch16(address) : bus_.read16(address);
}

void M68000::write8(uint32_t address, uint8_t value) {
    idle(kBusCycles);
    bus_.write8(address & kAddressMask, value);
}

void M68000::write16(uint32_t address, uint16_t value) {
    if ((address & 1) != 0) {
        throw AddressError{address, Space::Data, false};
    }
    idle(kBusCycles);
    bus_.write16(address & kAddressMask, value);
}

uint32_t M68000::read32(uint32_t address, Space space) {
    const uint32_t high = read16(address, space);
    return (high << 16) | read16(address + 2, space);
}

void M68000::push32(uint32_t value) {
    regs_.a[7] -= 4;
    write16(regs_.a[7], static_cast<uint16_t>(value >> 16));
    write16(regs_.a[7] + 2, static_cast<uint16_t>(value));
}

uint32_t M68000::pop32() {
    const uint32_t value = read32(regs_.a[7]);
    regs_.a[7] += 4;
    return value;
}

// --- Prefetch queue ---

uint16_t M68000::fetchExtension() {
    const uint16_t word = irc_;
    regs_.pc += 2;
    irc_ = read16(regs_.pc, Space::Program);
    return word;
}

void M68000::prefetch() {
    ir_ = fetchExtension();
}

void M68000::beginJump(uint32_t target) {
    const uint16_t word = read16(target, Space::Program);
    regs_.pc = target;
    irc_ = word;
}

void M68000::jump(uint32_t target) {
    beginJump(target);
    prefetch();
}

// --- State ---

void M68000::setSr(uint16_t value) {
    const bool wasSupervisor = regs_.isSupervisor();
    regs_.sr = value & kSrMask;
    if (regs_.isSupervisor() != wasSupervisor) {
        std::swap(regs_.a[7], regs_.inactiveSp);
    }
}

void M68000::enterSupervisor() {
    setSr(static_cast<uint16_t>((regs_.sr | kSupervisor) & ~kTrace));
}

void M68000::setRegisters(const Registers& registers) {
    if ((registers.pc & 1) != 0) {
        throw std::invalid_argument("The 68000 program counter must be even");
    }
    regs_ = registers;
    regs_.sr &= kSrMask;
    ir_ = bus_.fetch16(regs_.pc & kAddressMask);
    irc_ = bus_.fetch16((regs_.pc + 2) & kAddressMask);
    tracePending_ = false;
    stopped_ = false;
    halted_ = false;
}

void M68000::setInterruptLevel(uint32_t level) {
    level = std::min<uint32_t>(level, 7);
    if (level == 7 && interruptLevel_ != 7) {
        level7Pending_ = true;
    }
    interruptLevel_ = level;
}

void M68000::reset() {
    setSr(kSupervisor | kInterruptMask);
    level7Pending_ = false;
    tracePending_ = false;
    stopped_ = false;
    halted_ = false;
    regs_.a[7] = read32(0, Space::Program);
    const uint32_t start = read32(4, Space::Program);
    try {
        jump(start);
        regs_.pc -= 2;
    } catch (const AddressError&) {
        halted_ = true;
    }
}

// --- Execution ---

uint32_t M68000::step() {
    cycles_ = 0;
    exceptionVector_ = 0;
    if (halted_) {
        idle(kBusCycles);
        return cycles_;
    }

    const uint32_t mask = (regs_.sr & kInterruptMask) >> 8;
    const bool interrupted = level7Pending_ || interruptLevel_ > mask;
    if (stopped_ && !interrupted && !tracePending_) {
        idle(kBusCycles);
        return cycles_;
    }

    instructionPc_ = regs_.pc;
    regs_.pc += 2;
    faultPcOffset_ = 0;
    inException_ = false;
    try {
        if (tracePending_) {
            tracePending_ = false;
            stopped_ = false;
            raise(kVectorTrace, instructionPc_, 4);
        } else if (interrupted) {
            stopped_ = false;
            acceptInterrupt(level7Pending_ ? 7 : interruptLevel_);
        } else {
            executeInstruction();
        }
    } catch (const AddressError& error) {
        tracePending_ = false;
        try {
            raiseAddressError(error);
        } catch (const AddressError&) {
            halted_ = true; // double fault
        }
    }
    regs_.pc -= 2;
    return cycles_;
}

void M68000::executeInstruction() {
    opcode_ = ir_;
    tracePending_ = (regs_.sr & kTrace) != 0;
    opcodeTable()[opcode_](*this, opcode_);
}

// --- Exceptions ---

void M68000::pushShortFrame(uint16_t sr, uint32_t pc) {
    regs_.a[7] -= 6;
    write16(regs_.a[7] + 4, static_cast<uint16_t>(pc));
    write16(regs_.a[7], sr);
    write16(regs_.a[7] + 2, static_cast<uint16_t>(pc >> 16));
}

void M68000::jumpToVector(uint32_t vector) {
    exceptionVector_ = vector;
    beginJump(read32(vector * 4));
    idle(2);
    prefetch();
}

void M68000::raise(uint32_t vector, uint32_t returnPc, uint32_t idleCycles) {
    const uint16_t sr = regs_.sr;
    enterSupervisor();
    idle(idleCycles);
    faultPcOffset_ = 0;
    inException_ = true;
    pushShortFrame(sr, returnPc);
    jumpToVector(vector);
}

void M68000::acceptInterrupt(uint32_t level) {
    const uint16_t sr = regs_.sr;
    enterSupervisor();
    setSr(static_cast<uint16_t>((regs_.sr & ~kInterruptMask) | (level << 8)));
    if (level == 7) {
        level7Pending_ = false;
    }
    inException_ = true;

    idle(6);
    regs_.a[7] -= 6;
    write16(regs_.a[7] + 4, static_cast<uint16_t>(instructionPc_));
    idle(kBusCycles); // acknowledge cycle
    const uint8_t vector = acknowledge_ ? acknowledge_(level) : autovector(level);
    idle(4);
    write16(regs_.a[7], sr);
    write16(regs_.a[7] + 2, static_cast<uint16_t>(instructionPc_ >> 16));
    jumpToVector(vector);
}

void M68000::raiseAddressError(const AddressError& error) {
    const uint16_t sr = regs_.sr;
    // Function code of the access; the undefined upper bits hold the opcode.
    const auto status = static_cast<uint16_t>(
        (opcode_ & 0xFFE0) | (error.isRead ? 0x10 : 0) | (inException_ ? 0x08 : 0) |
        (regs_.isSupervisor() ? 4 : 0) | static_cast<uint32_t>(error.space));
    const uint32_t pc = regs_.pc + faultPcOffset_;
    enterSupervisor();
    inException_ = true;

    idle(12); // abandoned access (4), then internal processing
    regs_.a[7] -= 14;
    const uint32_t frame = regs_.a[7];
    write16(frame + 12, static_cast<uint16_t>(pc));
    write16(frame + 8, sr);
    write16(frame + 10, static_cast<uint16_t>(pc >> 16));
    write16(frame + 6, opcode_);
    write16(frame + 4, static_cast<uint16_t>(error.address));
    write16(frame, status);
    write16(frame + 2, static_cast<uint16_t>(error.address >> 16));
    jumpToVector(kVectorAddressError);
}

} // namespace emu
