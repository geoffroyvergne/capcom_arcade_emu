#pragma once

#include "common/control_map.hpp"
#include "common/ibus.hpp"
#include "cpu/mips_r3000a/mips_r3000a.hpp"
#include "machines/cps2/cps2_sound.hpp"
#include "machines/zn2/zn2_dma.hpp"
#include "machines/zn2/zn2_game.hpp"
#include "machines/zn2/zn2_gpu.hpp"
#include "machines/zn2/zn2_interrupts.hpp"
#include "machines/zn2/zn2_serial.hpp"
#include "machines/zn2/zn2_spu.hpp"
#include "machines/zn2/zn2_timers.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace emu::zn2 {

// Memory map of the ZN-2, with the devices of the CPU chip and of the board:
//   $00000000-$003FFFFF  main RAM, 4 MB
//   $1F000000-$1F3FFFFF  game ROM, first 4 MB
//   $1F400000-$1F7FFFFF  game ROM, 4 MB bank
//   $1F800000-$1F8003FF  scratchpad: fast RAM in the CPU chip
//   $1F801000-$1F8010xx  memory configuration, serial ports, interrupts, DMA
//   $1F801100-$1F80112F  timers
//   $1F801810-$1F801814  GPU
//   $1F801820-$1F801824  video decoder
//   $1F801C00-$1F801FFF  SPU
//   $1FA00000-$1FA10100  JAMMA controls, active low
//   $1FA10200            memory sizes          $1FA10300  choice of the serial devices
//   $1FA20000            coin counters
//   $1FAF0000-$1FAF07FF  EEPROM: settings and high scores
//   $1FB00000            game ROM bank
//   $1FB40010, 20        kicks of players 1 and 2
//   $1FB60000            commands for the sound board
//   $1FB80000-$1FBFFFFF  ROM with the region of the game
//   $1FC00000-$1FC7FFFF  BIOS
//
// Not emulated: the video decoder, serial port 1 (nothing is connected) and the time that a
// DMA transfer takes from the CPU.
class Bus final : public IBus, private Dma::Devices {
public:
    static constexpr uint32_t kClockHz = 50'000'000;
    static constexpr uint32_t kRamSize = 0x400000;
    static constexpr uint32_t kScratchpadSize = 0x400;
    static constexpr uint32_t kEepromSize = 0x800;

    // `game` and `sound` must outlive this object.
    Bus(const Game& game, RomSet roms, cps2::SoundBoard& sound);

    // The DMA controller keeps references into this object.
    Bus(const Bus&) = delete;
    Bus& operator=(const Bus&) = delete;

    // The CPU that uses the bus, which is told about wait states, errors and interrupts.
    void connect(R3000A& cpu) { cpu_ = &cpu; }

    void reset(); // keeps the EEPROM
    void setInputs(const InputState& input);

    uint8_t read8(uint32_t address) override;
    uint16_t read16(uint32_t address) override;
    uint32_t read32(uint32_t address) override;
    uint32_t fetch32(uint32_t address) override;
    void write8(uint32_t address, uint8_t value) override;
    void write16(uint32_t address, uint16_t value) override;
    void write32(uint32_t address, uint32_t value) override;

    // Time that has passed for the CPU. The devices follow when it matters.
    void advance(uint32_t clocks) {
        pendingClocks_ += clocks;
        if (pendingClocks_ >= clocksToEvent_) {
            synchronize();
        }
    }
    void synchronize();
    void setVerticalBlank(bool isBlank);
    void setHorizontalBlank(bool isBlank);

    Gpu& gpu() { return gpu_; }
    const Gpu& gpu() const { return gpu_; }
    Spu& spu() { return spu_; }
    const Spu& spu() const { return spu_; }
    std::span<uint8_t> eeprom() { return eeprom_; }
    std::span<const uint8_t> ram() const { return ram_; }
    const InterruptController& interrupts() const { return interrupts_; }

private:
    static constexpr uint32_t kConfigWords = 9;

    // `size` is 1, 2 or 4. Values are in the low bits.
    uint32_t read(uint32_t address, uint32_t size);
    void write(uint32_t address, uint32_t size, uint32_t value);
    uint32_t readChip(uint32_t offset, uint32_t size);
    void writeChip(uint32_t offset, uint32_t size, uint32_t value);
    uint32_t readBoard(uint32_t offset, uint32_t size);
    void writeBoard(uint32_t offset, uint32_t size, uint32_t value);
    uint32_t readBoardByte(uint32_t offset);
    uint32_t readRom(std::span<const uint8_t> rom, uint32_t offset, uint32_t size);

    uint32_t readDevice(std::size_t channel) override;
    void writeDevice(std::size_t channel, uint32_t word) override;

    void updateInterrupts();
    void scheduleNextEvent();
    void addWaitStates(uint32_t clocks) {
        if (cpu_ != nullptr) {
            cpu_->addWaitStates(clocks);
        }
    }
    uint32_t signalError() {
        if (cpu_ != nullptr) {
            cpu_->signalBusError();
        }
        return ~0U;
    }

    std::span<const ControlBit> controls_;
    std::span<const ControlBit> kicks_;
    RomSet roms_;
    cps2::SoundBoard& sound_;
    R3000A* cpu_ = nullptr;

    std::vector<uint8_t> ram_;
    std::array<uint8_t, kScratchpadSize> scratchpad_{};
    std::array<uint8_t, kEepromSize> eeprom_{};

    Gpu gpu_;
    Spu spu_;
    Timers timers_;
    SerialPort serial_;
    Dma dma_;
    InterruptController interrupts_;

    std::array<uint32_t, kConfigWords> config_{};
    uint32_t ramConfig_ = 0;
    uint32_t bank_ = 0;
    uint8_t coinControl_ = 0;
    uint16_t spuFlag_ = 0;

    std::array<uint16_t, kMaxInputPorts> ports_{};     // P1, P2, service, system
    std::array<uint16_t, kMaxInputPorts> kickPorts_{}; // P3, P4, kicks 1 and 2

    uint32_t pendingClocks_ = 0;
    uint32_t clocksToEvent_ = 0;
    uint64_t spuProgress_ = 0; // towards its next clock
};

} // namespace emu::zn2
