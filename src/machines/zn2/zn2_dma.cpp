#include "machines/zn2/zn2_dma.hpp"

#include <algorithm>

namespace emu::zn2 {
namespace {

// Bits of a channel's control register.
constexpr uint32_t kFromRam = 1U << 0;
constexpr uint32_t kBackwards = 1U << 1;
constexpr uint32_t kBusy = 1U << 24;
constexpr uint32_t kStartNow = 1U << 28;
constexpr uint32_t kControlBits = 0x71770703;

constexpr uint32_t kDefaultPriorities = 0x07654321;
constexpr uint32_t kAddressMask = 0xFFFFFF;
constexpr uint32_t kEndOfList = 0xFFFFFF;

// Interrupt register.
constexpr uint32_t kInterruptBits = 0x00FF803F; // the program can write them
constexpr uint32_t kForced = 1U << 15;
constexpr uint32_t kInterruptEnable = 1U << 23;
constexpr uint32_t kFlags = 0x7F000000;
constexpr uint32_t kActive = 1U << 31;

constexpr std::size_t kSpuChannel = 4;
constexpr std::size_t kClearChannel = 6;
constexpr uint32_t kClearBits = 0x51000000; // others are fixed for this channel

// Words of a list handled in one go.
constexpr uint32_t kListPart = 256;

enum class Mode : uint8_t { Block, Requests, List };

Mode modeOf(uint32_t control) { return static_cast<Mode>(std::min((control >> 9) & 3, 2U)); }

uint32_t countOrMax(uint32_t count) { return count == 0 ? 0x10000 : count; }

} // namespace

void Dma::reset() {
    channels_ = {};
    channels_[kClearChannel].control = kBackwards;
    priorities_ = kDefaultPriorities;
    interrupts_ = 0;
}

uint32_t Dma::readRam(uint32_t address) const {
    const std::size_t at = address & (ram_.size() - 1) & ~std::size_t{3};
    return ram_[at] | (uint32_t{ram_[at + 1]} << 8) | (uint32_t{ram_[at + 2]} << 16) |
           (uint32_t{ram_[at + 3]} << 24);
}

void Dma::writeRam(uint32_t address, uint32_t value) {
    const std::size_t at = address & (ram_.size() - 1) & ~std::size_t{3};
    for (std::size_t i = 0; i < 4; ++i) {
        ram_[at + i] = static_cast<uint8_t>(value >> (8 * i));
    }
}

bool Dma::interruptRequested() const {
    if ((interrupts_ & kForced) != 0) {
        return true;
    }
    const uint32_t enabled = (interrupts_ >> 16) & 0x7F;
    return (interrupts_ & kInterruptEnable) != 0 && ((interrupts_ >> 24) & enabled) != 0;
}

uint32_t Dma::read(uint32_t offset) const {
    const std::size_t index = offset / 16;
    const uint32_t number = offset / 4 % 4;
    if (index >= kChannels) {
        switch (number) {
        case 0: return priorities_;
        case 1: return interrupts_ | (interruptRequested() ? kActive : 0);
        default: return 0;
        }
    }
    const Channel& channel = channels_[index];
    switch (number) {
    case 0: return channel.address;
    case 1: return channel.blocks;
    default: return channel.control;
    }
}

void Dma::write(uint32_t offset, uint32_t value) {
    const std::size_t index = offset / 16;
    const uint32_t number = offset / 4 % 4;
    if (index >= kChannels) {
        if (number == 0) {
            priorities_ = value;
            startReadyChannels();
        } else if (number == 1) {
            // A flag is cleared by writing 1 to it.
            interrupts_ = (value & kInterruptBits) | (interrupts_ & kFlags & ~value);
        }
        return;
    }
    Channel& channel = channels_[index];
    switch (number) {
    case 0: channel.address = value & kAddressMask; break;
    case 1: channel.blocks = value; break;
    default:
        channel.control = index == kClearChannel ? (value & kClearBits) | kBackwards
                                                 : value & kControlBits;
        if ((value & kBusy) == 0) {
            channel.clocksLeft = 0;
        }
        startReadyChannels();
        break;
    }
}

void Dma::startReadyChannels() {
    for (std::size_t index = 0; index < kChannels; ++index) {
        const Channel& channel = channels_[index];
        const bool isEnabled = (priorities_ >> (index * 4 + 3) & 1) != 0;
        // Devices are always ready, except this channel which has none.
        const bool isRequested =
            index != kClearChannel || (channel.control & kStartNow) != 0;
        if (isEnabled && isRequested && (channel.control & kBusy) != 0 &&
            channel.clocksLeft == 0) {
            start(index);
        }
    }
}

void Dma::start(std::size_t index) {
    Channel& channel = channels_[index];
    channel.control &= ~kStartNow;
    if (index == kClearChannel) {
        clearList(channel);
    } else if (modeOf(channel.control) == Mode::List) {
        sendList(index);
    } else {
        copyBlock(index);
    }
}

void Dma::copyBlock(std::size_t index) {
    Channel& channel = channels_[index];
    const bool hasBlocks = modeOf(channel.control) == Mode::Requests;
    const uint32_t size = countOrMax(channel.blocks & 0xFFFF);
    const uint64_t words = hasBlocks ? uint64_t{size} * countOrMax(channel.blocks >> 16) : size;
    const uint32_t step = (channel.control & kBackwards) != 0 ? ~3U : 4U;
    uint32_t address = channel.address;
    // More would only repeat the same words.
    const auto count = static_cast<uint32_t>(std::min<uint64_t>(words, ram_.size() / 4));
    for (uint32_t i = 0; i < count; ++i, address += step) {
        if ((channel.control & kFromRam) != 0) {
            devices_.writeDevice(index, readRam(address));
        } else {
            writeRam(address, devices_.readDevice(index));
        }
    }
    if (hasBlocks) {
        channel.address = address & kAddressMask;
        channel.blocks &= 0xFFFF;
    }
    channel.clocksLeft = index == kSpuChannel ? count * 4 : count;
}

// Every word points to the previous one, and the last one written ends the list.
void Dma::clearList(Channel& channel) {
    const uint32_t count = countOrMax(channel.blocks & 0xFFFF);
    uint32_t address = channel.address;
    for (uint32_t i = 1; i < count; ++i, address -= 4) {
        writeRam(address, (address - 4) & kAddressMask);
    }
    writeRam(address, kEndOfList);
    channel.clocksLeft = count;
}

void Dma::sendList(std::size_t index) {
    Channel& channel = channels_[index];
    uint32_t words = 0;
    while ((channel.address & 0x800000) == 0 && words < kListPart) {
        const uint32_t header = readRam(channel.address);
        const uint32_t size = header >> 24;
        for (uint32_t i = 1; i <= size; ++i) {
            devices_.writeDevice(index, readRam(channel.address + i * 4));
        }
        channel.address = header & kAddressMask;
        words += size + 1;
    }
    channel.clocksLeft = std::max(words, 1U);
}

void Dma::finish(std::size_t index) {
    Channel& channel = channels_[index];
    channel.clocksLeft = 0;
    if (index != kClearChannel && modeOf(channel.control) == Mode::List &&
        (channel.address & 0x800000) == 0) {
        sendList(index);
        return;
    }
    channel.control &= ~kBusy;
    if ((interrupts_ >> (16 + index) & 1) != 0) {
        interrupts_ |= 1U << (24 + index);
    }
}

void Dma::run(uint32_t clocks) {
    for (std::size_t index = 0; index < kChannels; ++index) {
        Channel& channel = channels_[index];
        if (channel.clocksLeft == 0) {
            continue;
        }
        if (channel.clocksLeft > clocks) {
            channel.clocksLeft -= clocks;
        } else {
            finish(index);
        }
    }
}

uint32_t Dma::clocksToEvent() const {
    uint32_t least = kNever;
    for (const Channel& channel : channels_) {
        if (channel.clocksLeft != 0) {
            least = std::min(least, channel.clocksLeft);
        }
    }
    return least;
}

} // namespace emu::zn2
