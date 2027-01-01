#include "machines/cps1/msm6295.hpp"

#include <algorithm>
#include <cstddef>

namespace emu::cps1 {
namespace {

// 16 x 1.1^n
constexpr std::array<int32_t, 49> kStepSizes{
    16,  17,  19,  21,  23,  25,  28,  31,  34,  37,  41,  45,   50,   55,   60,   66,  73,
    80,  88,  97,  107, 118, 130, 143, 157, 173, 190, 209, 230,  253,  279,  307,  337, 371,
    408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552};
constexpr std::array<int32_t, 8> kStepChanges{-1, -1, -1, -1, 2, 4, 6, 8};

// Steps of about 3 dB. The other values are silent.
constexpr std::array<int32_t, 16> kVolumes{32, 22, 16, 11, 8, 6, 4, 3, 2};

} // namespace

void Msm6295::reset() {
    voices_ = {};
    hasPhrase_ = false;
}

// Playing takes two bytes: $80 + phrase, then the voice (bits 4-7) and its attenuation.
// A single byte under $80 stops the voices of bits 3-6.
void Msm6295::write(uint8_t command) {
    if (hasPhrase_) {
        hasPhrase_ = false;
        for (uint32_t i = 0; i < kVoices; ++i) {
            if (((command >> (4 + i)) & 1) != 0 && !voices_[i].isPlaying) {
                start(voices_[i], phrase_, command & 0x0F);
            }
        }
    } else if ((command & 0x80) != 0) {
        phrase_ = command & 0x7F;
        hasPhrase_ = true;
    } else {
        for (uint32_t i = 0; i < kVoices; ++i) {
            if (((command >> (3 + i)) & 1) != 0) {
                voices_[i].isPlaying = false;
            }
        }
    }
}

uint32_t Msm6295::romAddress(uint32_t address) const {
    const uint32_t value = (uint32_t{romByte(address)} << 16) |
                           (uint32_t{romByte(address + 1)} << 8) | romByte(address + 2);
    return value & (kRomSize - 1);
}

void Msm6295::start(Voice& voice, uint8_t phrase, uint8_t attenuation) const {
    const uint32_t first = romAddress(phrase * 8U);
    const uint32_t last = romAddress(phrase * 8U + 3);
    if (first >= last) {
        return; // empty entry
    }
    voice = {};
    voice.isPlaying = true;
    voice.position = first * 2;
    voice.end = (last + 1) * 2;
    voice.volume = kVolumes[attenuation];
}

uint8_t Msm6295::readStatus() const {
    uint32_t status = 0xF0;
    for (uint32_t i = 0; i < kVoices; ++i) {
        status |= voices_[i].isPlaying ? 1U << i : 0U;
    }
    return static_cast<uint8_t>(status);
}

int32_t Msm6295::clockSample() {
    int32_t sum = 0;
    for (Voice& voice : voices_) {
        if (!voice.isPlaying) {
            continue;
        }
        const uint32_t data = romByte(voice.position / 2);
        const uint32_t code = voice.position % 2 == 0 ? data >> 4 : data & 0x0F;

        // Bit 3 is the sign, the others are a fraction of the step size.
        const int32_t size = kStepSizes[static_cast<std::size_t>(voice.step)];
        int32_t change = size / 8;
        change += (code & 4) != 0 ? size : 0;
        change += (code & 2) != 0 ? size / 2 : 0;
        change += (code & 1) != 0 ? size / 4 : 0;
        voice.signal += (code & 8) != 0 ? -change : change;
        voice.signal = std::clamp(voice.signal, -2048, 2047);
        voice.step = std::clamp(voice.step + kStepChanges[code & 7], 0,
                                static_cast<int32_t>(kStepSizes.size()) - 1);

        sum += voice.signal * voice.volume / 32;
        voice.isPlaying = ++voice.position < voice.end;
    }
    return sum;
}

} // namespace emu::cps1
