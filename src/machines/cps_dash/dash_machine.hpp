#pragma once

#include "common/imachine.hpp"
#include "cpu/m68k/m68k.hpp"
#include "machines/cps1/cps1_game.hpp"
#include "machines/cps1/cps1_ppu.hpp"
#include "machines/cps1/cps1_tracer.hpp"
#include "machines/cps2/cps2_sound.hpp"
#include "machines/cps_dash/dash_bus.hpp"
#include "machines/cps_dash/kabuki.hpp"

#include <cstdint>

namespace emu::cps_dash {

// "CPS Dash": the last CPS-1 boards, with an encrypted Z80 and a QSound DSP instead of the
// YM2151 and the MSM6295.
class Machine final : public IMachine {
public:
    static constexpr uint32_t kPixelClockHz = 8'000'000;
    static constexpr uint32_t kPixelsPerLine = 512;
    static constexpr uint32_t kLinesPerFrame = 262;
    static constexpr uint32_t kVBlankLine = 240;
    static constexpr uint32_t kVBlankInterruptLevel = 2;

    // `roms` are the ROMs of `game`, as returned by cps1::loadRoms(). Throws
    // std::invalid_argument if the game is not made for this board.
    Machine(const cps1::Game& game, cps1::RomSet roms);

    // The CPUs keep references to the buses and to this object.
    Machine(const Machine&) = delete;
    Machine& operator=(const Machine&) = delete;

    std::string_view name() const override { return title_; }
    VideoSpec videoSpec() const override;
    uint32_t audioSampleRate() const override { return cps2::SoundBoard::kSampleRate; }
    void reset() override;
    void runFrame(const InputState& input) override;
    std::span<const uint32_t> framebuffer() const override { return ppu_.framebuffer(); }
    std::span<const int16_t> audioSamples() const override { return sound_.samples(); }

    // Logs execution to `tracer`, or stops if null. Must outlive its use. Has no effect
    // when tracing is compiled out (see kTraceEnabled).
    void setTracer(cps1::Tracer* tracer);

    const M68000& cpu() const { return cpu_; }
    const Bus& bus() const { return bus_; }
    const cps2::SoundBoard& sound() const { return sound_; }

private:
    Machine(const cps1::Game& game, cps1::RomSet&& roms, KabukiProgram soundProgram);

    std::string_view title_;
    uint32_t rotation_;
    uint64_t cyclesPerLine_;
    cps2::SoundBoard sound_;
    Bus bus_;
    cps1::Ppu ppu_;
    M68000 cpu_;
    cps1::Tracer* tracer_ = nullptr;

    uint64_t cpuCycles_ = 0;  // executed since reset
    uint64_t lineCycles_ = 0; // elapsed at the end of the current line
};

} // namespace emu::cps_dash
