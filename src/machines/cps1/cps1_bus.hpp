#pragma once

#include "common/ibus.hpp"
#include "common/input_state.hpp"
#include "machines/cps1/cps1_game.hpp"
#include "machines/cps1/cps1_tracer.hpp"
#include "machines/cps1/cps1_video_registers.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace emu::cps1 {

// Address space of the 68000 on a CPS-1 board:
//   $000000-$3FFFFF  program ROM
//   $800000-$800007  joysticks and buttons 1-3
//   $800018-$80001F  coins, start, service; DIP switches A, B, C
//   $800030-$800037  coin counters and lockouts
//   $800040-$80005F  rotary controls, on boards that have them
//   $800100-$80013F  CPS-A registers (write only)
//   $800140-$80017F  CPS-B registers ($8001C0 on one board), and more controls
//   $800180-$800187  sound command latch
//   $800188-$80018F  sound fade latch
//   $900000-$92FFFF  graphics RAM
//   $FF0000-$FFFFFF  work RAM
// RAM is stored big-endian, as the CPU sees it.
class Bus final : public IBus, public TracedBus {
public:
    static constexpr uint32_t kGfxRamBase = 0x900000;
    static constexpr uint32_t kWorkRamBase = 0xFF0000;
    static constexpr uint32_t kWorkRamSize = 0x10000;

    Bus(const Game& game, std::vector<uint8_t> program);

    // Clears RAM and registers, as at power-on.
    void reset();

    uint8_t read8(uint32_t address) override;
    uint16_t read16(uint32_t address) override;
    uint32_t read32(uint32_t address) override;
    void write8(uint32_t address, uint8_t value) override;
    void write16(uint32_t address, uint16_t value) override;
    void write32(uint32_t address, uint32_t value) override;

    // Reads ROM or RAM without side effects, for debugging; nothing elsewhere.
    std::optional<uint16_t> peek16(uint32_t address) const;
    std::optional<uint16_t> peekCode(uint32_t address) const override { return peek16(address); }
    std::string registerName(uint32_t address) const override;

    void setInputs(const InputState& input);
    void setTracer(Tracer* tracer) { tracer_ = tracer; }

    VideoRegisters& video() { return video_; }
    const VideoRegisters& video() const { return video_; }
    std::span<const uint8_t> workRam() const { return workRam_; }
    uint8_t soundCommand() const { return soundCommand_; }
    uint8_t soundFade() const { return soundFade_; }
    uint8_t coinControl() const { return coinControl_; }
    // Input port 2 or 3: buttons 4-6, or more players.
    uint16_t extraPort(std::size_t index) const { return ports_[2 + index]; }

private:
    // Memory behind an address, or null for registers and unmapped areas.
    const uint8_t* memoryAt(uint32_t address) const;
    uint8_t* ramAt(uint32_t address);

    // `mask` selects the byte lanes: $FF00 for even addresses, $00FF for odd ones.
    uint16_t readRegister(uint32_t address, uint16_t mask);
    void writeRegister(uint32_t address, uint16_t value, uint16_t mask);
    uint16_t readDial(uint32_t offset) const;
    uint16_t readCpsBPorts(uint32_t offset) const;

    // Rotary control: a counter of 12 bits that the program can set to 0.
    struct Dial {
        uint16_t position = 0;
        uint16_t origin = 0;
    };

    VideoRegisters video_;
    std::array<uint8_t, 3> dipSwitches_;
    std::span<const ControlBit> controls_;
    std::array<uint8_t, 2> extraPorts_;
    uint32_t cpsBAddress_;
    bool hasDials_;
    bool mirrorsSystemPort_;
    std::vector<uint8_t> program_;
    Tracer* tracer_ = nullptr;

    std::array<uint8_t, kWorkRamSize> workRam_{};
    uint8_t soundCommand_ = 0;
    uint8_t soundFade_ = 0;
    uint8_t coinControl_ = 0;

    // Input ports, active low: system, players 1-2, then those of the C-board.
    std::array<uint16_t, kMaxInputPorts> ports_{0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
    std::array<Dial, 2> dials_{};
};

} // namespace emu::cps1
