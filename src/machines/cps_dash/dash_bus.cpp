#include "machines/cps_dash/dash_bus.hpp"

#include "common/trace.hpp"

#include <utility>

namespace emu::cps_dash {
namespace {

constexpr uint32_t kSharedRam1 = 0xF18000;
constexpr uint32_t kSharedRam2 = 0xF1E000;
constexpr uint32_t kSharedRamSpan = cps2::SoundBoard::kRamSize * 2;
constexpr uint32_t kPlayer3 = 0xF1C000;
constexpr uint32_t kPlayer4 = 0xF1C002;
constexpr uint32_t kCoinControl = 0xF1C004;
constexpr uint32_t kEeprom = 0xF1C006;

} // namespace

Bus::Bus(const cps1::Game& game, std::vector<uint8_t> program, std::vector<uint8_t> soundProgram,
         cps2::SoundBoard& sound)
    : main_(game, std::move(program)), soundProgram_(std::move(soundProgram)), sound_(sound) {}

void Bus::reset() {
    main_.reset();
    eeprom_.reset();
}

void Bus::setTracer(cps1::Tracer* tracer) {
    tracer_ = tracer;
    main_.setTracer(tracer);
}

uint8_t Bus::read8(uint32_t address) {
    if (address - kFirst >= kSize) {
        return main_.read8(address);
    }
    const bool isEven = (address & 1) == 0;
    const uint16_t word = readSound(address & ~1U, isEven ? 0xFF00 : 0x00FF);
    return static_cast<uint8_t>(isEven ? word >> 8 : word);
}

uint16_t Bus::read16(uint32_t address) {
    return address - kFirst < kSize ? readSound(address, 0xFFFF) : main_.read16(address);
}

uint32_t Bus::read32(uint32_t address) {
    const uint32_t high = read16(address);
    return (high << 16) | read16(address + 2);
}

void Bus::write8(uint32_t address, uint8_t value) {
    if (address - kFirst >= kSize) {
        main_.write8(address, value);
        return;
    }
    // The 68000 drives both halves of the bus with the byte.
    writeSound(address & ~1U, static_cast<uint16_t>(value * 0x0101U),
               (address & 1) == 0 ? 0xFF00 : 0x00FF);
}

void Bus::write16(uint32_t address, uint16_t value) {
    if (address - kFirst < kSize) {
        writeSound(address, value, 0xFFFF);
    } else {
        main_.write16(address, value);
    }
}

void Bus::write32(uint32_t address, uint32_t value) {
    write16(address, static_cast<uint16_t>(value >> 16));
    write16(address + 2, static_cast<uint16_t>(value));
}

// The Z80 side is 8 bits wide, on the lower data lines.
uint16_t Bus::readSound(uint32_t address, uint16_t mask) {
    uint16_t value = 0xFFFF;
    bool isMapped = true;
    const uint32_t offset = address - kFirst;
    if (offset < 0x10000) {
        const uint32_t index = offset / 2;
        value = index < soundProgram_.size() ? soundProgram_[index] | 0xFF00 : 0xFFFF;
    } else if (address - kSharedRam1 < kSharedRamSpan) {
        value = sound_.sharedRam()[(address - kSharedRam1) / 2] | 0xFF00;
    } else if (address - kSharedRam2 < kSharedRamSpan) {
        value = sound_.ram()[(address - kSharedRam2) / 2] | 0xFF00;
    } else if (address == kPlayer3 || address == kPlayer4) {
        value = main_.extraPort(address == kPlayer3 ? 0 : 1);
    } else if (address == kEeprom) {
        value = eeprom_.dataOut() ? 1 : 0;
    } else {
        isMapped = false;
    }
    EMU_TRACE(tracer_, read(address, value, mask, isMapped));
    static_cast<void>(mask);
    static_cast<void>(isMapped);
    return value;
}

void Bus::writeSound(uint32_t address, uint16_t value, uint16_t mask) {
    const bool hasLower = (mask & 0x00FF) != 0;
    const auto low = static_cast<uint8_t>(value);
    bool isMapped = true;
    if (address - kSharedRam1 < kSharedRamSpan) {
        if (hasLower) {
            sound_.sharedRam()[(address - kSharedRam1) / 2] = low;
        }
    } else if (address - kSharedRam2 < kSharedRamSpan) {
        if (hasLower) {
            sound_.ram()[(address - kSharedRam2) / 2] = low;
        }
    } else if (address == kEeprom) {
        if (hasLower) {
            eeprom_.setPins((low & 0x80) != 0, (low & 0x40) != 0, (low & 0x01) != 0);
        }
    } else {
        isMapped = address == kCoinControl; // counters, not emulated
    }
    EMU_TRACE(tracer_, write(address, value, mask, isMapped));
    static_cast<void>(isMapped);
}

std::string Bus::registerName(uint32_t address) const {
    if (address - kFirst >= kSize) {
        return main_.registerName(address);
    }
    switch (address & ~1U) {
    case kPlayer3: return "player 3";
    case kPlayer4: return "player 4";
    case kCoinControl: return "coin control";
    case kEeprom: return "EEPROM";
    default: return address < kSharedRam1 ? "sound ROM" : "shared sound RAM";
    }
}

} // namespace emu::cps_dash
