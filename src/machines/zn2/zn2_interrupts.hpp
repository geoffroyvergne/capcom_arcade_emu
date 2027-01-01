#pragma once

#include <cstdint>

namespace emu::zn2 {

// Merges the interrupts of the devices into the only interrupt pin of the CPU. A device that
// requests one sets a bit, which stays until the program clears it.
class InterruptController {
public:
    enum class Source : uint8_t {
        VBlank = 0,
        Gpu = 1,
        Dma = 3,
        Timer0 = 4,
        Timer1 = 5,
        Timer2 = 6,
        Serial = 7,
        Spu = 9,
    };

    void reset() { *this = {}; }

    void request(Source source) { status_ |= bit(source); }
    // For the devices that keep a line active: only its rise counts.
    void setLine(Source source, bool isActive) {
        const uint32_t lines = isActive ? lines_ | bit(source) : lines_ & ~bit(source);
        status_ |= lines & ~lines_;
        lines_ = lines;
    }

    uint32_t status() const { return status_; }
    uint32_t mask() const { return mask_; }
    void acknowledge(uint32_t kept) { status_ &= kept; } // bits at 0 are cleared
    void setMask(uint32_t mask) { mask_ = mask & kAll; }

    bool isActive() const { return (status_ & mask_) != 0; }

private:
    static constexpr uint32_t kAll = 0x7FF;
    static constexpr uint32_t bit(Source source) { return 1U << static_cast<uint32_t>(source); }

    uint32_t status_ = 0;
    uint32_t mask_ = 0;
    uint32_t lines_ = 0;
};

} // namespace emu::zn2
