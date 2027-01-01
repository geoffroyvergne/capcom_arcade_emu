#pragma once

#include "common/ibus.hpp"
#include "machines/cps1/cps1_bus.hpp"
#include "machines/cps1/cps1_tracer.hpp"
#include "machines/cps2/cps2_sound.hpp"
#include "machines/cps2/eeprom_93c46.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace emu::cps_dash {

// Address space of the 68000 on a CPS-1 board with QSound. It is the one of CPS-1, without
// the sound latches, and with:
//   $F00000-$F0FFFF  ROM of the Z80, still encrypted, on odd bytes
//   $F18000-$F19FFF  RAM shared with the Z80, on odd bytes
//   $F1C000          player 3
//   $F1C002          player 4
//   $F1C006          EEPROM
//   $F1E000-$F1FFFF  RAM shared with the Z80, on odd bytes
class Bus final : public IBus, public cps1::TracedBus {
public:
    // `soundProgram` is the encrypted ROM of the Z80.
    Bus(const cps1::Game& game, std::vector<uint8_t> program, std::vector<uint8_t> soundProgram,
        cps2::SoundBoard& sound);

    // Clears RAM and registers, as at power-on. The EEPROM keeps its content.
    void reset();

    uint8_t read8(uint32_t address) override;
    uint16_t read16(uint32_t address) override;
    uint32_t read32(uint32_t address) override;
    void write8(uint32_t address, uint8_t value) override;
    void write16(uint32_t address, uint16_t value) override;
    void write32(uint32_t address, uint32_t value) override;

    std::optional<uint16_t> peekCode(uint32_t address) const override {
        return main_.peekCode(address);
    }
    std::string registerName(uint32_t address) const override;

    void setTracer(cps1::Tracer* tracer);

    // The part in common with CPS-1.
    cps1::Bus& main() { return main_; }
    const cps1::Bus& main() const { return main_; }
    const cps2::Eeprom93c46& eeprom() const { return eeprom_; }

private:
    static constexpr uint32_t kFirst = 0xF00000;
    static constexpr uint32_t kSize = 0x20000;

    // `mask` selects the byte lanes: $FF00 for even addresses, $00FF for odd ones.
    uint16_t readSound(uint32_t address, uint16_t mask);
    void writeSound(uint32_t address, uint16_t value, uint16_t mask);

    cps1::Bus main_;
    std::vector<uint8_t> soundProgram_;
    cps2::SoundBoard& sound_;
    cps2::Eeprom93c46 eeprom_{true};
    cps1::Tracer* tracer_ = nullptr;
};

} // namespace emu::cps_dash
