#include "machines/cps2/cps2_crypt.hpp"

#include "machines/cps2/cps2_crypt_tables.hpp"

#include <algorithm>
#include <stdexcept>

// The cipher, with E the encrypted word, A the low 16 bits of its word address and K the
// 64-bit master key, is
//     D = network2(E, K ^ expand(network1(A, K)))
// where both networks are 4-round Feistel networks with different S-boxes.
namespace emu::cps2 {
namespace {

using namespace crypt_tables;

constexpr uint32_t bitOf(uint32_t value, uint32_t bit) {
    return (value >> bit) & 1U;
}

// S-box with the bits of its input and output already in place.
struct FastSBox {
    std::array<uint8_t, 256> input{};
    std::array<uint8_t, 64> output{};
};
using Network = std::array<std::array<FastSBox, 4>, 4>;
using RoundKeys = std::array<uint32_t, 4>; // 24 bits each, 6 per S-box

constexpr Network prepare(const std::array<Round, 4>& rounds) {
    Network network{};
    for (std::size_t round = 0; round < 4; ++round) {
        for (std::size_t box = 0; box < 4; ++box) {
            const SBox& source = rounds[round][box];
            FastSBox& target = network[round][box];
            for (uint32_t value = 0; value < 256; ++value) {
                uint32_t index = 0;
                for (uint32_t i = 0; i < 6; ++i) {
                    if (source.inputs[i] >= 0) {
                        index |= bitOf(value, static_cast<uint32_t>(source.inputs[i])) << i;
                    }
                }
                target.input[value] = static_cast<uint8_t>(index);
            }
            for (uint32_t i = 0; i < 64; ++i) {
                target.output[i] =
                    static_cast<uint8_t>((bitOf(source.table[i], 0) << source.outputs[0]) |
                                         (bitOf(source.table[i], 1) << source.outputs[1]));
            }
        }
    }
    return network;
}

constexpr Network kAddressNetwork = prepare(kNetwork1);
constexpr Network kDataNetwork = prepare(kNetwork2);

uint32_t substitute(const std::array<FastSBox, 4>& boxes, uint32_t value, uint32_t key) {
    uint32_t result = 0;
    for (const FastSBox& box : boxes) {
        result |= box.output[box.input[value] ^ (key & 0x3F)];
        key >>= 6;
    }
    return result;
}

uint32_t gather(uint32_t value, const std::array<uint8_t, 8>& bits) {
    uint32_t result = 0;
    for (uint32_t i = 0; i < 8; ++i) {
        result |= bitOf(value, bits[i]) << i;
    }
    return result;
}

uint32_t scatter(uint32_t value, const std::array<uint8_t, 8>& bits) {
    uint32_t result = 0;
    for (uint32_t i = 0; i < 8; ++i) {
        result |= bitOf(value, i) << bits[i];
    }
    return result;
}

uint16_t feistel(const Network& network, const RoundKeys& keys, uint32_t value,
                 const std::array<uint8_t, 8>& leftBits, const std::array<uint8_t, 8>& rightBits) {
    uint32_t left = gather(value, leftBits);
    uint32_t right = gather(value, rightBits);
    left ^= substitute(network[0], right, keys[0]);
    right ^= substitute(network[1], left, keys[1]);
    left ^= substitute(network[2], right, keys[2]);
    right ^= substitute(network[3], left, keys[3]);
    // The halves are exchanged.
    return static_cast<uint16_t>(scatter(left, rightBits) | scatter(right, leftBits));
}

RoundKeys expandKey(const std::array<uint32_t, 2>& key, const std::array<uint8_t, 96>& bits) {
    RoundKeys keys{};
    for (std::size_t i = 0; i < bits.size(); ++i) {
        keys[i / 24] |= bitOf(key[bits[i] / 32], bits[i] % 32) << (i % 24);
    }
    return keys;
}

// S-boxes with fewer than 6 data inputs use some key bits twice.
struct ExtraBit {
    uint8_t round;
    uint8_t from;
    uint8_t to;
};
constexpr ExtraBit kNetwork1Extra[] = {{0, 1, 4},  {0, 2, 5}, {0, 8, 11}, {1, 0, 5},
                                       {1, 8, 11}, {2, 1, 5}, {2, 8, 11}};
constexpr ExtraBit kNetwork2Extra[] = {{0, 0, 5}, {0, 6, 11}, {1, 0, 5}, {1, 1, 4},
                                       {2, 2, 5}, {2, 3, 4},  {2, 7, 11}, {3, 1, 5}};

void addExtraBits(RoundKeys& keys, std::span<const ExtraBit> extraBits) {
    for (const ExtraBit& extra : extraBits) {
        keys[extra.round] ^= bitOf(keys[extra.round], extra.from) << extra.to;
    }
}

} // namespace

CryptKey parseKey(std::span<const uint8_t> file) {
    if (file.size() != CryptKey::kFileSize) {
        throw std::invalid_argument("A CPS-2 key has 20 bytes");
    }
    // The file holds the bits in the order they are shifted into the board.
    constexpr uint32_t kBits = CryptKey::kFileSize * 8;
    std::array<uint16_t, kBits / 16> words{};
    for (uint32_t i = 0; i < kBits; ++i) {
        const uint32_t bit = (2 * kBits - 3 - i) % kBits;
        if (bitOf(file[bit / 8], 7 - bit % 8) != 0) {
            words[i / 16] = static_cast<uint16_t>(words[i / 16] | (0x8000U >> (i % 16)));
        }
    }

    CryptKey key;
    key.master = {(uint32_t{words[0]} << 16) | words[1], (uint32_t{words[2]} << 16) | words[3]};
    // Words 4-6 are the instruction that keeps the decryption running, and are not needed.
    const uint32_t range = words[9];
    if (range == 0xFFFF) { // dead battery: the ROM of such a board is not encrypted
        key.firstWord = 0xFF0000 / 2;
        key.lastWord = 0xFFFFFF / 2;
    } else {
        key.lastWord = (((~range & 0x3FF) << 14 | 0x3FFF) + 1) / 2;
    }
    return key;
}

std::vector<uint8_t> decryptProgram(std::span<const uint8_t> program, const CryptKey& key) {
    if (program.size() % 2 != 0) {
        throw std::invalid_argument("The size of a 68000 program must be even");
    }
    std::vector<uint8_t> result(program.begin(), program.end());

    RoundKeys addressKeys = expandKey(key.master, kNetwork1Key);
    addExtraBits(addressKeys, kNetwork1Extra);

    const std::size_t words = program.size() / 2;
    for (uint32_t low = 0; low < std::min<std::size_t>(words, 0x10000); ++low) {
        const uint32_t seed =
            feistel(kAddressNetwork, addressKeys, low, kNetwork1Left, kNetwork1Right);
        std::array<uint32_t, 2> dataKey = key.master;
        for (uint32_t i = 0; i < kAddressKey.size(); ++i) {
            dataKey[i / 32] ^= bitOf(seed, kAddressKey[i]) << (i % 32);
        }
        RoundKeys dataKeys = expandKey(dataKey, kNetwork2Key);
        addExtraBits(dataKeys, kNetwork2Extra);

        // Words 128 KB apart have the same key.
        for (std::size_t word = low; word < words; word += 0x10000) {
            if (word < key.firstWord || word > key.lastWord) {
                continue;
            }
            const uint32_t encrypted = (uint32_t{program[word * 2]} << 8) | program[word * 2 + 1];
            const uint16_t plain =
                feistel(kDataNetwork, dataKeys, encrypted, kNetwork2Left, kNetwork2Right);
            result[word * 2] = static_cast<uint8_t>(plain >> 8);
            result[word * 2 + 1] = static_cast<uint8_t>(plain);
        }
    }
    return result;
}

} // namespace emu::cps2
