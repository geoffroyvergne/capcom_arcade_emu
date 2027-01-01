#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace emu::zn2 {

// The 7 DMA channels of the CPU chip, which copy words between the main RAM and a device
// while the program runs. Channels 0-1 are for the video decoder, 2 for the GPU, 3 for the
// CD-ROM, 4 for the SPU, 5 for an expansion, and 6 fills the RAM with an empty list of GPU
// commands.
//
// A block is copied at once when the transfer starts, but the program sees it as busy for the
// time it takes. Lists of commands are read a part at a time, because games can make endless
// ones and stop them later.
class Dma {
public:
    static constexpr std::size_t kChannels = 7;
    static constexpr uint32_t kNever = ~0U;

    class Devices {
    public:
        virtual ~Devices() = default;
        virtual uint32_t readDevice(std::size_t channel) = 0;
        virtual void writeDevice(std::size_t channel, uint32_t word) = 0;

    protected:
        Devices() = default;
        Devices(const Devices&) = default;
        Devices& operator=(const Devices&) = default;
    };

    // `ram` is little-endian and its size is a power of 2. Both must outlive this object.
    Dma(std::span<uint8_t> ram, Devices& devices) : ram_(ram), devices_(devices) { reset(); }

    void reset();

    // `offset` is relative to $1F801080 and a multiple of 4.
    uint32_t read(uint32_t offset) const;
    void write(uint32_t offset, uint32_t value);

    void run(uint32_t clocks);
    // Clocks before the end of the first transfer, or kNever.
    uint32_t clocksToEvent() const;

    bool interruptRequested() const;

private:
    struct Channel {
        uint32_t address = 0;
        uint32_t blocks = 0; // size and count
        uint32_t control = 0;
        uint32_t clocksLeft = 0; // 0: idle
    };

    uint32_t readRam(uint32_t address) const;
    void writeRam(uint32_t address, uint32_t value);

    void startReadyChannels();
    void start(std::size_t index);
    void copyBlock(std::size_t index);
    void clearList(Channel& channel);
    void sendList(std::size_t index);
    void finish(std::size_t index);

    std::span<uint8_t> ram_;
    Devices& devices_;
    std::array<Channel, kChannels> channels_{};
    uint32_t priorities_ = 0;
    uint32_t interrupts_ = 0;
};

} // namespace emu::zn2
