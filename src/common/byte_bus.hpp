#pragma once

#include "common/ibus.hpp"

namespace emu {

// Base of the buses of 8-bit CPUs: wider accesses are made of bytes, little-endian.
class ByteBus : public IBus {
public:
    uint16_t read16(uint32_t address) override {
        const uint32_t low = read8(address);
        return static_cast<uint16_t>(low | (uint32_t{read8(address + 1)} << 8));
    }
    uint32_t read32(uint32_t address) override {
        const uint32_t low = read16(address);
        return low | (uint32_t{read16(address + 2)} << 16);
    }
    void write16(uint32_t address, uint16_t value) override {
        write8(address, static_cast<uint8_t>(value));
        write8(address + 1, static_cast<uint8_t>(value >> 8));
    }
    void write32(uint32_t address, uint32_t value) override {
        write16(address, static_cast<uint16_t>(value));
        write16(address + 2, static_cast<uint16_t>(value >> 16));
    }
};

// Bus with nothing on it, such as the I/O space of most Z80 boards.
class UnusedBus final : public ByteBus {
public:
    uint8_t read8(uint32_t) override { return 0xFF; }
    void write8(uint32_t, uint8_t) override {}
};

} // namespace emu
