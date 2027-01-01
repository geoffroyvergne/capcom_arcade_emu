#pragma once

#include "common/ibus.hpp"
#include "common/input_state.hpp"
#include "machines/cps1/cps1_tracer.hpp"
#include "machines/cps1/cps1_video_registers.hpp"
#include "machines/cps2/cps2_game.hpp"
#include "machines/cps2/cps2_raster.hpp"
#include "machines/cps2/cps2_sound.hpp"
#include "machines/cps2/eeprom_93c46.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace emu::cps2 {

// Byte offsets of the known sprite registers from $400000.
enum class ObjectReg : uint8_t {
    LayerPriority = 0x04, // 4 bits per layer, scroll 1 from bit 4
    OffsetX = 0x08,       // usually $40
    OffsetY = 0x0A,       // usually $10
};

// Address space of the 68000 on a CPS-2 board:
//   $000000-$3FFFFF  program ROM, decrypted for instruction fetches only
//   $400000-$40000B  sprite registers (write only)
//   $618000-$619FFF  RAM shared with the Z80, on odd bytes
//   $660000-$664001  extra RAM
//   $700000-$701FFF  sprite RAM shown on screen
//   $708000-$70FFFF  sprite RAM being prepared; both are exchanged with $8040E0
//   $804000-$804021  controls, EEPROM output
//   $804030          volume and options of the board
//   $804040          EEPROM input, coin counters and lockouts, Z80 reset
//   $8040E0          sprite RAM bank (bit 0)
//   $804100-$80413F  CPS-A registers, also at $800100
//   $804140-$80417F  CPS-B registers, also at $800140
//   $900000-$92FFFF  graphics RAM
//   $FF0000-$FFFFFF  work RAM
// RAM is stored big-endian, as the CPU sees it.
class Bus final : public IBus, public cps1::TracedBus {
public:
    static constexpr uint32_t kGfxRamBase = 0x900000;
    static constexpr uint32_t kObjectRamSize = 0x2000;
    static constexpr uint32_t kWorkRamBase = 0xFF0000;
    static constexpr uint32_t kWorkRamSize = 0x10000;

    // Throws std::invalid_argument if the two versions of the program differ in size.
    Bus(std::span<const ControlBit> controls, std::vector<uint8_t> program,
        std::vector<uint8_t> instructions, SoundBoard& sound, bool isPhoenix = false);

    // Clears RAM and registers, as at power-on. The EEPROM keeps its content.
    void reset();

    uint8_t read8(uint32_t address) override;
    uint16_t read16(uint32_t address) override;
    uint32_t read32(uint32_t address) override;
    uint8_t fetch8(uint32_t address) override;
    uint16_t fetch16(uint32_t address) override;
    void write8(uint32_t address, uint8_t value) override;
    void write16(uint32_t address, uint16_t value) override;
    void write32(uint32_t address, uint32_t value) override;

    // Reads ROM or RAM without side effects, for debugging; nothing elsewhere.
    std::optional<uint16_t> peek16(uint32_t address) const;
    std::optional<uint16_t> peekCode(uint32_t address) const override;
    std::string registerName(uint32_t address) const override;

    void setInputs(const InputState& input);
    void setTracer(cps1::Tracer* tracer) { tracer_ = tracer; }
    // Returns the position of the beam in the line, in pixels, for the raster registers.
    void setBeamColumn(std::function<uint32_t()> callback) { beamColumn_ = std::move(callback); }

    cps1::VideoRegisters& video() { return video_; }
    const cps1::VideoRegisters& video() const { return video_; }
    RasterCounters& raster() { return raster_; }
    const Eeprom93c46& eeprom() const { return eeprom_; }
    std::span<const uint8_t> workRam() const { return workRam_; }

    uint16_t objectRegister(ObjectReg reg) const {
        return objectRegisters_[static_cast<std::size_t>(reg) / 2];
    }
    // The sprite table to show.
    std::span<const uint8_t> objectRam() const { return objectRam_[objectBank_]; }

private:
    // Memory behind an address, or null for registers and unmapped areas.
    const uint8_t* memoryAt(uint32_t address) const;
    uint8_t* ramAt(uint32_t address);

    // `mask` selects the byte lanes: $FF00 for even addresses, $00FF for odd ones.
    uint16_t readRegister(uint32_t address, uint16_t mask);
    void writeRegister(uint32_t address, uint16_t value, uint16_t mask);
    uint16_t readCpsB(uint32_t offset) const;
    void writeOutputs(uint16_t value, uint16_t mask);

    std::span<const ControlBit> controls_;
    bool isPhoenix_;
    std::vector<uint8_t> program_;
    std::vector<uint8_t> instructions_;
    SoundBoard& sound_;
    std::function<uint32_t()> beamColumn_;
    cps1::Tracer* tracer_ = nullptr;

    cps1::VideoRegisters video_;
    RasterCounters raster_;
    Eeprom93c46 eeprom_;
    std::array<uint8_t, kWorkRamSize> workRam_{};
    std::array<uint8_t, 0x4002> extraRam_{};
    std::array<std::array<uint8_t, kObjectRamSize>, 2> objectRam_{};
    std::size_t objectBank_ = 0;
    std::array<uint16_t, 6> objectRegisters_{};

    // Input ports, active low.
    std::array<uint16_t, kMaxInputPorts> ports_{0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
};

} // namespace emu::cps2
