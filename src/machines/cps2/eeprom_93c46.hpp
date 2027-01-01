#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace emu::cps2 {

// 93C46 serial EEPROM, 64 words of 16 bits or 128 bytes, where CPS-2 games keep their settings
// instead of using DIP switches. Writes complete at once: the chip is never busy.
class Eeprom93c46 {
public:
    static constexpr uint32_t kWords = 64;

    // A pin of the chip selects the size of the words.
    explicit Eeprom93c46(bool isByteWide = false) : isByteWide_(isByteWide) {
        words_.fill(0xFFFF);
    }

    // Power-on state of the serial interface. The content is kept.
    void reset();

    // Levels of the input pins.
    void setPins(bool chipSelect, bool clock, bool dataIn);
    // Level of the data output pin.
    bool dataOut() const { return state_ != State::Reading || (shift_ & 0x10000) != 0; }

    std::span<const uint16_t> words() const {
        return std::span(words_).first(isByteWide_ ? 2 * kWords : kWords);
    }

private:
    enum class State : uint8_t { Idle, WaitingForStart, Command, Reading, Data, Done };

    void clockIn(bool bit);
    void execute();
    void store();

    bool isByteWide_;
    std::array<uint16_t, 2 * kWords> words_{};
    State state_ = State::Idle;
    bool chipSelect_ = false;
    bool clock_ = false;
    bool isLocked_ = true;
    uint32_t bitCount_ = 0;
    uint32_t shift_ = 0;   // when reading, bit 16 is the output
    uint32_t command_ = 0; // 2 bits of opcode, 6 or 7 bits of address
};

} // namespace emu::cps2
