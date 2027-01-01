#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace emu::cps1 {

// OKI MSM6295: plays 4 voices of 4-bit ADPCM samples from a 256 KB ROM. The ROM starts
// with a table of 128 phrases, 8 bytes each: first and last address on 3 bytes.
class Msm6295 {
public:
    static constexpr uint32_t kRomSize = 0x40000;
    static constexpr uint32_t kVoices = 4;

    // The ROM must outlive this object. Reads past its end give 0.
    explicit Msm6295(std::span<const uint8_t> rom) : rom_(rom) {}

    void reset();

    void write(uint8_t command);
    uint8_t readStatus() const; // bits 0-3: voices playing

    // Pin 7 selects the sample rate.
    void setPin7(bool level) { clocksPerSample_ = level ? 132 : 165; }
    uint32_t clocksPerSample() const { return clocksPerSample_; }

    // Sum of the voices for the next sample. Each one is a signed 12-bit value.
    int32_t clockSample();

private:
    struct Voice {
        bool isPlaying = false;
        uint32_t position = 0; // in 4-bit units
        uint32_t end = 0;
        int32_t volume = 0; // out of 32
        int32_t signal = 0;
        int32_t step = 0;
    };

    uint8_t romByte(uint32_t address) const {
        return address < rom_.size() ? rom_[address] : uint8_t{0};
    }
    uint32_t romAddress(uint32_t address) const;
    void start(Voice& voice, uint8_t phrase, uint8_t attenuation) const;

    std::span<const uint8_t> rom_;
    std::array<Voice, kVoices> voices_{};
    uint8_t phrase_ = 0;
    bool hasPhrase_ = false; // the second byte of a play command is expected
    uint32_t clocksPerSample_ = 132;
};

} // namespace emu::cps1
