#pragma once

#include "common/imachine.hpp"
#include "cpu/mips_r3000a/mips_r3000a.hpp"
#include "machines/cps2/cps2_sound.hpp"
#include "machines/zn2/zn2_bus.hpp"
#include "machines/zn2/zn2_game.hpp"
#include "machines/zn2/zn2_gte.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace emu::zn2 {

// Capcom ZN-2: a PlayStation with a faster CPU and twice its memories, and the sound board of
// the CPS-2.
class Machine final : public IMachine {
public:
    // `roms` are the ROMs of `game`, as returned by loadRoms().
    Machine(const Game& game, RomSet roms);

    // The CPU keeps references to the bus and to the GTE.
    Machine(const Machine&) = delete;
    Machine& operator=(const Machine&) = delete;

    std::string_view name() const override { return title_; }
    VideoSpec videoSpec() const override;
    uint32_t audioSampleRate() const override { return Spu::kSampleRate; }
    void reset() override; // keeps the EEPROM
    void runFrame(const InputState& input) override;
    std::span<const uint32_t> framebuffer() const override { return bus_.gpu().framebuffer(); }
    std::span<const int16_t> audioSamples() const override {
        return std::span(audio_).first(audioSize_);
    }

    const R3000A& cpu() const { return cpu_; }
    Bus& bus() { return bus_; }
    const Bus& bus() const { return bus_; }
    const cps2::SoundBoard& sound() const { return sound_; }

private:
    static constexpr std::size_t kMaxFrames = 1024; // more than one video frame

    // Sound that waits for the other source: in a given frame, one can be a sample ahead.
    struct AudioQueue {
        std::array<int16_t, kMaxFrames * 2> samples{};
        std::size_t size = 0;

        void push(std::span<const int16_t> input);
        void drop(std::size_t count);
    };

    void runVideoClocks(uint32_t clocks);
    void mixAudio();

    std::string_view title_;
    cps2::SoundBoard sound_;
    Bus bus_;
    Gte gte_;
    R3000A cpu_;

    uint64_t cpuCycles_ = 0; // executed since reset
    uint64_t videoClocks_ = 0;
    uint64_t soundProgress_ = 0; // towards the next clock of the sound board

    AudioQueue music_;
    AudioQueue effects_;
    std::array<int16_t, kMaxFrames * 2> audio_{};
    std::size_t audioSize_ = 0;
};

} // namespace emu::zn2
