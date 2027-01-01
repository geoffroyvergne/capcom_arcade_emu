#include "machines/cps_dash/kabuki.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <stdexcept>

namespace emu::cps_dash {
namespace {

constexpr std::size_t kEncryptedSize = 0x8000;

// From MAME (kabuki.cpp).
constexpr std::array kKeys{
    KabukiKey{0x01234567, 0x54163072, 0x5151, 0x51}, // Warriors of Fate
    KabukiKey{0x76543210, 0x24601357, 0x4343, 0x43}, // Cadillacs and Dinosaurs
    KabukiKey{0x67452103, 0x75316024, 0x2222, 0x22}, // The Punisher
    KabukiKey{0x54321076, 0x65432107, 0x3131, 0x19}, // Saturday Night Slam Masters
};

// Exchanges the bits of each pair (0-1, 2-3, 4-5, 6-7) if a bit of `select` is set. Each digit
// of `key` tells which one, from the lowest digit for the lowest pair.
uint32_t swapPairs(uint32_t value, uint32_t key, uint32_t select) {
    for (uint32_t pair = 0; pair < 4; ++pair) {
        if (((select >> ((key >> (pair * 4)) & 7)) & 1) != 0) {
            const uint32_t shift = pair * 2;
            const uint32_t bits = (value >> shift) & 3;
            value = (value & ~(3U << shift)) | (((bits << 1 | bits >> 1) & 3) << shift);
        }
    }
    return value;
}

constexpr uint32_t reverseDigits(uint32_t key) {
    return (key & 0xF) << 12 | (key & 0xF0) << 4 | (key & 0xF00) >> 4 | (key & 0xF000) >> 12;
}

constexpr uint32_t rotateLeft(uint32_t value) { return (value << 1 | value >> 7) & 0xFF; }

uint8_t decode(uint32_t value, const KabukiKey& key, uint32_t select) {
    const uint32_t low = select & 0xFF;
    const uint32_t high = (select >> 8) & 0xFF;
    value = rotateLeft(swapPairs(value, key.swap1 & 0xFFFF, low));
    value = rotateLeft(swapPairs(value, reverseDigits(key.swap1 >> 16), low) ^ key.exclusiveOr);
    value = rotateLeft(swapPairs(value, reverseDigits(key.swap2 & 0xFFFF), high));
    return static_cast<uint8_t>(swapPairs(value, key.swap2 >> 16, high));
}

} // namespace

const KabukiKey& kabukiKey(uint32_t number) {
    if (number == 0 || number > kKeys.size()) {
        throw std::invalid_argument("Unknown Kabuki key");
    }
    return kKeys[number - 1];
}

KabukiProgram decryptKabuki(std::span<const uint8_t> program, const KabukiKey& key) {
    KabukiProgram result;
    result.data.assign(program.begin(), program.end());
    result.instructions.resize(std::min(program.size(), kEncryptedSize));
    for (uint32_t address = 0; address < result.instructions.size(); ++address) {
        const uint8_t value = program[address];
        result.instructions[address] = decode(value, key, address + key.address);
        result.data[address] = decode(value, key, (address ^ 0x1FC0) + key.address + 1);
    }
    return result;
}

} // namespace emu::cps_dash
