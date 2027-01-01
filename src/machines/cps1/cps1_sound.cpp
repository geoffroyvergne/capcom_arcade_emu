#include "machines/cps1/cps1_sound.hpp"

#include <algorithm>
#include <utility>

namespace emu::cps1 {

Sound::Sound(std::vector<uint8_t> program, std::vector<uint8_t> samples, const Bus& mainBus)
    : program_(std::move(program)), sampleRom_(std::move(samples)), mainBus_(mainBus),
      cpu_(*this, io_), adpcm_(sampleRom_),
      resampler_(kClockHz, uint64_t{kSampleRate} * Ym2151::kClocksPerSample) {
    reset();
}

void Sound::reset() {
    ram_.fill(0);
    bank_ = 0;
    cpu_.reset();
    cpu_.setInterruptLevel(0);
    fm_.reset();
    adpcm_.reset();
    adpcm_.setPin7(true);
    resampler_.reset();
    lateClocks_ = 0;
    adpcmProgress_ = 0;
    adpcmOutput_ = 0;
    outputSize_ = 0;
}

// --- Execution ---

void Sound::run(uint32_t clocks) {
    uint32_t elapsed = lateClocks_;
    while (elapsed < clocks) {
        const uint32_t cycles = program_.empty() ? 4 : cpu_.step();
        elapsed += cycles;
        advanceChips(cycles);
        cpu_.setInterruptLevel(fm_.interruptRequested() ? 1 : 0);
    }
    lateClocks_ = elapsed - clocks;
}

// An instruction is shorter than one YM2151 sample.
void Sound::advanceChips(uint32_t clocks) {
    adpcmProgress_ += uint64_t{clocks} * kMsm6295ClockHz;
    const uint64_t period = uint64_t{adpcm_.clocksPerSample()} * kClockHz;
    if (adpcmProgress_ >= period) {
        adpcmProgress_ -= period;
        adpcmOutput_ = adpcm_.clockSample();
    }
    if (fm_.advance(clocks)) {
        mixSample();
    }
}

void Sound::mixSample() {
    // Levels used by MAME: 35% for each YM2151 output, 30% for the MSM6295, whose
    // 12-bit voices are scaled to 16 bits.
    const Ym2151::Sample fm = fm_.sample();
    const int32_t mix = ((fm.left + fm.right) * 35 + adpcmOutput_ * 16 * 30) / 100;
    resampler_.push(mix, [this](int32_t sample) {
        if (outputSize_ == output_.size()) {
            return;
        }
        const auto value = static_cast<int16_t>(std::clamp(sample, -32768, 32767));
        output_[outputSize_++] = value;
        output_[outputSize_++] = value;
    });
}

// --- Memory map ---

uint8_t Sound::read8(uint32_t address) {
    if (address < kFixedRomSize) {
        return romByte(address);
    }
    if (address < 0xC000) {
        return romByte(kBankBase + bank_ * kBankSize + (address - kFixedRomSize));
    }
    if (address >= 0xD000 && address < 0xD800) {
        return ram_[address - 0xD000];
    }
    switch (address) {
    case 0xF001: return fm_.readStatus();
    case 0xF002: return adpcm_.readStatus();
    case 0xF008: return mainBus_.soundCommand();
    case 0xF00A: return mainBus_.soundFade();
    default: return 0xFF;
    }
}

void Sound::write8(uint32_t address, uint8_t value) {
    if (address >= 0xD000 && address < 0xD800) {
        ram_[address - 0xD000] = value;
        return;
    }
    switch (address) {
    case 0xF000: fm_.writeAddress(value); break;
    case 0xF001: fm_.writeData(value); break;
    case 0xF002: adpcm_.write(value); break;
    case 0xF004: bank_ = value & 1; break;
    case 0xF006: adpcm_.setPin7((value & 1) != 0); break;
    default: break;
    }
}

} // namespace emu::cps1
