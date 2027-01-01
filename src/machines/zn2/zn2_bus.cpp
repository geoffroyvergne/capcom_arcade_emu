#include "machines/zn2/zn2_bus.hpp"

#include <algorithm>
#include <utility>

namespace emu::zn2 {
namespace {

// Clocks added by an access to each area, measured on a console by the test
// cpu/access-time of ps1-tests.
constexpr uint32_t kRamWait = 4;
constexpr uint32_t kDeviceWait = 2;
constexpr uint32_t kSpuWait = 17;   // per 16 bits
constexpr uint32_t kRomWait = 6;    // per byte
constexpr uint32_t kBoardWait = 5;

constexpr uint32_t kBankSize = 0x400000;

// The devices are followed at least this often.
constexpr uint32_t kMaxDelay = 2048;

// Sizes of the memories, for the BIOS: 4 MB of main RAM and 2 MB of video RAM.
constexpr uint8_t kBoardConfig = 0x69;

uint32_t load(std::span<const uint8_t> memory, uint32_t offset, uint32_t size) {
    uint32_t value = 0;
    for (uint32_t i = 0; i < size; ++i) {
        value |= uint32_t{memory[offset + i]} << (8 * i);
    }
    return value;
}

void store(std::span<uint8_t> memory, uint32_t offset, uint32_t size, uint32_t value) {
    for (uint32_t i = 0; i < size; ++i) {
        memory[offset + i] = static_cast<uint8_t>(value >> (8 * i));
    }
}

uint32_t truncate(uint32_t value, uint32_t size) {
    return size == 4 ? value : value & ((1U << (size * 8)) - 1);
}

// How much address space the RAM takes, according to its configuration register.
uint32_t ramWindow(uint32_t config) {
    switch ((config >> 8) & 0x0F) {
    case 0x0:
    case 0x1: return 0x100000;
    case 0x4:
    case 0x8:
    case 0x9: return 0x200000;
    case 0x2:
    case 0x3:
    case 0x5:
    case 0x6:
    case 0xC: return 0x400000;
    case 0xF: return 0x1000000;
    default: return 0x800000;
    }
}

// Elsewhere, nothing happens when no device answers.
bool hasBusError(uint32_t address) {
    return address >= 0x20000000 || (address >= 0x1F800400 && address < 0x1F801000);
}

} // namespace

Bus::Bus(const Game& game, RomSet roms, cps2::SoundBoard& sound)
    : controls_(game.controls), kicks_(game.kicks), roms_(std::move(roms)), sound_(sound),
      ram_(kRamSize), timers_(kClockHz, Gpu::kVideoClockHz),
      serial_(kClockHz, roms_.boardKey, roms_.gameKey), dma_(ram_, *this) {
    eeprom_.fill(0xFF);
    reset();
}

void Bus::reset() {
    std::ranges::fill(ram_, uint8_t{0});
    scratchpad_.fill(0);
    gpu_.reset();
    spu_.reset();
    timers_.reset();
    timers_.setDotClocks(gpu_.dotClocks());
    serial_.reset();
    dma_.reset();
    interrupts_.reset();
    config_.fill(0);
    ramConfig_ = 0x800;
    bank_ = 0;
    coinControl_ = 0;
    spuFlag_ = 0;
    setInputs({});
    pendingClocks_ = 0;
    spuProgress_ = 0;
    scheduleNextEvent();
}

void Bus::setInputs(const InputState& input) {
    ports_ = readPorts(controls_, input);
    kickPorts_ = readPorts(kicks_, input);
}

void Bus::synchronize() {
    const uint32_t clocks = std::exchange(pendingClocks_, 0);
    timers_.run(clocks);
    serial_.run(clocks);
    dma_.run(clocks);
    spuProgress_ += uint64_t{clocks} * Spu::kClockHz;
    spu_.run(static_cast<uint32_t>(spuProgress_ / kClockHz));
    spuProgress_ %= kClockHz;
    updateInterrupts();
    scheduleNextEvent();
}

void Bus::scheduleNextEvent() {
    clocksToEvent_ = std::min({kMaxDelay, timers_.clocksToInterrupt(), serial_.clocksToEvent(),
                               dma_.clocksToEvent()});
}

void Bus::updateInterrupts() {
    using Source = InterruptController::Source;
    const uint32_t timers = timers_.takeInterrupts();
    constexpr std::array kTimerSources{Source::Timer0, Source::Timer1, Source::Timer2};
    for (std::size_t i = 0; i < kTimerSources.size(); ++i) {
        if ((timers >> i & 1) != 0) {
            interrupts_.request(kTimerSources[i]);
        }
    }
    interrupts_.setLine(Source::Gpu, gpu_.interruptRequested());
    interrupts_.setLine(Source::Dma, dma_.interruptRequested());
    interrupts_.setLine(Source::Serial, serial_.interruptRequested());
    interrupts_.setLine(Source::Spu, spu_.interruptRequested());
    if (cpu_ != nullptr) {
        cpu_->setInterruptLevel(interrupts_.isActive() ? 1 : 0);
    }
}

void Bus::setVerticalBlank(bool isBlank) {
    synchronize();
    timers_.setVerticalBlank(isBlank);
    interrupts_.setLine(InterruptController::Source::VBlank, isBlank);
    updateInterrupts();
    scheduleNextEvent();
}

void Bus::setHorizontalBlank(bool isBlank) {
    synchronize();
    timers_.setHorizontalBlank(isBlank);
    updateInterrupts();
    scheduleNextEvent();
}

uint8_t Bus::read8(uint32_t address) { return static_cast<uint8_t>(read(address, 1)); }
uint16_t Bus::read16(uint32_t address) { return static_cast<uint16_t>(read(address, 2)); }
uint32_t Bus::read32(uint32_t address) { return read(address, 4); }
void Bus::write8(uint32_t address, uint8_t value) { write(address, 1, value); }
void Bus::write16(uint32_t address, uint16_t value) { write(address, 2, value); }
void Bus::write32(uint32_t address, uint32_t value) { write(address, 4, value); }

uint32_t Bus::fetch32(uint32_t address) {
    if (address < kRamSize && address < ramWindow(ramConfig_)) {
        addWaitStates(1);
        return load(ram_, address, 4);
    }
    return read(address, 4);
}

uint32_t Bus::read(uint32_t address, uint32_t size) {
    if (address < 0x1F000000) {
        if (address >= std::min(ramWindow(ramConfig_), kRamSize)) {
            return signalError();
        }
        addWaitStates(kRamWait);
        return load(ram_, address, size);
    }
    if (address < 0x1F400000) {
        return readRom(roms_.program, address - 0x1F000000, size);
    }
    if (address < 0x1F800000) {
        return readRom(roms_.program, address - 0x1F400000 + (bank_ + 1) * kBankSize, size);
    }
    if (address < 0x1F800400) {
        return load(scratchpad_, address - 0x1F800000, size);
    }
    if (address >= 0x1F801000 && address < 0x1F803000) {
        return readChip(address - 0x1F801000, size);
    }
    if (address >= 0x1FA00000 && address < 0x1FB80000) {
        return readBoard(address - 0x1FA00000, size);
    }
    if (address >= 0x1FB80000 && address < 0x1FC00000) {
        return readRom(roms_.region, address - 0x1FB80000, size);
    }
    if (address >= 0x1FC00000 && address < 0x1FC80000) {
        return readRom(roms_.bios, address - 0x1FC00000, size);
    }
    return hasBusError(address) ? signalError() : ~0U;
}

void Bus::write(uint32_t address, uint32_t size, uint32_t value) {
    if (address < 0x1F000000) {
        if (address >= std::min(ramWindow(ramConfig_), kRamSize)) {
            signalError();
            return;
        }
        store(ram_, address, size, value);
    } else if (address >= 0x1F800000 && address < 0x1F800400) {
        store(scratchpad_, address - 0x1F800000, size, value);
    } else if (address >= 0x1F801000 && address < 0x1F803000) {
        writeChip(address - 0x1F801000, size, value);
    } else if (address >= 0x1FA00000 && address < 0x1FB80000) {
        writeBoard(address - 0x1FA00000, size, value);
    } else if (hasBusError(address)) {
        signalError();
    }
}

uint32_t Bus::readRom(std::span<const uint8_t> rom, uint32_t offset, uint32_t size) {
    addWaitStates(kRomWait * size);
    return offset + size <= rom.size() ? load(rom, offset, size) : 0;
}

// Registers of the CPU chip. They have 32 bits, except in the serial ports and the SPU.
uint32_t Bus::readChip(uint32_t offset, uint32_t size) {
    synchronize();
    const uint32_t word = offset & ~3U;
    const uint32_t shift = (offset & 3) * 8;
    if (offset >= 0xC00 && offset < 0x1000) {
        uint32_t value = 0;
        for (uint32_t i = 0; i < std::max(size, 2U); i += 2) {
            addWaitStates(kSpuWait);
            value |= uint32_t{spu_.readRegister((offset & 0x3FE) + i)} << (8 * i);
        }
        return truncate(size == 1 ? value >> ((offset & 1) * 8) : value, size);
    }
    addWaitStates(kDeviceWait);
    if (offset >= 0x40 && offset < 0x50) {
        const uint32_t low = serial_.read(offset & 0x0E);
        const uint32_t value =
            size == 4 ? low | (uint32_t{serial_.read((offset & 0x0E) + 2)} << 16) : low;
        return truncate(size == 1 ? value >> ((offset & 1) * 8) : value, size);
    }
    uint32_t value = 0;
    if (word < kConfigWords * 4) {
        value = config_[word / 4];
    } else if (word == 0x54) {
        value = 0x05; // serial port 1 has nothing to send
    } else if (word == 0x60) {
        value = ramConfig_;
    } else if (word == 0x70) {
        value = interrupts_.status();
    } else if (word == 0x74) {
        value = interrupts_.mask();
    } else if (word >= 0x80 && word < 0x100) {
        value = dma_.read(word - 0x80);
    } else if (word >= 0x100 && word < 0x130) {
        value = timers_.read(word - 0x100);
    } else if (word == 0x810) {
        value = gpu_.readData();
    } else if (word == 0x814) {
        value = gpu_.readStatus();
    } else if (word == 0x824) {
        value = 0x80000000; // the video decoder has nothing to give
    }
    scheduleNextEvent();
    return truncate(value >> shift, size);
}

void Bus::writeChip(uint32_t offset, uint32_t size, uint32_t value) {
    synchronize();
    const uint32_t word = offset & ~3U;
    if (offset >= 0xC00 && offset < 0x1000) {
        for (uint32_t i = 0; i < std::max(size, 2U); i += 2) {
            spu_.writeRegister((offset & 0x3FE) + i, static_cast<uint16_t>(value >> (8 * i)));
        }
    } else if (offset >= 0x40 && offset < 0x50) {
        serial_.write(offset & 0x0E, static_cast<uint16_t>(value));
        if (size == 4) {
            serial_.write((offset & 0x0E) + 2, static_cast<uint16_t>(value >> 16));
        }
    } else {
        // A smaller write still sets the whole register.
        value <<= (offset & 3) * 8;
        if (word < kConfigWords * 4) {
            config_[word / 4] = value;
        } else if (word == 0x60) {
            ramConfig_ = value;
        } else if (word == 0x70) {
            interrupts_.acknowledge(value);
        } else if (word == 0x74) {
            interrupts_.setMask(value);
        } else if (word >= 0x80 && word < 0x100) {
            dma_.write(word - 0x80, value);
        } else if (word >= 0x100 && word < 0x130) {
            timers_.write(word - 0x100, value);
        } else if (word == 0x810) {
            gpu_.writeCommand(value);
        } else if (word == 0x814) {
            gpu_.writeControl(value);
            timers_.setDotClocks(gpu_.dotClocks());
        }
    }
    updateInterrupts();
    scheduleNextEvent();
}

// Everything here is made of bytes, on a bus of 16 bits.
uint32_t Bus::readBoard(uint32_t offset, uint32_t size) {
    addWaitStates(kBoardWait);
    uint32_t value = 0;
    for (uint32_t i = 0; i < size; ++i) {
        value |= readBoardByte(offset + i) << (8 * i);
    }
    return value;
}

uint32_t Bus::readBoardByte(uint32_t offset) {
    if (offset >= 0xF0000 && offset < 0xF0000 + kEepromSize) {
        return eeprom_[offset - 0xF0000];
    }
    switch (offset) {
    case 0x00000: return ports_[0] & 0xFF;
    case 0x00100: return ports_[1] & 0xFF;
    case 0x00200: return ports_[2] & 0xFF;
    case 0x00300: return ports_[3] & 0xFF;
    case 0x10000: return kickPorts_[0] & 0xFF;
    case 0x10100: return kickPorts_[1] & 0xFF;
    case 0x10200: return kBoardConfig;
    case 0x10300: return serial_.selection();
    case 0x20000: return coinControl_;
    case 0x60000: // changes at each read, as if the SPU was working
        spuFlag_ ^= 0x08;
        return spuFlag_;
    case 0x60001: return 0;
    case 0x140010: return kickPorts_[2] & 0xFF;
    case 0x140020: return kickPorts_[3] & 0xFF;
    default: return 0xFF;
    }
}

void Bus::writeBoard(uint32_t offset, uint32_t size, uint32_t value) {
    if (offset >= 0xF0000 && offset < 0xF0000 + kEepromSize) {
        store(eeprom_, offset - 0xF0000, std::min(size, 0xF0000 + kEepromSize - offset), value);
        return;
    }
    switch (offset) {
    case 0x10300:
        synchronize();
        serial_.selectDevices(static_cast<uint8_t>(value));
        updateInterrupts();
        scheduleNextEvent();
        break;
    case 0x20000: coinControl_ = static_cast<uint8_t>(value); break;
    case 0x100000: bank_ = value & 0x0F; break;
    case 0x160000: sound_.writeCommand(static_cast<uint8_t>(value)); break;
    default: break;
    }
}

uint32_t Bus::readDevice(std::size_t channel) {
    if (channel == 2) {
        return gpu_.readData();
    }
    if (channel == 4) {
        const uint32_t low = spu_.readDma();
        return low | (uint32_t{spu_.readDma()} << 16);
    }
    return 0;
}

void Bus::writeDevice(std::size_t channel, uint32_t word) {
    if (channel == 2) {
        gpu_.writeCommand(word);
    } else if (channel == 4) {
        spu_.writeDma(static_cast<uint16_t>(word));
        spu_.writeDma(static_cast<uint16_t>(word >> 16));
    }
}

} // namespace emu::zn2
