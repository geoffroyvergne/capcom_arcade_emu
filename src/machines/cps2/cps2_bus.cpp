#include "machines/cps2/cps2_bus.hpp"

#include "common/trace.hpp"

#include <stdexcept>

namespace emu::cps2 {
namespace {

constexpr uint32_t kExtraRamBase = 0x660000;
constexpr uint32_t kSharedRamBase = 0x618000;

// Value of undriven data lines.
constexpr uint16_t kOpenBus = 0xFFFF;

// Volume at its maximum. Bits 14 and 15 are clear if the board has the extra RAM or a
// network adapter; games work without them.
constexpr uint16_t kBoardOptions = 0xE021;

constexpr bool isIn(uint32_t address, uint32_t first, uint32_t last) {
    return address >= first && address <= last;
}

// The chip registers are also visible at $800100.
constexpr uint32_t withoutMirror(uint32_t address) {
    return isIn(address, 0x800100, 0x80017F) ? address + 0x4000 : address;
}

uint16_t wordAt(const uint8_t* memory) {
    return static_cast<uint16_t>((memory[0] << 8) | memory[1]);
}

constexpr uint32_t kPhoenixRegisters = 0xFFFFF0;

} // namespace

Bus::Bus(std::span<const ControlBit> controls, std::vector<uint8_t> program,
         std::vector<uint8_t> instructions, SoundBoard& sound, bool isPhoenix)
    : controls_(controls), isPhoenix_(isPhoenix), program_(std::move(program)),
      instructions_(std::move(instructions)),
      sound_(sound), video_(kCpsBLayout) {
    if (program_.size() != instructions_.size()) {
        throw std::invalid_argument("The decrypted program must be as large as the original");
    }
}

void Bus::reset() {
    video_.reset();
    raster_.reset();
    eeprom_.reset();
    workRam_.fill(0);
    extraRam_.fill(0);
    for (auto& bank : objectRam_) {
        bank.fill(0);
    }
    objectBank_ = 0;
    objectRegisters_.fill(0);
}

// --- Memory ---

const uint8_t* Bus::memoryAt(uint32_t address) const {
    if (address < program_.size()) {
        return &program_[address];
    }
    if (address >= kWorkRamBase) {
        return &workRam_[address & (kWorkRamSize - 1)];
    }
    // The differences wrap to a large value below each base.
    if (address - kGfxRamBase < cps1::VideoRegisters::kGfxRamSize) {
        return &video_.gfxRam()[address - kGfxRamBase];
    }
    if (isIn(address, 0x700000, 0x701FFF)) {
        return &objectRam_[objectBank_][address & (kObjectRamSize - 1)];
    }
    if (isIn(address, 0x708000, 0x70FFFF)) {
        return &objectRam_[objectBank_ ^ 1U][address & (kObjectRamSize - 1)];
    }
    if (address - kExtraRamBase < extraRam_.size()) {
        return &extraRam_[address - kExtraRamBase];
    }
    return nullptr;
}

uint8_t* Bus::ramAt(uint32_t address) {
    return address < program_.size() ? nullptr : const_cast<uint8_t*>(memoryAt(address));
}

uint8_t Bus::read8(uint32_t address) {
    if (const uint8_t* memory = memoryAt(address)) {
        return *memory;
    }
    const bool isEven = (address & 1) == 0;
    const uint16_t word = readRegister(address & ~1U, isEven ? 0xFF00 : 0x00FF);
    return static_cast<uint8_t>(isEven ? word >> 8 : word);
}

uint16_t Bus::read16(uint32_t address) {
    // Every memory area has an even size, so both bytes are in the same one.
    if (const uint8_t* memory = memoryAt(address)) {
        return wordAt(memory);
    }
    return readRegister(address, 0xFFFF);
}

uint32_t Bus::read32(uint32_t address) {
    const uint32_t high = read16(address);
    return (high << 16) | read16(address + 2);
}

uint8_t Bus::fetch8(uint32_t address) {
    return address < instructions_.size() ? instructions_[address] : read8(address);
}

uint16_t Bus::fetch16(uint32_t address) {
    return address < instructions_.size() ? wordAt(&instructions_[address]) : read16(address);
}

void Bus::write8(uint32_t address, uint8_t value) {
    if (uint8_t* memory = ramAt(address)) {
        *memory = value;
        if (isPhoenix_ && isIn(address, kPhoenixRegisters, kPhoenixRegisters + 0xB)) {
            write8(address - kPhoenixRegisters + 0x400000, value);
        }
        return;
    }
    // The 68000 drives both halves of the bus with the byte.
    writeRegister(address & ~1U, static_cast<uint16_t>(value * 0x0101U),
                  (address & 1) == 0 ? 0xFF00 : 0x00FF);
}

void Bus::write16(uint32_t address, uint16_t value) {
    if (uint8_t* memory = ramAt(address)) {
        memory[0] = static_cast<uint8_t>(value >> 8);
        memory[1] = static_cast<uint8_t>(value);
        if (isPhoenix_ && isIn(address, kPhoenixRegisters, kPhoenixRegisters + 0xB)) {
            write16(address - kPhoenixRegisters + 0x400000, value);
        }
        return;
    }
    writeRegister(address, value, 0xFFFF);
}

void Bus::write32(uint32_t address, uint32_t value) {
    write16(address, static_cast<uint16_t>(value >> 16));
    write16(address + 2, static_cast<uint16_t>(value));
}

std::optional<uint16_t> Bus::peek16(uint32_t address) const {
    const uint8_t* memory = memoryAt(address & 0xFFFFFE);
    return memory == nullptr ? std::nullopt : std::optional(wordAt(memory));
}

std::optional<uint16_t> Bus::peekCode(uint32_t address) const {
    address &= 0xFFFFFE;
    return address < instructions_.size() ? wordAt(&instructions_[address]) : peek16(address);
}

// --- Registers ---

uint16_t Bus::readRegister(uint32_t address, uint16_t mask) {
    uint16_t value = kOpenBus;
    if (address - kSharedRamBase < 2 * SoundBoard::kRamSize) {
        // Memory for the 68000 too: not worth a line in the trace.
        return static_cast<uint16_t>(0xFF00 | sound_.sharedRam()[(address - kSharedRamBase) / 2]);
    }
    bool isMapped = true;
    const uint32_t reg = withoutMirror(address);
    if (reg == 0x804000 || reg == 0x804010) {
        value = ports_[(reg >> 4) & 3U];
    } else if (reg == 0x804020) {
        value = static_cast<uint16_t>((ports_[2] & ~1U) | (eeprom_.dataOut() ? 1U : 0U));
    } else if (reg == 0x804030) {
        value = kBoardOptions;
    } else if (isIn(reg, 0x8040B0, 0x8040B3)) {
        value = kOpenBus; // DIP switches, only on development boards
    } else if (isIn(reg, 0x804140, 0x80417F)) {
        value = readCpsB(reg - 0x804140);
    } else {
        isMapped = false;
    }
    EMU_TRACE(tracer_, read(address, value, mask, isMapped));
    static_cast<void>(mask);
    static_cast<void>(isMapped);
    return value;
}

uint16_t Bus::readCpsB(uint32_t offset) const {
    if (isIn(offset, RasterCounters::kFirstRegister, RasterCounters::kLastRegister)) {
        return raster_.read(offset, beamColumn_ ? beamColumn_() : 0);
    }
    return video_.readCpsB(offset).value_or(kOpenBus);
}

void Bus::writeRegister(uint32_t address, uint16_t value, uint16_t mask) {
    if (address - kSharedRamBase < 2 * SoundBoard::kRamSize) {
        if ((mask & 0x00FF) != 0) {
            sound_.sharedRam()[(address - kSharedRamBase) / 2] = static_cast<uint8_t>(value);
        }
        return;
    }
    bool isMapped = true;
    const uint32_t reg = withoutMirror(address);
    if (isIn(reg, 0x400000, 0x40000B)) {
        uint16_t& target = objectRegisters_[(reg - 0x400000) / 2];
        target = static_cast<uint16_t>((target & ~mask) | (value & mask));
    } else if (reg == 0x804040) {
        writeOutputs(value, mask);
    } else if (reg == 0x8040A0) {
        // Written once at boot, for an unknown purpose.
    } else if (reg == 0x8040E0) {
        if ((mask & 0x00FF) != 0) {
            objectBank_ = value & 1U;
        }
    } else if (isIn(reg, 0x804100, 0x80413F)) {
        video_.writeCpsA(reg - 0x804100, value, mask);
    } else if (isIn(reg, 0x804140, 0x80417F)) {
        const uint32_t offset = reg - 0x804140;
        video_.writeCpsB(offset, value, mask);
        if (isIn(offset, RasterCounters::kFirstRegister, RasterCounters::kLastRegister)) {
            raster_.write(offset, video_.cpsB(static_cast<uint8_t>(offset)));
        }
    } else {
        isMapped = false; // includes writes to ROM
    }
    EMU_TRACE(tracer_, write(address, value, mask, isMapped));
    static_cast<void>(isMapped);
}

void Bus::writeOutputs(uint16_t value, uint16_t mask) {
    if ((mask & 0xFF00) != 0) {
        eeprom_.setPins((value & 0x4000) != 0, (value & 0x2000) != 0, (value & 0x1000) != 0);
    }
    if ((mask & 0x00FF) != 0) {
        // The other bits are the coin counters and lockouts.
        sound_.setCpuReset((value & 0x0008) == 0);
    }
}

std::string Bus::registerName(uint32_t address) const {
    const uint32_t reg = withoutMirror(address);
    if (isIn(reg, 0x400000, 0x40000B)) {
        switch (static_cast<ObjectReg>(reg - 0x400000)) {
        case ObjectReg::LayerPriority: return "sprite layer priorities";
        case ObjectReg::OffsetX: return "sprite X offset";
        case ObjectReg::OffsetY: return "sprite Y offset";
        default: return "sprite register (unknown use)";
        }
    }
    if (isIn(reg, 0x804100, 0x80413F)) {
        return cps1::VideoRegisters::cpsAName(reg - 0x804100);
    }
    if (isIn(reg, 0x804140, 0x80417F)) {
        const uint32_t offset = reg - 0x804140;
        switch (offset) {
        case 0x0E: return "CPS-B raster column";
        case 0x10: return "CPS-B raster line 1";
        case 0x12: return "CPS-B raster line 2";
        default: return video_.cpsBName(offset);
        }
    }
    switch (reg) {
    case 0x804000: return "players 1-2";
    case 0x804010: return "buttons 4-6 or players 3-4";
    case 0x804020: return "coins, start and EEPROM output";
    case 0x804030: return "volume and board options";
    case 0x804040: return "EEPROM, coin control and Z80 reset";
    case 0x8040E0: return "sprite RAM bank";
    default: return "unknown";
    }
}

// --- Inputs ---

void Bus::setInputs(const InputState& input) { ports_ = readPorts(controls_, input); }

} // namespace emu::cps2
