#pragma once

#include "common/imachine.hpp"
#include "cpu/m68k/m68k.hpp"
#include "machines/cps1/cps1_tracer.hpp"
#include "machines/cps2/cps2_bus.hpp"
#include "machines/cps2/cps2_game.hpp"
#include "machines/cps2/cps2_ppu.hpp"
#include "machines/cps2/cps2_sound.hpp"

#include <cstdint>

namespace emu::cps2 {

// CPS-2 board: a 68000 with encrypted instructions, the video chips of CPS-1 with new
// sprites, and a Z80 with a QSound DSP.
class Machine final : public IMachine {
public:
    static constexpr uint32_t kWidth = Ppu::kWidth;
    static constexpr uint32_t kHeight = Ppu::kHeight;
    static constexpr uint32_t kCpuClockHz = 16'000'000;
    static constexpr uint32_t kPixelClockHz = 8'000'000;
    static constexpr uint32_t kPixelsPerLine = 512;
    static constexpr uint32_t kLinesPerFrame = 262;
    static constexpr uint32_t kVBlankLine = 240;

    // `roms` are the decoded ROMs of `game`, as returned by loadRoms().
    Machine(const Game& game, RomSet roms);

    // The CPUs keep references to the buses and to this object.
    Machine(const Machine&) = delete;
    Machine& operator=(const Machine&) = delete;

    std::string_view name() const override { return title_; }
    VideoSpec videoSpec() const override;
    uint32_t audioSampleRate() const override { return SoundBoard::kSampleRate; }
    void reset() override;
    void runFrame(const InputState& input) override;
    std::span<const uint32_t> framebuffer() const override { return ppu_.framebuffer(); }
    std::span<const int16_t> audioSamples() const override { return sound_.samples(); }

    // Logs execution to `tracer`, or stops if null. Must outlive its use. Has no effect
    // when tracing is compiled out (see kTraceEnabled).
    void setTracer(cps1::Tracer* tracer);

    const M68000& cpu() const { return cpu_; }
    const Bus& bus() const { return bus_; }
    const SoundBoard& sound() const { return sound_; }

private:
    static constexpr uint32_t kCyclesPerPixel = kCpuClockHz / kPixelClockHz;
    static constexpr uint32_t kCyclesPerLine = kPixelsPerLine * kCyclesPerPixel;
    // The two sources drive different pins, so level 6 means both.
    static constexpr uint32_t kVBlankInterrupt = 2;
    static constexpr uint32_t kRasterInterrupt = 4;

    void runCpuUntil(uint64_t cycle);
    void requestInterrupt(uint32_t source);

    std::string_view title_;
    uint32_t rotation_;
    SoundBoard sound_;
    Bus bus_;
    Ppu ppu_;
    M68000 cpu_;
    cps1::Tracer* tracer_ = nullptr;

    uint32_t interrupts_ = 0; // pending sources
    uint64_t cpuCycles_ = 0;  // executed since reset
    uint64_t lineStart_ = 0;  // cycle where the current line starts
};

} // namespace emu::cps2
