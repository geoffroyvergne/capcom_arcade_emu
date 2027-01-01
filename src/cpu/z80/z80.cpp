#include "cpu/z80/z80.hpp"

namespace emu {

// --- Machine cycles ---

uint8_t Z80::read(uint16_t address, bool isOpcode) {
    idle(3);
    return isOpcode ? memory_.fetch8(address) : memory_.read8(address);
}

void Z80::write(uint16_t address, uint8_t value) {
    idle(3);
    memory_.write8(address, value);
}

uint8_t Z80::readPort(uint16_t port) {
    idle(4);
    return io_.read8(port);
}

void Z80::writePort(uint16_t port, uint8_t value) {
    idle(4);
    io_.write8(port, value);
}

void Z80::incrementR() {
    // Bit 7 only changes through LD R,A.
    regs_.r = static_cast<uint8_t>((regs_.r & 0x80) | ((regs_.r + 1) & 0x7F));
}

uint8_t Z80::fetchByte(bool isOpcode) {
    const uint8_t value = read(regs_.pc, isOpcode);
    if (!pcFrozen_) {
        ++regs_.pc;
    }
    return value;
}

uint8_t Z80::fetchOpcode() {
    idle(1);
    incrementR();
    return fetchByte(true);
}

uint16_t Z80::fetchWord() {
    const uint8_t low = fetchByte();
    return static_cast<uint16_t>((fetchByte() << 8) | low);
}

void Z80::push(uint16_t value) {
    write(--regs_.sp, static_cast<uint8_t>(value >> 8));
    write(--regs_.sp, static_cast<uint8_t>(value));
}

uint16_t Z80::pop() {
    const uint8_t low = read(regs_.sp++);
    return static_cast<uint16_t>((read(regs_.sp++) << 8) | low);
}

// --- State ---

void Z80::reset() {
    // The other registers keep their value.
    regs_.a = 0xFF;
    regs_.f = 0xFF;
    regs_.sp = 0xFFFF;
    regs_.pc = 0;
    regs_.i = 0;
    regs_.r = 0;
    regs_.iff1 = false;
    regs_.iff2 = false;
    regs_.interruptMode = 0;
    regs_.wz = 0;
    regs_.q = 0;
    nmiPending_ = false;
    halted_ = false;
    afterEi_ = false;
    afterLoadIff_ = false;
    pendingPrefix_ = 0;
}

void Z80::setRegisters(const Registers& registers) {
    regs_ = registers;
    halted_ = false;
    afterEi_ = false;
    afterLoadIff_ = false;
    pendingPrefix_ = 0;
}

// --- Execution ---

uint32_t Z80::step() {
    cycles_ = 0;

    // Interrupts are not sampled between a prefix and its instruction.
    if (pendingPrefix_ == 0) {
        if (nmiPending_) {
            acceptNmi();
            return cycles_;
        }
        if (interruptLine_ && regs_.iff1 && !afterEi_) {
            acceptInterrupt();
            return cycles_;
        }
    }
    afterEi_ = false;
    afterLoadIff_ = false;

    if (halted_) { // executes NOPs without advancing, to keep refreshing memory
        incrementR();
        idle(4);
        regs_.q = 0;
        return cycles_;
    }

    uint8_t opcode = pendingPrefix_;
    pendingPrefix_ = 0;
    if (opcode == 0) {
        opcode = fetchOpcode();
    }
    execute(opcode);
    return cycles_;
}

// --- Interrupts ---

void Z80::acceptNmi() {
    nmiPending_ = false;
    halted_ = false;
    afterEi_ = false;
    afterLoadIff_ = false;
    regs_.iff1 = false; // IFF2 keeps the previous state, for RETN
    regs_.q = 0;
    incrementR();
    idle(5);
    push(regs_.pc);
    regs_.pc = 0x0066;
    regs_.wz = regs_.pc;
}

void Z80::acceptInterrupt() {
    if (afterLoadIff_) {
        // NMOS bug: IFF2 is already cleared when LD A,I / LD A,R copies it to P/V.
        regs_.f = static_cast<uint8_t>(regs_.f & ~kParity);
        afterLoadIff_ = false;
    }
    halted_ = false;
    regs_.iff1 = false;
    regs_.iff2 = false;
    regs_.q = 0;
    incrementR();
    idle(6); // opcode fetch with two wait states
    const uint8_t data = acknowledge_ ? acknowledge_() : uint8_t{0xFF};

    switch (regs_.interruptMode) {
    case 0:
        // Any operand bytes are read from memory, without advancing PC.
        pcFrozen_ = true;
        execute(data);
        pcFrozen_ = false;
        break;
    case 1:
        idle(1);
        push(regs_.pc);
        regs_.pc = 0x0038;
        regs_.wz = regs_.pc;
        break;
    default: {
        idle(1);
        push(regs_.pc);
        const auto vector = static_cast<uint16_t>((regs_.i << 8) | data);
        const uint8_t low = read(vector);
        const uint8_t high = read(static_cast<uint16_t>(vector + 1));
        regs_.pc = static_cast<uint16_t>((high << 8) | low);
        regs_.wz = regs_.pc;
        break;
    }
    }
}

} // namespace emu
