#pragma once

#include "machines/cps1/cps1_game.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace emu::cps1 {

// Byte offsets of the CPS-A registers. The base registers hold bits 8-23 of an address in
// graphics RAM.
enum class CpsA : uint8_t {
    ObjectBase = 0x00, // CPS-1 only
    Scroll1Base = 0x02,
    Scroll2Base = 0x04,
    Scroll3Base = 0x06,
    RowScrollBase = 0x08,
    PaletteBase = 0x0A,
    Scroll1X = 0x0C,
    Scroll1Y = 0x0E,
    Scroll2X = 0x10,
    Scroll2Y = 0x12,
    Scroll3X = 0x14,
    Scroll3Y = 0x16,
    Stars1X = 0x18,
    Stars1Y = 0x1A,
    Stars2X = 0x1C,
    Stars2Y = 0x1E,
    RowScrollOffset = 0x20,
    VideoControl = 0x22,
};

// The registers of the CPS-A and CPS-B chips and the graphics RAM, which the 68000 writes
// and the video reads. The CPS-1 and CPS-2 boards have the same chips.
class VideoRegisters {
public:
    static constexpr uint32_t kGfxRamSize = 0x30000;
    static constexpr uint32_t kBankSize = 0x40; // bytes of registers in each chip

    explicit VideoRegisters(const CpsBLayout& layout) : layout_(layout) {}

    void reset();

    const CpsBLayout& layout() const { return layout_; }
    uint16_t cpsA(CpsA reg) const { return cpsA_[static_cast<std::size_t>(reg) / 2]; }
    uint16_t cpsB(uint8_t offset) const { return cpsB_.at(offset / 2U); }

    // Accesses by the 68000, at a byte offset in the chip. `mask` selects the byte lanes.
    void writeCpsA(uint32_t offset, uint16_t value, uint16_t mask);
    void writeCpsB(uint32_t offset, uint16_t value, uint16_t mask);
    // The chip ID and the multiplier; nothing for the other registers, write only.
    std::optional<uint16_t> readCpsB(uint32_t offset) const;

    // Called after each write to the palette base register.
    void setPaletteBaseWritten(std::function<void()> callback) {
        paletteBaseWritten_ = std::move(callback);
    }

    // Stored big-endian, as the 68000 sees it.
    std::span<uint8_t> gfxRam() { return gfxRam_; }
    std::span<const uint8_t> gfxRam() const { return gfxRam_; }

    // For debugging.
    static std::string cpsAName(uint32_t offset);
    std::string cpsBName(uint32_t offset) const;

private:
    CpsBLayout layout_;
    std::function<void()> paletteBaseWritten_;
    std::array<uint8_t, kGfxRamSize> gfxRam_{};
    std::array<uint16_t, kBankSize / 2> cpsA_{};
    std::array<uint16_t, kBankSize / 2> cpsB_{};
};

} // namespace emu::cps1
