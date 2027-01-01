#pragma once

#include "common/byte_bus.hpp"
#include "cpu/z80/z80.hpp"
#include "machines/cps1/cps1_bus.hpp"
#include "machines/cps1/msm6295.hpp"
#include "machines/cps1/resampler.hpp"
#include "machines/cps1/ym2151.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace emu::cps1 {

// Sound half of a CPS-1 board: a Z80 that receives commands from the 68000 through two
// latches, and plays them on a YM2151 and an MSM6295. Address space of the Z80:
//   $0000-$7FFF  program ROM
//   $8000-$BFFF  16 KB bank of the ROM
//   $D000-$D7FF  RAM
//   $F000-$F001  YM2151 address, data / status
//   $F002        MSM6295
//   $F004        ROM bank (bit 0)
//   $F006        MSM6295 pin 7 (bit 0)
//   $F008        sound command latch
//   $F00A        sound fade latch
class Sound final : private ByteBus {
public:
    static constexpr uint32_t kClockHz = 3'579'545; // Z80 and YM2151
    static constexpr uint32_t kSampleRate = 44'100;

    // `program` is laid out as in MAME: 32 KB at 0, then the banks from $10000. If it is
    // empty the Z80 does not run. The latches are read from `mainBus`.
    Sound(std::vector<uint8_t> program, std::vector<uint8_t> samples, const Bus& mainBus);

    // The CPU and the sample player keep references into this object.
    Sound(const Sound&) = delete;
    Sound& operator=(const Sound&) = delete;

    void reset();

    // Runs for `clocks` Z80 cycles. An instruction that ends late shortens the next call.
    void run(uint32_t clocks);

    // Interleaved stereo generated since the last clearSamples(). The board has a single
    // mono output, so both channels are equal. If nobody clears it, the excess is lost.
    std::span<const int16_t> samples() const { return std::span(output_).first(outputSize_); }
    void clearSamples() { outputSize_ = 0; }

    const Z80& cpu() const { return cpu_; }
    std::span<const uint8_t> ram() const { return ram_; }

private:
    static constexpr uint32_t kFixedRomSize = 0x8000;
    static constexpr uint32_t kBankBase = 0x10000;
    static constexpr uint32_t kBankSize = 0x4000;
    static constexpr uint32_t kMsm6295ClockHz = 1'000'000;
    static constexpr std::size_t kMaxFrames = 1024; // more than one video frame

    uint8_t read8(uint32_t address) override;
    void write8(uint32_t address, uint8_t value) override;

    uint8_t romByte(uint32_t offset) const {
        return offset < program_.size() ? program_[offset] : uint8_t{0xFF};
    }
    void advanceChips(uint32_t clocks);
    void mixSample();

    std::vector<uint8_t> program_;
    std::vector<uint8_t> sampleRom_;
    const Bus& mainBus_;
    UnusedBus io_;

    Z80 cpu_;
    Ym2151 fm_;
    Msm6295 adpcm_;
    Resampler resampler_;

    std::array<uint8_t, 0x800> ram_{};
    uint32_t bank_ = 0;
    uint32_t lateClocks_ = 0;     // already run on behalf of the next call
    uint64_t adpcmProgress_ = 0;  // towards the next MSM6295 sample
    int32_t adpcmOutput_ = 0;

    std::array<int16_t, kMaxFrames * 2> output_{};
    std::size_t outputSize_ = 0;
};

} // namespace emu::cps1
