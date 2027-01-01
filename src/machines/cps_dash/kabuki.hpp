#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace emu::cps_dash {

// The "Kabuki" is a Z80 with a decryption circuit: a byte of ROM has a different value when
// it is read as an instruction and as data. Both depend on its address and on a key.
struct KabukiKey {
    uint32_t swap1 = 0;
    uint32_t swap2 = 0;
    uint16_t address = 0;
    uint8_t exclusiveOr = 0;
};

// Keys are numbered as in cps1::Game::soundKey. Throws std::invalid_argument if unknown.
const KabukiKey& kabukiKey(uint32_t number);

struct KabukiProgram {
    std::vector<uint8_t> instructions; // the encrypted part only
    std::vector<uint8_t> data;         // the whole ROM
};

// Only the first 32 KB are encrypted; the banks are not.
KabukiProgram decryptKabuki(std::span<const uint8_t> program, const KabukiKey& key);

} // namespace emu::cps_dash
