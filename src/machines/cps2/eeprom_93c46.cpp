#include "machines/cps2/eeprom_93c46.hpp"

namespace emu::cps2 {
namespace {

// Commands, after the start bit, with 6 bits of address. The first four have no address, but
// its upper bits tell them apart.
constexpr uint32_t kLock = 0x00;
constexpr uint32_t kWriteAll = 0x10;
constexpr uint32_t kEraseAll = 0x20;
constexpr uint32_t kUnlock = 0x30;
constexpr uint32_t kWrite = 0x40;
constexpr uint32_t kRead = 0x80;
constexpr uint32_t kErase = 0xC0;

constexpr uint32_t opcodeOf(uint32_t command) {
    return command < kWrite ? command & 0xF0 : command & 0xC0;
}

} // namespace

void Eeprom93c46::reset() {
    state_ = State::Idle;
    chipSelect_ = false;
    clock_ = false;
    isLocked_ = true;
    bitCount_ = 0;
    shift_ = 0;
    command_ = 0;
}

void Eeprom93c46::setPins(bool chipSelect, bool clock, bool dataIn) {
    // A clock edge that comes with a change of chip select belongs to the old level.
    if (clock && !clock_) {
        clockIn(dataIn);
    }
    clock_ = clock;
    if (chipSelect != chipSelect_) {
        state_ = chipSelect ? State::WaitingForStart : State::Idle;
        chipSelect_ = chipSelect;
    }
}

void Eeprom93c46::clockIn(bool bit) {
    switch (state_) {
    case State::Idle:
    case State::Done:
        break;
    case State::WaitingForStart:
        if (bit) {
            state_ = State::Command;
            bitCount_ = 0;
            command_ = 0;
        }
        break;
    case State::Command:
        command_ = (command_ << 1) | (bit ? 1U : 0U);
        if (++bitCount_ == (isByteWide_ ? 9U : 8U)) {
            execute();
        }
        break;
    case State::Reading:
        shift_ = (shift_ << 1) | 1U; // ones after the last bit
        break;
    case State::Data:
        shift_ = (shift_ << 1) | (bit ? 1U : 0U);
        if (++bitCount_ == (isByteWide_ ? 8U : 16U)) {
            store();
        }
        break;
    }
}

void Eeprom93c46::execute() {
    bitCount_ = 0;
    shift_ = 0;
    switch (opcodeOf(isByteWide_ ? command_ >> 1 : command_)) {
    case kRead:
        shift_ = words_[command_ % words().size()]; // preceded by a 0 bit
        if (isByteWide_) {
            shift_ = ((shift_ & 0xFF) << 8) | 0xFF;
        }
        state_ = State::Reading;
        break;
    case kWrite:
    case kWriteAll:
        state_ = State::Data;
        break;
    case kErase:
    case kEraseAll:
        shift_ = 0xFFFF;
        store();
        break;
    case kLock:
        isLocked_ = true;
        state_ = State::Done;
        break;
    case kUnlock:
        isLocked_ = false;
        state_ = State::Done;
        break;
    default:
        break;
    }
}

void Eeprom93c46::store() {
    state_ = State::Done;
    if (isLocked_) {
        return;
    }
    const auto value = static_cast<uint16_t>(shift_);
    if ((isByteWide_ ? command_ >> 1 : command_) < kWrite) {
        words_.fill(value);
    } else {
        words_[command_ % words().size()] = value;
    }
}

} // namespace emu::cps2
