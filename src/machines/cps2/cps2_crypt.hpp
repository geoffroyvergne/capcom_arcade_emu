#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace emu::cps2 {

// A CPS-2 board encrypts the instructions of the 68000, not its data: both are in the same
// ROM, and the CPU module only decrypts the words fetched as program. A game therefore needs
// two copies of its ROM, the original for data and a decrypted one for instructions.

// Content of a MAME .key file, dumped from the battery-backed RAM of the board.
struct CryptKey {
    static constexpr std::size_t kFileSize = 20;

    std::array<uint32_t, 2> master{};
    // Range of encrypted words, as word indexes (address / 2), both included.
    uint32_t firstWord = 0;
    uint32_t lastWord = 0;
};

// Throws std::invalid_argument if `file` does not have the size of a key.
CryptKey parseKey(std::span<const uint8_t> file);

// Returns the ROM as the CPU sees it when it fetches instructions. `program` is
// big-endian. Throws std::invalid_argument if its size is odd.
std::vector<uint8_t> decryptProgram(std::span<const uint8_t> program, const CryptKey& key);

} // namespace emu::cps2
