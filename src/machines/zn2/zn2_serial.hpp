#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace emu::zn2 {

// CAT702, the chip that proves that a board and its game are genuine. It answers each byte
// with another one, that depends on the previous ones and on an 8-byte key.
class SecurityChip {
public:
    static constexpr std::size_t kKeySize = 8;
    using Key = std::array<uint8_t, kKeySize>;

    explicit SecurityChip(const Key& key);

    void reset();
    void select(bool isSelected); // starts from the same state each time
    // Both chips answer at once: $FF when not selected.
    uint8_t exchange(uint8_t value);

private:
    using Matrix = std::array<uint8_t, 8>; // what each bit of the state becomes

    static uint8_t apply(const Matrix& matrix, uint8_t state);

    std::array<Matrix, 8> matrices_{}; // one per bit of the byte received
    uint8_t state_ = 0;
    bool isSelected_ = false;
};

// Microcontroller that reads the DIP switches (and analog controls, on other boards). It
// signals when it is ready for each byte.
class InputController {
public:
    static constexpr uint32_t kNever = ~0U;

    explicit InputController(uint32_t clockHz)
        : delay_(clockHz / 1'000'000 * 50), pulse_(clockHz / 1'000'000 * 5) {}

    void reset();
    // Closed switches read 0. Only bits 0-3 exist.
    void setSwitches(uint8_t switches) { switches_ = switches; }
    void setAnalog(bool isAnalog) { isAnalog_ = isAnalog; }
    void setTrackball(bool isTrackball) { isTrackball_ = isTrackball; }

    void select(bool isSelected);
    uint8_t exchange();
    bool isReady() const { return isReady_; } // the DSR line

    void run(uint32_t clocks);
    uint32_t clocksToEvent() const { return clocksLeft_ == 0 ? kNever : clocksLeft_; }

private:
    uint32_t delay_;
    uint32_t pulse_;
    uint8_t switches_ = 0x0F;
    bool isAnalog_ = false;
    bool isTrackball_ = false;
    bool isSelected_ = false;
    bool isReady_ = false;
    uint32_t clocksLeft_ = 0;
    uint32_t sent_ = 0;
    uint32_t dataBytes_ = 0; // after the first one
    uint8_t firstByte_ = 0;
};

// Serial port 0 of the CPU chip, with the devices of the ZN-2 on it. On a console it reads the
// controllers.
class SerialPort {
public:
    static constexpr uint32_t kNever = ~0U;

    SerialPort(uint32_t clockHz, const SecurityChip::Key& boardKey,
               const SecurityChip::Key& gameKey)
        : board_(boardKey), game_(gameKey), inputs_(clockHz) {
        reset();
    }

    void reset();

    // `offset` is relative to $1F801040 and even.
    uint16_t read(uint32_t offset);
    void write(uint32_t offset, uint16_t value);

    // Register of the board that chooses the device.
    void selectDevices(uint8_t value);
    uint8_t selection() const { return selection_; }
    void setSwitches(uint8_t switches) { inputs_.setSwitches(switches); }

    void run(uint32_t clocks);
    uint32_t clocksToEvent() const;
    bool interruptRequested() const { return hasInterrupt_; }

private:
    void startByte();
    void finishByte();
    void updateReady();

    SecurityChip board_;
    SecurityChip game_;
    InputController inputs_;
    uint8_t selection_ = 0;
    bool isInputSelected_ = false;

    uint16_t mode_ = 0;
    uint16_t control_ = 0;
    uint16_t baud_ = 0;
    uint8_t waiting_ = 0; // byte to send next
    bool hasWaiting_ = false;
    uint8_t sending_ = 0;
    uint32_t clocksLeft_ = 0; // 0: not sending
    uint8_t received_ = 0xFF;
    bool hasReceived_ = false;
    bool hasOverrun_ = false;
    bool wasReady_ = false;
    bool hasInterrupt_ = false;
};

} // namespace emu::zn2
