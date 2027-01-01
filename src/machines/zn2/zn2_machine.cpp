#include "machines/zn2/zn2_machine.hpp"

#include <algorithm>
#include <utility>

namespace emu::zn2 {
namespace {

// Part of the line without a picture.
constexpr uint32_t kBlankClocks = Gpu::kClocksPerLine - 2560;

// The SPU is quieter than the sound board: 35%.
constexpr int32_t kSpuGain = 90;
constexpr int32_t kUnitGain = 256;

} // namespace

Machine::Machine(const Game& game, RomSet roms)
    : title_(game.title), sound_(std::move(roms.soundProgram), std::move(roms.soundSamples)),
      bus_(game, std::move(roms), sound_), cpu_(bus_, &gte_) {
    bus_.connect(cpu_);
    reset();
}

VideoSpec Machine::videoSpec() const {
    return {Gpu::kOutputWidth, Gpu::kOutputHeight,
            static_cast<double>(Gpu::kVideoClockHz) /
                (uint64_t{Gpu::kClocksPerLine} * Gpu::kLinesPerFrame),
            0, true};
}

void Machine::reset() {
    sound_.reset();
    sound_.setCpuReset(false);
    gte_.reset();
    cpu_.setInterruptLevel(0);
    cpu_.reset();
    bus_.reset();
    cpuCycles_ = 0;
    videoClocks_ = 0;
    soundProgress_ = 0;
    music_.size = 0;
    effects_.size = 0;
    audioSize_ = 0;
}

void Machine::runVideoClocks(uint32_t clocks) {
    videoClocks_ += clocks;
    const uint64_t end = videoClocks_ * Bus::kClockHz / Gpu::kVideoClockHz;
    // The last instruction may end late; the next part is then shorter.
    while (cpuCycles_ < end) {
        const uint32_t cycles = cpu_.step();
        cpuCycles_ += cycles;
        bus_.advance(cycles);
    }
}

void Machine::runFrame(const InputState& input) {
    bus_.setInputs(input);
    bus_.spu().clearSamples();
    sound_.clearSamples();
    Gpu& gpu = bus_.gpu();
    const uint32_t lines = gpu.linesInField();
    for (uint32_t i = 0; i < lines; ++i) {
        bus_.setHorizontalBlank(true);
        runVideoClocks(kBlankClocks);
        bus_.setHorizontalBlank(false);
        runVideoClocks(Gpu::kClocksPerLine - kBlankClocks);

        const bool wasBlank = gpu.isVerticalBlank();
        if (gpu.nextLine()) {
            gpu.renderFrame();
        }
        if (gpu.isVerticalBlank() != wasBlank) {
            bus_.setVerticalBlank(!wasBlank);
        }
        soundProgress_ += uint64_t{Gpu::kClocksPerLine} * cps2::SoundBoard::kClockHz;
        sound_.run(static_cast<uint32_t>(soundProgress_ / Gpu::kVideoClockHz));
        soundProgress_ %= Gpu::kVideoClockHz;
    }
    bus_.synchronize();
    mixAudio();
}

void Machine::AudioQueue::push(std::span<const int16_t> input) {
    const std::size_t count = std::min(input.size(), samples.size() - size);
    std::ranges::copy(input.first(count), samples.begin() + static_cast<std::ptrdiff_t>(size));
    size += count;
}

void Machine::AudioQueue::drop(std::size_t count) {
    const auto rest = std::span(samples).first(size).subspan(count);
    std::ranges::copy(rest, samples.begin());
    size -= count;
}

void Machine::mixAudio() {
    music_.push(sound_.samples());
    effects_.push(bus_.spu().samples());
    audioSize_ = std::min(music_.size, effects_.size);
    for (std::size_t i = 0; i < audioSize_; ++i) {
        const int32_t effect = effects_.samples[i] * kSpuGain / kUnitGain;
        audio_[i] = static_cast<int16_t>(std::clamp(music_.samples[i] + effect, -32768, 32767));
    }
    music_.drop(audioSize_);
    effects_.drop(audioSize_);
}

} // namespace emu::zn2
