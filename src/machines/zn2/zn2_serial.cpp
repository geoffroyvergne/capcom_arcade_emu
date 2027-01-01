#include "machines/zn2/zn2_serial.hpp"

#include <algorithm>

namespace emu::zn2 {
namespace {

// Status bits.
constexpr uint32_t kCanSend = 1U << 0;
constexpr uint32_t kReceived = 1U << 1;
constexpr uint32_t kAllSent = 1U << 2;
constexpr uint32_t kOverrun = 1U << 4;
constexpr uint32_t kDeviceReady = 1U << 7;
constexpr uint32_t kInterrupt = 1U << 9;

// Control bits.
constexpr uint16_t kEnableSend = 1U << 0;
constexpr uint16_t kAcknowledge = 1U << 4;
constexpr uint16_t kReset = 1U << 6;
constexpr uint16_t kInterruptOnSend = 1U << 10;
constexpr uint16_t kInterruptOnReceive = 1U << 11;
constexpr uint16_t kInterruptOnReady = 1U << 12;

} // namespace

SecurityChip::SecurityChip(const Key& key) {
    // Shift register with one feedback.
    const auto shift = [](uint8_t value) {
        const uint32_t low = ((value >> 7) ^ (value >> 6)) & 1U;
        return static_cast<uint8_t>((uint32_t{value} << 1) | low);
    };
    // The key is the first matrix, and each one is made from the previous one.
    matrices_[0] = key;
    for (std::size_t n = 1; n < matrices_.size(); ++n) {
        const Matrix& previous = matrices_[n - 1];
        for (std::size_t bit = 0; bit < 8; ++bit) {
            matrices_[n][bit] = shift(previous[(bit + 7) % 8]);
        }
        matrices_[n][7] = static_cast<uint8_t>(matrices_[n][7] ^ matrices_[n][0]);
    }
}

void SecurityChip::reset() {
    state_ = 0;
    isSelected_ = false;
}

void SecurityChip::select(bool isSelected) {
    if (isSelected && !isSelected_) {
        state_ = 0xFC;
    }
    isSelected_ = isSelected;
}

uint8_t SecurityChip::apply(const Matrix& matrix, uint8_t state) {
    uint8_t result = 0;
    for (std::size_t bit = 0; bit < matrix.size(); ++bit) {
        if ((state >> bit & 1) != 0) {
            result ^= matrix[bit];
        }
    }
    return result;
}

uint8_t SecurityChip::exchange(uint8_t value) {
    if (!isSelected_) {
        return 0xFF;
    }
    constexpr Matrix kStart{0xFF, 0xFE, 0xFC, 0xF8, 0xF0, 0xE0, 0xC0, 0x7F};
    state_ = apply(kStart, state_);
    uint8_t answer = 0;
    for (std::size_t bit = 0; bit < 8; ++bit) {
        const uint32_t mask = 1U << bit;
        answer = static_cast<uint8_t>(answer | (state_ & mask));
        if ((value & mask) == 0) {
            state_ = apply(matrices_[bit], state_);
        }
    }
    return answer;
}

void InputController::reset() {
    isAnalog_ = false;
    isTrackball_ = false;
    isSelected_ = false;
    isReady_ = false;
    clocksLeft_ = 0;
    sent_ = 0;
    dataBytes_ = 0;
    firstByte_ = 0;
}

void InputController::select(bool isSelected) {
    if (isSelected == isSelected_) {
        return;
    }
    isSelected_ = isSelected;
    isReady_ = false;
    sent_ = 0;
    clocksLeft_ = isSelected ? delay_ : 0;
}

void InputController::run(uint32_t clocks) {
    if (clocksLeft_ == 0) {
        return;
    }
    if (clocksLeft_ > clocks) {
        clocksLeft_ -= clocks;
        return;
    }
    clocksLeft_ = 0;
    isReady_ = !isReady_;
    if (!isReady_) {
        return;
    }
    clocksLeft_ = pulse_;
    if (sent_ == 0) {
        dataBytes_ = isAnalog_ ? 8 : isTrackball_ ? 6 : 1;
        firstByte_ = static_cast<uint8_t>((dataBytes_ << 4) | (switches_ & 0x0F));
    }
}

uint8_t InputController::exchange() {
    if (!isSelected_) {
        return 0xFF;
    }
    const uint32_t number = sent_++;
    if (number < dataBytes_) {
        clocksLeft_ = delay_;
        isReady_ = false;
    }
    if (number == 0) {
        return firstByte_;
    }
    return number <= dataBytes_ && isAnalog_ ? 0xFF : 0x00; // nothing is connected
}

void SerialPort::reset() {
    board_.reset();
    game_.reset();
    inputs_.reset();
    selection_ = 0;
    isInputSelected_ = false;
    mode_ = 0;
    control_ = 0;
    baud_ = 0;
    waiting_ = 0;
    hasWaiting_ = false;
    sending_ = 0;
    clocksLeft_ = 0;
    received_ = 0xFF;
    hasReceived_ = false;
    hasOverrun_ = false;
    wasReady_ = false;
    hasInterrupt_ = false;
}

void SerialPort::selectDevices(uint8_t value) {
    selection_ = value;
    board_.select((value & 0x04) == 0);
    game_.select((value & 0x08) == 0);
    inputs_.setAnalog((value & 0x10) != 0);
    inputs_.setTrackball((value & 0x20) != 0);
    isInputSelected_ = (value & 0x8C) == 0x8C;
    inputs_.select(isInputSelected_);
    updateReady();
}

uint16_t SerialPort::read(uint32_t offset) {
    switch (offset) {
    case 0x0: {
        const uint8_t value = received_;
        hasReceived_ = false;
        received_ = 0xFF;
        return value;
    }
    case 0x4: {
        uint32_t status = 0;
        const auto set = [&](uint32_t bit, bool isSet) { status |= isSet ? bit : 0; };
        set(kCanSend, !hasWaiting_);
        set(kReceived, hasReceived_);
        set(kAllSent, !hasWaiting_ && clocksLeft_ == 0);
        set(kOverrun, hasOverrun_);
        set(kDeviceReady, inputs_.isReady());
        set(kInterrupt, hasInterrupt_);
        return static_cast<uint16_t>(status);
    }
    case 0x8: return mode_;
    case 0xA: return control_;
    case 0xE: return baud_;
    default: return 0;
    }
}

void SerialPort::write(uint32_t offset, uint16_t value) {
    switch (offset) {
    case 0x0:
        waiting_ = static_cast<uint8_t>(value);
        hasWaiting_ = true;
        startByte();
        break;
    case 0x8:
        mode_ = value;
        startByte();
        break;
    case 0xA:
        control_ = value & static_cast<uint16_t>(~(kAcknowledge | kReset));
        if ((value & kReset) != 0) {
            hasWaiting_ = false;
            clocksLeft_ = 0;
            hasReceived_ = false;
        }
        if ((value & (kReset | kAcknowledge)) != 0) {
            hasOverrun_ = false;
            hasInterrupt_ = false;
        }
        startByte();
        break;
    case 0xE:
        baud_ = value;
        startByte();
        break;
    default: break;
    }
}

void SerialPort::startByte() {
    constexpr std::array<uint32_t, 4> kFactors{0, 1, 16, 64};
    const uint32_t clocks = 8 * baud_ * kFactors[mode_ & 3];
    if (clocks != 0 && clocksLeft_ == 0 && hasWaiting_ && (control_ & kEnableSend) != 0) {
        sending_ = waiting_;
        hasWaiting_ = false;
        clocksLeft_ = clocks;
    }
}

void SerialPort::finishByte() {
    // The outputs are wired together, and a device that is not selected leaves them at 1.
    const auto answer = static_cast<uint8_t>(board_.exchange(sending_) &
                                             game_.exchange(sending_) & inputs_.exchange());
    if (hasReceived_) {
        hasOverrun_ = true;
    } else {
        received_ = answer;
        hasReceived_ = true;
    }
    if ((control_ & (kInterruptOnSend | kInterruptOnReceive)) != 0) {
        hasInterrupt_ = true;
    }
    startByte();
}

void SerialPort::updateReady() {
    const bool isReady = inputs_.isReady();
    if (isReady && !wasReady_ && (control_ & kInterruptOnReady) != 0) {
        hasInterrupt_ = true;
    }
    wasReady_ = isReady;
}

void SerialPort::run(uint32_t clocks) {
    inputs_.run(clocks);
    if (clocksLeft_ != 0) {
        if (clocksLeft_ > clocks) {
            clocksLeft_ -= clocks;
        } else {
            clocksLeft_ = 0;
            finishByte();
        }
    }
    updateReady();
}

uint32_t SerialPort::clocksToEvent() const {
    const uint32_t own = clocksLeft_ == 0 ? kNever : clocksLeft_;
    return std::min(own, inputs_.clocksToEvent());
}

} // namespace emu::zn2
