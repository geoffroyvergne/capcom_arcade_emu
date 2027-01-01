#include "machines/cps1/cps1_bus.hpp"

#include "common/trace.hpp"

#include <utility>

namespace emu::cps1 {
namespace {

// Value of undriven data lines.
constexpr uint16_t kOpenBus = 0xFFFF;

constexpr bool isIn(uint32_t address, uint32_t first, uint32_t last) {
    return address >= first && address <= last;
}

constexpr uint32_t kCpsBSize = 0x40;
constexpr uint16_t kDialStep = 20; // for one frame
constexpr uint16_t kDialMask = 0x0FFF;

} // namespace

Bus::Bus(const Game& game, std::vector<uint8_t> program)
    : video_(game.cpsB), dipSwitches_(game.dipSwitches), controls_(game.controls),
      extraPorts_(game.extraPorts), cpsBAddress_(game.cpsBAddress),
      hasDials_(game.board == Board::Dials), mirrorsSystemPort_(game.mirrorsSystemPort),
      program_(std::move(program)) {}

void Bus::reset() {
    workRam_.fill(0);
    video_.reset();
    soundCommand_ = 0;
    soundFade_ = 0;
    coinControl_ = 0;
    dials_.fill({});
}

// --- Memory ---

const uint8_t* Bus::memoryAt(uint32_t address) const {
    if (address < program_.size()) {
        return &program_[address];
    }
    if (address >= kWorkRamBase) {
        return &workRam_[address & (kWorkRamSize - 1)];
    }
    // Wraps to a large value below the base.
    if (address - kGfxRamBase < VideoRegisters::kGfxRamSize) {
        return &video_.gfxRam()[address - kGfxRamBase];
    }
    return nullptr;
}

uint8_t* Bus::ramAt(uint32_t address) {
    return address < kGfxRamBase ? nullptr : const_cast<uint8_t*>(memoryAt(address));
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
        return static_cast<uint16_t>((memory[0] << 8) | memory[1]);
    }
    return readRegister(address, 0xFFFF);
}

uint32_t Bus::read32(uint32_t address) {
    const uint32_t high = read16(address);
    return (high << 16) | read16(address + 2);
}

void Bus::write8(uint32_t address, uint8_t value) {
    if (uint8_t* memory = ramAt(address)) {
        *memory = value;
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
    if (memory == nullptr) {
        return std::nullopt;
    }
    return static_cast<uint16_t>((memory[0] << 8) | memory[1]);
}

// --- Registers ---

uint16_t Bus::readRegister(uint32_t address, uint16_t mask) {
    uint16_t value = kOpenBus;
    bool isMapped = true;
    if (isIn(address, 0x800000, 0x800007)) {
        value = ports_[1];
    } else if (isIn(address, 0x800018, 0x80001F)) { // on the upper data lines only
        const uint32_t port = (address - 0x800018) / 2;
        const uint8_t bits = port == 0 ? static_cast<uint8_t>(ports_[0]) : dipSwitches_[port - 1];
        value = static_cast<uint16_t>((bits << 8) | (mirrorsSystemPort_ ? bits : 0x00FF));
    } else if (hasDials_ && isIn(address, 0x800052, 0x80005D)) {
        value = readDial(address - 0x800050);
    } else if (address - cpsBAddress_ < kCpsBSize) {
        const uint32_t offset = address - cpsBAddress_;
        value = video_.readCpsB(offset).value_or(readCpsBPorts(offset));
    } else {
        isMapped = false;
    }
    EMU_TRACE(tracer_, read(address, value, mask, isMapped));
    static_cast<void>(mask);
    static_cast<void>(isMapped);
    return value;
}

// Each dial has its low byte then its high byte, on the lower data lines.
uint16_t Bus::readDial(uint32_t offset) const {
    const bool isFirst = offset < 0x08;
    const uint32_t part = offset - (isFirst ? 0x02 : 0x0A);
    if (part > 2) {
        return kOpenBus;
    }
    const Dial& dial = dials_[isFirst ? 0 : 1];
    const uint32_t count = static_cast<uint32_t>(dial.position - dial.origin) & kDialMask;
    return static_cast<uint16_t>(0xFF00U | (part == 0 ? count & 0xFF : count >> 8));
}

// The C-board has its ports next to the CPS-B chip.
uint16_t Bus::readCpsBPorts(uint32_t offset) const {
    for (std::size_t i = 0; i < extraPorts_.size(); ++i) {
        if (offset == extraPorts_[i]) {
            return ports_[2 + i];
        }
    }
    return kOpenBus;
}

void Bus::writeRegister(uint32_t address, uint16_t value, uint16_t mask) {
    const bool hasUpper = (mask & 0xFF00) != 0;
    const bool hasLower = (mask & 0x00FF) != 0;
    bool isMapped = true;
    if (isIn(address, 0x800030, 0x800037)) {
        if (hasUpper) {
            coinControl_ = static_cast<uint8_t>(value >> 8);
        }
    } else if (isIn(address, 0x800100, 0x80013F)) {
        video_.writeCpsA(address - 0x800100, value, mask);
    } else if (hasDials_ && (address == 0x800040 || address == 0x800048)) {
        Dial& dial = dials_[address == 0x800040 ? 0 : 1];
        dial.origin = dial.position;
    } else if (address - cpsBAddress_ < kCpsBSize) {
        video_.writeCpsB(address - cpsBAddress_, value, mask);
    } else if (isIn(address, 0x800180, 0x800187)) {
        soundCommand_ = static_cast<uint8_t>(value); // a byte is present on both halves
    } else if (isIn(address, 0x800188, 0x80018F)) {
        if (hasLower) {
            soundFade_ = static_cast<uint8_t>(value);
        }
    } else {
        isMapped = false; // includes writes to ROM
    }
    EMU_TRACE(tracer_, write(address, value, mask, isMapped));
    static_cast<void>(isMapped);
}

std::string Bus::registerName(uint32_t address) const {
    if (address < 0x800008) {
        return "joysticks and buttons 1-3";
    }
    if (address < 0x800020) {
        constexpr std::array<const char*, 4> kPorts{"coins and start", "DIP switches A",
                                                    "DIP switches B", "DIP switches C"};
        return kPorts[(address - 0x800018) / 2];
    }
    if (address < 0x800040) {
        return "coin control";
    }
    if (address < 0x800060) {
        return "rotary controls";
    }
    if (address < 0x800140) {
        return VideoRegisters::cpsAName(address - 0x800100);
    }
    if (address - cpsBAddress_ < kCpsBSize) {
        const uint32_t offset = address - cpsBAddress_;
        const bool isPort = offset == extraPorts_[0] || offset == extraPorts_[1];
        return isPort ? "more controls" : video_.cpsBName(offset);
    }
    return address < 0x800188 ? "sound command" : "sound fade";
}

// --- Inputs ---

void Bus::setInputs(const InputState& input) {
    ports_ = readPorts(controls_, input);
    for (std::size_t i = 0; i < dials_.size(); ++i) {
        const PlayerInput& player = input.players[i];
        uint16_t& position = dials_[i].position;
        if (player.isPressed(PlayerButton::Button2)) {
            position = static_cast<uint16_t>((position - kDialStep) & kDialMask);
        }
        if (player.isPressed(PlayerButton::Button3)) {
            position = static_cast<uint16_t>((position + kDialStep) & kDialMask);
        }
    }
}

} // namespace emu::cps1
