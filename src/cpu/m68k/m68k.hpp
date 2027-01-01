#pragma once

#include "common/ibus.hpp"
#include "common/icpu.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <utility>

namespace emu {

// Motorola 68000.
//
// Timing is derived from the bus: every access takes 4 cycles and each instruction
// adds its internal cycles, with the two-word prefetch queue modelled as in the real
// chip. Accesses therefore happen in hardware order, and cycle counts are exact for
// zero-wait-state memory. Undefined flags and address error frames follow the real
// microcode, as reproduced by the SingleStepTests vectors.
//
// Not modelled, because IBus has no signal for them: bus errors (BERR), wait states
// and the RESET output pin (the RESET instruction only takes its time).
class M68000 final : public ICpu {
public:
    // Status register bits.
    static constexpr uint16_t kCarry = 1U << 0;
    static constexpr uint16_t kOverflow = 1U << 1;
    static constexpr uint16_t kZero = 1U << 2;
    static constexpr uint16_t kNegative = 1U << 3;
    static constexpr uint16_t kExtend = 1U << 4;
    static constexpr uint16_t kInterruptMask = 7U << 8;
    static constexpr uint16_t kSupervisor = 1U << 13;
    static constexpr uint16_t kTrace = 1U << 15;

    struct Registers {
        std::array<uint32_t, 8> d{};
        std::array<uint32_t, 8> a{}; // a[7] is the active stack pointer
        uint32_t inactiveSp = 0;     // USP in supervisor mode, SSP in user mode
        uint32_t pc = 0;             // address of the next instruction
        uint16_t sr = kSupervisor | kInterruptMask;

        bool isSupervisor() const { return (sr & kSupervisor) != 0; }
        uint32_t usp() const { return isSupervisor() ? inactiveSp : a[7]; }
        uint32_t ssp() const { return isSupervisor() ? a[7] : inactiveSp; }

        bool operator==(const Registers&) const = default;
    };

    // Called when an interrupt of the given level (1-7) is acknowledged. Returns the
    // vector number; boards usually release the interrupt line here.
    using InterruptAcknowledge = std::function<uint8_t(uint32_t level)>;

    static constexpr uint8_t autovector(uint32_t level) {
        return static_cast<uint8_t>(24 + level);
    }

    // The bus must outlive the CPU. The CPU is halted until reset() is called.
    explicit M68000(IBus& bus) : bus_(bus) {}

    void reset() override;
    uint32_t step() override;
    void setInterruptLevel(uint32_t level) override;
    uint32_t programCounter() const override { return regs_.pc; }

    // Without a handler, interrupts are autovectored.
    void setInterruptAcknowledge(InterruptAcknowledge handler) {
        acknowledge_ = std::move(handler);
    }

    const Registers& registers() const { return regs_; }

    // Replaces all registers and refills the prefetch queue from the bus. Also ends a
    // stopped or halted state. Throws std::invalid_argument if pc is odd.
    void setRegisters(const Registers& registers);

    // Vector number of the exception or interrupt entered by the last step(), or 0.
    uint32_t exceptionVector() const { return exceptionVector_; }

    bool isStopped() const { return stopped_; } // by STOP, until an interrupt
    bool isHalted() const { return halted_; }   // by a double fault, until reset()

private:
    struct Ops; // instruction handlers, in m68k_ops.cpp
    using Handler = void (*)(M68000&, uint16_t opcode);
    using OpcodeTable = std::array<Handler, 65536>;
    static const OpcodeTable& opcodeTable();

    enum class Space : uint8_t { Data = 1, Program = 2 };

    // Thrown by an access to an odd address to abandon the current instruction.
    struct AddressError {
        uint32_t address;
        Space space;
        bool isRead;
    };

    // Vector numbers.
    static constexpr uint32_t kVectorAddressError = 3;
    static constexpr uint32_t kVectorIllegal = 4;
    static constexpr uint32_t kVectorZeroDivide = 5;
    static constexpr uint32_t kVectorChk = 6;
    static constexpr uint32_t kVectorTrapv = 7;
    static constexpr uint32_t kVectorPrivilege = 8;
    static constexpr uint32_t kVectorTrace = 9;
    static constexpr uint32_t kVectorLineA = 10;
    static constexpr uint32_t kVectorLineF = 11;
    static constexpr uint32_t kVectorTrap = 32;

    void idle(uint32_t cycles) { cycles_ += cycles; }
    uint8_t read8(uint32_t address, Space space = Space::Data);
    uint16_t read16(uint32_t address, Space space = Space::Data);
    void write8(uint32_t address, uint8_t value);
    void write16(uint32_t address, uint16_t value);
    uint32_t read32(uint32_t address, Space space = Space::Data);
    void push32(uint32_t value);
    uint32_t pop32();

    // While an instruction runs, regs_.pc is the address of the word in irc_.
    uint16_t fetchExtension();        // consumes irc_ and refills it
    void prefetch();                  // moves irc_ to ir_ and refills it
    void beginJump(uint32_t target);  // first fetch at target; prefetch() completes it
    void jump(uint32_t target);

    void setSr(uint16_t value);
    void enterSupervisor(); // also clears the trace bit

    void executeInstruction();
    void acceptInterrupt(uint32_t level);
    void pushShortFrame(uint16_t sr, uint32_t pc);
    void jumpToVector(uint32_t vector);
    void raise(uint32_t vector, uint32_t returnPc, uint32_t idleCycles);
    void raiseAddressError(const AddressError& error);

    IBus& bus_;
    InterruptAcknowledge acknowledge_;

    Registers regs_{};
    uint16_t ir_ = 0;     // next opcode
    uint16_t irc_ = 0;    // word after ir_
    uint16_t opcode_ = 0; // instruction being executed
    uint32_t instructionPc_ = 0;
    // Added to regs_.pc in an address error frame. The stacked PC depends on how far the
    // microcode has advanced its internal counter when the faulty access starts.
    uint32_t faultPcOffset_ = 0;
    uint32_t cycles_ = 0;
    uint32_t exceptionVector_ = 0;

    uint32_t interruptLevel_ = 0;
    bool level7Pending_ = false; // level 7 is edge-triggered and cannot be masked
    bool tracePending_ = false;
    bool inException_ = false;
    bool stopped_ = false;
    bool halted_ = true;
};

} // namespace emu
