#pragma once

#include "common/imachine.hpp"
#include "cpu/m68k/m68k.hpp"
#include "machines/cps1/cps1_bus.hpp"
#include "machines/cps1/cps1_game.hpp"
#include "machines/cps1/cps1_ppu.hpp"
#include "machines/cps1/cps1_sound.hpp"
#include "machines/cps1/cps1_tracer.hpp"

#include <cstdint>

namespace emu::cps1 {

// CPS-1 board: a 68000 with the video chips, and a Z80 with the sound chips. The two halves
// run in turn, one scanline at a time.
class Machine final : public IMachine {
public:
    static constexpr uint32_t kWidth = Ppu::kWidth;
    static constexpr uint32_t kHeight = Ppu::kHeight;
    static constexpr uint32_t kPixelClockHz = 8'000'000;
    static constexpr uint32_t kPixelsPerLine = 512;
    static constexpr uint32_t kLinesPerFrame = 262;
    static constexpr uint32_t kVBlankLine = 240;
    static constexpr uint32_t kVBlankInterruptLevel = 2;

    // `roms` is the content of the ROM regions of `game`, as returned by loadRoms().
    Machine(const Game& game, RomSet roms);

    // The CPU keeps references to the bus and to this object.
    Machine(const Machine&) = delete;
    Machine& operator=(const Machine&) = delete;

    std::string_view name() const override { return game_.title; }
    VideoSpec videoSpec() const override;
    uint32_t audioSampleRate() const override { return Sound::kSampleRate; }
    void reset() override;
    void runFrame(const InputState& input) override;
    std::span<const uint32_t> framebuffer() const override { return ppu_.framebuffer(); }
    std::span<const int16_t> audioSamples() const override { return sound_.samples(); }

    // Logs execution to `tracer`, or stops if null. Must outlive its use. Has no effect
    // when tracing is compiled out (see kTraceEnabled).
    void setTracer(Tracer* tracer);

    const M68000& cpu() const { return cpu_; }
    const Bus& bus() const { return bus_; }
    const Sound& sound() const { return sound_; }

private:
    static constexpr uint64_t kPixelsPerFrame = uint64_t{kPixelsPerLine} * kLinesPerFrame;

    void runCpuUntil(uint64_t cycle);

    Game game_;
    Bus bus_;
    Ppu ppu_;
    M68000 cpu_;
    Sound sound_;
    Tracer* tracer_ = nullptr;

    uint64_t cpuCycles_ = 0;  // executed since reset
    uint64_t lineCycles_ = 0; // elapsed at the end of the current line
    uint64_t soundRemainder_ = 0; // fraction of a Z80 cycle carried to the next line
};

} // namespace emu::cps1
