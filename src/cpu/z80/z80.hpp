#pragma once

#include "common/ibus.hpp"
#include "common/icpu.hpp"

#include <cstdint>
#include <functional>
#include <utility>

namespace emu {

// Zilog Z80 (NMOS version), including undocumented instructions and flags.
//
// Timing is derived from the machine cycles: 4 T-states per opcode fetch, 3 per memory
// access, 4 per I/O access, plus the internal cycles of each instruction. Wait states
// and the BUSREQ/BUSACK pins are not modelled.
class Z80 final : public ICpu {
public:
    // Flag register bits. Y and X are the undocumented bits 5 and 3.
    static constexpr uint8_t kCarry = 0x01;
    static constexpr uint8_t kSubtract = 0x02;
    static constexpr uint8_t kParity = 0x04; // also overflow
    static constexpr uint8_t kX = 0x08;
    static constexpr uint8_t kHalfCarry = 0x10;
    static constexpr uint8_t kY = 0x20;
    static constexpr uint8_t kZero = 0x40;
    static constexpr uint8_t kSign = 0x80;

    struct Registers {
        uint8_t a = 0xFF;
        uint8_t f = 0xFF;
        uint8_t b = 0;
        uint8_t c = 0;
        uint8_t d = 0;
        uint8_t e = 0;
        uint8_t h = 0;
        uint8_t l = 0;
        // Alternate set, reached with EX AF,AF' and EXX.
        uint16_t afAlt = 0;
        uint16_t bcAlt = 0;
        uint16_t deAlt = 0;
        uint16_t hlAlt = 0;

        uint16_t ix = 0;
        uint16_t iy = 0;
        uint16_t sp = 0xFFFF;
        uint16_t pc = 0;
        uint8_t i = 0;
        uint8_t r = 0;

        bool iff1 = false;
        bool iff2 = false;
        uint8_t interruptMode = 0;

        // Internal state, visible only through the undocumented flags.
        uint16_t wz = 0; // address latch, also known as MEMPTR
        uint8_t q = 0;   // F if the last instruction changed the flags, else 0

        uint16_t af() const { return pair(a, f); }
        uint16_t bc() const { return pair(b, c); }
        uint16_t de() const { return pair(d, e); }
        uint16_t hl() const { return pair(h, l); }

        bool operator==(const Registers&) const = default;

    private:
        static constexpr uint16_t pair(uint8_t high, uint8_t low) {
            return static_cast<uint16_t>((high << 8) | low);
        }
    };

    // Called when a maskable interrupt is acknowledged. Returns the byte the device puts
    // on the data bus: an opcode in IM 0, the low half of the vector address in IM 2.
    using InterruptAcknowledge = std::function<uint8_t()>;

    // The I/O bus is only accessed with read8() and write8(), and receives the full
    // 16-bit port address. Both buses must outlive the CPU.
    Z80(IBus& memory, IBus& io) : memory_(memory), io_(io) {}

    void reset() override;
    // A run of DD/FD prefixes is spread over several calls.
    uint32_t step() override;
    void setInterruptLevel(uint32_t level) override { interruptLine_ = level != 0; }
    uint32_t programCounter() const override { return regs_.pc; }

    // Signals a falling edge on the NMI pin.
    void triggerNmi() { nmiPending_ = true; }

    // Without a handler the bus floats high: $FF, which is RST $38 in IM 0.
    void setInterruptAcknowledge(InterruptAcknowledge handler) {
        acknowledge_ = std::move(handler);
    }

    const Registers& registers() const { return regs_; }
    // Replaces all registers, and ends a halted state.
    void setRegisters(const Registers& registers);

    bool isHalted() const { return halted_; } // by HALT, until an interrupt

private:
    struct Ops; // instructions, in z80_ops.cpp

    void idle(uint32_t cycles) { cycles_ += cycles; }
    uint8_t read(uint16_t address, bool isOpcode = false);
    void write(uint16_t address, uint8_t value);
    uint8_t readPort(uint16_t port);
    void writePort(uint16_t port, uint8_t value);

    uint8_t fetchOpcode(); // M1 cycle: also increments R
    uint8_t fetchByte(bool isOpcode = false);
    uint16_t fetchWord();
    void push(uint16_t value);
    uint16_t pop();
    void incrementR();

    void acceptNmi();
    void acceptInterrupt();
    void execute(uint8_t opcode); // in z80_ops.cpp

    IBus& memory_;
    IBus& io_;
    InterruptAcknowledge acknowledge_;

    Registers regs_{};
    uint32_t cycles_ = 0;

    bool interruptLine_ = false;
    bool nmiPending_ = false;
    bool halted_ = false;
    bool afterEi_ = false;        // EI takes effect one instruction late
    bool afterLoadIff_ = false;   // LD A,I or LD A,R has just copied IFF2 to P/V
    bool pcFrozen_ = false;       // while executing an instruction supplied in IM 0
    uint8_t pendingPrefix_ = 0;   // DD or FD already fetched, or 0
};

} // namespace emu
