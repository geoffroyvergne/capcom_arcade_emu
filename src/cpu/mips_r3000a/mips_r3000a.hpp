#pragma once

#include "common/ibus.hpp"
#include "common/icpu.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace emu {

// MIPS R3000A as found in the PlayStation and its arcade boards: little-endian, no MMU, no
// FPU, and a 4 KB instruction cache.
//
// The bus receives physical addresses: the three views of memory at $00000000 (cached),
// $80000000 (cached) and $A0000000 (uncached) are merged. The cache control register at
// $FFFE0130 is inside the CPU. The 1 KB scratchpad is left to the bus.
//
// Timing: an instruction takes 1 cycle, plus the wait states that the bus reports with
// addWaitStates(), plus the time spent waiting for a multiplication, a division or
// coprocessor 2. Not emulated: hardware breakpoints (their registers only hold values).
class R3000A final : public ICpu {
public:
    // Bits of the status register (SR).
    static constexpr uint32_t kInterruptEnable = 1U << 0;
    static constexpr uint32_t kUserMode = 1U << 1;
    static constexpr uint32_t kInterruptMask = 0xFFU << 8;
    static constexpr uint32_t kIsolateCache = 1U << 16;
    static constexpr uint32_t kBootVectors = 1U << 22;
    static constexpr uint32_t kCoprocessorUsable = 1U << 28; // shifted by the number

    // Bits of the cause register.
    static constexpr uint32_t kSoftwareInterrupts = 3U << 8;
    static constexpr uint32_t kHardwareInterrupt = 1U << 10; // INT0 pin
    static constexpr uint32_t kBranchTaken = 1U << 30;
    static constexpr uint32_t kInDelaySlot = 1U << 31;

    // Bits of the cache control register.
    static constexpr uint32_t kCacheTagTest = 1U << 2;
    static constexpr uint32_t kCacheFourWords = 1U << 8; // refill size; else 2 words
    static constexpr uint32_t kCacheEnable = 1U << 11;

    enum class Exception : uint32_t {
        Interrupt = 0,
        AddressErrorLoad = 4, // or instruction fetch
        AddressErrorStore = 5,
        BusErrorFetch = 6,
        BusErrorData = 7,
        Syscall = 8,
        Breakpoint = 9,
        ReservedInstruction = 10,
        CoprocessorUnusable = 11,
        Overflow = 12,
    };

    // A jump or branch that was just executed: the instruction at `pc` is in its delay slot.
    struct Branch {
        bool isPending = false;
        bool isTaken = false;
        uint32_t target = 0;

        bool operator==(const Branch&) const = default;
    };

    // A load whose value only arrives after the instruction at `pc`.
    struct Load {
        uint32_t number = 0; // 0: none
        uint32_t value = 0;

        bool operator==(const Load&) const = default;
    };

    struct Registers {
        std::array<uint32_t, 32> gpr{}; // gpr[0] is always 0
        uint32_t hi = 0;
        uint32_t lo = 0;
        uint32_t pc = 0; // of the next instruction
        Branch branch;
        Load load;

        // Coprocessor 0
        uint32_t status = 0;
        uint32_t cause = 0;
        uint32_t epc = 0;
        uint32_t badAddress = 0;
        uint32_t targetAddress = 0; // of the branch, for exceptions in its delay slot
        uint32_t breakPc = 0;
        uint32_t breakPcMask = 0;
        uint32_t breakData = 0;
        uint32_t breakDataMask = 0;
        uint32_t debugControl = 0;

        bool operator==(const Registers&) const = default;
    };

    // Interface of coprocessor 2, which is the GTE in the PlayStation.
    class Coprocessor2 {
    public:
        virtual ~Coprocessor2() = default;

        virtual uint32_t readData(uint32_t number) = 0;
        virtual void writeData(uint32_t number, uint32_t value) = 0;
        virtual uint32_t readControl(uint32_t number) = 0;
        virtual void writeControl(uint32_t number, uint32_t value) = 0;
        // Starts a command (25 bits). Returns how many cycles it runs in parallel with the
        // CPU, which waits for the end if it accesses the coprocessor again.
        virtual uint32_t execute(uint32_t command) = 0;

    protected:
        Coprocessor2() = default;
        Coprocessor2(const Coprocessor2&) = default;
        Coprocessor2& operator=(const Coprocessor2&) = default;
    };

    // The bus, and the coprocessor if there is one, must outlive the CPU.
    explicit R3000A(IBus& bus, Coprocessor2* coprocessor2 = nullptr)
        : bus_(bus), coprocessor2_(coprocessor2) {
        reset();
    }

    void reset() override; // keeps the general registers
    uint32_t step() override;
    void setInterruptLevel(uint32_t level) override;
    uint32_t programCounter() const override { return regs_.pc; }

    // To be called by the bus during an access.
    void addWaitStates(uint32_t cycles) { cycles_ += cycles; }
    void signalBusError() { hasBusError_ = true; }

    const Registers& registers() const { return regs_; }
    // The interrupt pin keeps its level.
    void setRegisters(const Registers& registers);

    uint32_t cacheControl() const { return cacheControl_; }

private:
    struct Ops; // instructions, in mips_r3000a_ops.cpp

    static constexpr std::size_t kCacheLines = 256;
    static constexpr uint32_t kWordsPerLine = 4;

    struct CacheLine {
        uint32_t tag = 0;   // physical address bits 12-31
        uint32_t valid = 0; // 1 bit per word
        std::array<uint32_t, kWordsPerLine> words{};
    };

    // These return false after a bus error.
    bool fetch(uint32_t address, uint32_t& opcode);
    bool refill(CacheLine& line, uint32_t physical);

    // `size` is 1, 2 or 4 bytes; addresses are aligned. Check hasBusError_ afterwards.
    uint32_t load(uint32_t address, uint32_t size);
    void store(uint32_t address, uint32_t size, uint32_t value);
    uint32_t loadFromCache(uint32_t address) const;
    void storeToCache(uint32_t address, uint32_t mask, uint32_t value);

    CacheLine& lineAt(uint32_t address) { return cache_[(address >> 4) % kCacheLines]; }
    const CacheLine& lineAt(uint32_t address) const {
        return cache_[(address >> 4) % kCacheLines];
    }
    bool isInterruptRequested() const {
        return (regs_.status & kInterruptEnable) != 0 &&
               (regs_.status & regs_.cause & kInterruptMask) != 0;
    }

    IBus& bus_;
    Coprocessor2* coprocessor2_;

    Registers regs_{};
    uint32_t cacheControl_ = 0;
    std::array<CacheLine, kCacheLines> cache_{};

    bool hasInterrupt_ = false; // level of the pin
    bool hasBusError_ = false;  // during the current access
    uint32_t cycles_ = 0;       // of the current step
    // Cycles until these units finish, from the start of the current step.
    uint32_t multiplierBusy_ = 0;
    uint32_t coprocessor2Busy_ = 0;
};

} // namespace emu
