#include "machines/cps2/cps2_sound.hpp"

#include <algorithm>
#include <utility>

namespace emu::cps2 {
namespace {

cps1::Resampler makeResampler() {
    return {QSound::kClockHz, uint64_t{SoundBoard::kSampleRate} * QSound::kClocksPerSample};
}

} // namespace

SoundBoard::SoundBoard(std::vector<uint8_t> program, std::vector<uint8_t> samples,
                       std::vector<uint8_t> instructions)
    : program_(std::move(program)), instructions_(std::move(instructions)),
      sampleRom_(std::move(samples)), cpu_(*this, io_),
      dsp_(sampleRom_), resamplers_{makeResampler(), makeResampler()} {
    cpu_.setInterruptAcknowledge([this] {
        cpu_.setInterruptLevel(0); // the acknowledge cycle releases the line
        return uint8_t{0xFF};
    });
    reset();
}

void SoundBoard::reset() {
    sharedRam_.fill(0);
    ram_.fill(0);
    io_.command = 0;
    bank_ = 0;
    isCpuReset_ = true;
    cpu_.reset();
    cpu_.setInterruptLevel(0);
    dsp_.reset();
    for (cps1::Resampler& resampler : resamplers_) {
        resampler.reset();
    }
    lateClocks_ = 0;
    interruptClocks_ = 0;
    dspProgress_ = 0;
    outputSize_ = 0;
}

void SoundBoard::setCpuReset(bool isHeld) {
    if (isHeld && !isCpuReset_) {
        cpu_.reset();
    }
    isCpuReset_ = isHeld;
}

void SoundBoard::writeCommand(uint8_t command) {
    io_.command = command;
    cpu_.triggerNmi();
}

void SoundBoard::run(uint32_t clocks) {
    uint32_t elapsed = lateClocks_;
    while (elapsed < clocks) {
        const uint32_t cycles = isCpuReset_ || program_.empty() ? 4 : cpu_.step();
        elapsed += cycles;
        interruptClocks_ += cycles;
        if (interruptClocks_ >= kInterruptPeriod) {
            interruptClocks_ -= kInterruptPeriod;
            cpu_.setInterruptLevel(1);
        }
        advanceDsp(cycles);
    }
    lateClocks_ = elapsed - clocks;
}

// An instruction is shorter than one DSP sample.
void SoundBoard::advanceDsp(uint32_t clocks) {
    constexpr uint64_t kPeriod = uint64_t{QSound::kClocksPerSample} * kClockHz;
    dspProgress_ += uint64_t{clocks} * QSound::kClockHz;
    if (dspProgress_ < kPeriod) {
        return;
    }
    dspProgress_ -= kPeriod;
    const QSound::Sample sample = dsp_.clockSample();
    // Both resamplers give the same number of samples.
    std::size_t end = outputSize_;
    const auto resample = [&](std::size_t channel, int16_t input) {
        end = outputSize_;
        resamplers_[channel].push(input, [&](int32_t value) {
            if (end < output_.size()) {
                output_[end + channel] = static_cast<int16_t>(std::clamp(value, -32768, 32767));
                end += 2;
            }
        });
    };
    resample(0, sample.left);
    resample(1, sample.right);
    outputSize_ = end;
}

uint8_t SoundBoard::read8(uint32_t address) {
    if (address < kFixedRomSize) {
        return romByte(address);
    }
    if (address < 0xC000) {
        return romByte(kBankBase + bank_ * kBankSize + (address - kFixedRomSize));
    }
    if (address < 0xD000) {
        return sharedRam_[address - 0xC000];
    }
    if (address >= 0xF000) {
        return ram_[address - 0xF000];
    }
    return address == 0xD007 ? dsp_.readStatus() : uint8_t{0xFF};
}

// Only the fixed part of the ROM can be encrypted.
uint8_t SoundBoard::fetch8(uint32_t address) {
    return address < instructions_.size() ? instructions_[address] : read8(address);
}

void SoundBoard::write8(uint32_t address, uint8_t value) {
    if (address >= 0xF000) {
        ram_[address - 0xF000] = value;
    } else if (address >= 0xC000 && address < 0xD000) {
        sharedRam_[address - 0xC000] = value;
    } else if (address >= 0xD000 && address <= 0xD002) {
        dsp_.write(address - 0xD000, value);
    } else if (address == 0xD003) {
        bank_ = value & 0x0F;
        if (kBankBase + bank_ * kBankSize >= program_.size()) {
            bank_ = 0;
        }
    }
}

} // namespace emu::cps2
