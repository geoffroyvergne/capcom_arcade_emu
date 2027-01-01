#pragma once

#include "common/byte_bus.hpp"
#include "cpu/z80/z80.hpp"
#include "machines/cps1/resampler.hpp"
#include "machines/cps2/qsound.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace emu::cps2 {

// Sound half of a CPS-2 board: a Z80 that exchanges messages with the 68000 through shared
// RAM and drives the QSound DSP. Address space of the Z80:
//   $0000-$7FFF  program ROM
//   $8000-$BFFF  16 KB bank of the ROM
//   $C000-$CFFF  RAM shared with the 68000
//   $D000-$D001  DSP data, high and low bytes
//   $D002        DSP register number: writes the data to it
//   $D003        ROM bank (bits 0-3)
//   $D007        DSP status: bit 7 is set when it accepts data
//   $F000-$FFFF  RAM
// The ZN-2 uses the same circuit without the shared RAM: commands arrive at I/O port 0, with
// an NMI.
class SoundBoard final : private ByteBus {
public:
    static constexpr uint32_t kClockHz = 8'000'000;
    static constexpr uint32_t kInterruptPeriod = kClockHz / 250;
    static constexpr uint32_t kRamSize = 0x1000;
    static constexpr uint32_t kSampleRate = 44'100;

    // `program` is laid out as in MAME: 32 KB at 0, then the banks from $10000. If it is
    // empty the Z80 does not run.
    // `instructions` is the program as read by instruction fetches, if it is different.
    explicit SoundBoard(std::vector<uint8_t> program, std::vector<uint8_t> samples = {},
                        std::vector<uint8_t> instructions = {});

    // The CPU and the DSP keep references into this object.
    SoundBoard(const SoundBoard&) = delete;
    SoundBoard& operator=(const SoundBoard&) = delete;

    // Power-on: the Z80 is stopped until the 68000 releases it.
    void reset();
    // Level of the Z80's reset pin.
    void setCpuReset(bool isHeld);
    // For the boards that send commands without the shared RAM.
    void writeCommand(uint8_t command);

    // Runs for `clocks` Z80 cycles. An instruction that ends late shortens the next call.
    void run(uint32_t clocks);

    // Interleaved stereo generated since the last clearSamples(). If nobody clears it, the
    // excess is lost.
    std::span<const int16_t> samples() const { return std::span(output_).first(outputSize_); }
    void clearSamples() { outputSize_ = 0; }

    std::span<uint8_t> sharedRam() { return sharedRam_; }
    std::span<const uint8_t> sharedRam() const { return sharedRam_; }
    // The one at $F000. Some boards share it too.
    std::span<uint8_t> ram() { return ram_; }
    const Z80& cpu() const { return cpu_; }

private:
    static constexpr uint32_t kFixedRomSize = 0x8000;
    static constexpr uint32_t kBankBase = 0x10000;
    static constexpr uint32_t kBankSize = 0x4000;
    static constexpr std::size_t kMaxFrames = 1024; // more than one video frame

    // I/O space of the Z80.
    struct CommandPort final : ByteBus {
        uint8_t read8(uint32_t address) override {
            return (address & 0xFF) == 0 ? command : uint8_t{0xFF};
        }
        void write8(uint32_t, uint8_t) override {}

        uint8_t command = 0;
    };

    uint8_t read8(uint32_t address) override;
    uint8_t fetch8(uint32_t address) override;
    void write8(uint32_t address, uint8_t value) override;
    uint8_t romByte(uint32_t offset) const {
        return offset < program_.size() ? program_[offset] : uint8_t{0xFF};
    }
    void advanceDsp(uint32_t clocks);

    std::vector<uint8_t> program_;
    std::vector<uint8_t> instructions_;
    std::vector<uint8_t> sampleRom_;
    CommandPort io_;
    Z80 cpu_;
    QSound dsp_;
    std::array<cps1::Resampler, 2> resamplers_; // left, right

    std::array<uint8_t, kRamSize> sharedRam_{};
    std::array<uint8_t, kRamSize> ram_{};
    uint32_t bank_ = 0;
    bool isCpuReset_ = true;
    uint32_t lateClocks_ = 0;      // already run on behalf of the next call
    uint32_t interruptClocks_ = 0; // since the last interrupt request
    uint64_t dspProgress_ = 0;     // towards the next DSP sample

    std::array<int16_t, kMaxFrames * 2> output_{};
    std::size_t outputSize_ = 0;
};

} // namespace emu::cps2
