#include "machines/cps2/qsound.hpp"

#include "machines/cps2/qsound_tables.hpp"

#include <algorithm>

namespace emu::cps2 {
namespace {

// --- Registers ---

constexpr std::size_t kVoiceStride = 8;
constexpr std::size_t kPcmBank = 0x00; // of the next voice
constexpr std::size_t kPcmAddress = 0x01;
constexpr std::size_t kPcmRate = 0x02;
constexpr std::size_t kPcmFraction = 0x03;
constexpr std::size_t kPcmLoopLength = 0x04;
constexpr std::size_t kPcmEnd = 0x05;
constexpr std::size_t kPcmVolume = 0x06;
constexpr std::size_t kPan = 0x80;
constexpr std::size_t kEchoFeedback = 0x93;
constexpr std::size_t kEchoLevel = 0xBA;
constexpr std::size_t kAdpcmStride = 4;
constexpr std::size_t kAdpcmStart = 0xCA;
constexpr std::size_t kAdpcmEnd = 0xCB;
constexpr std::size_t kAdpcmBank = 0xCC;
constexpr std::size_t kAdpcmVolume = 0xCD;
constexpr std::size_t kAdpcmFlag = 0xD6;
constexpr std::size_t kEchoEnd = 0xD9;
// Two for each speaker: wet, dry.
constexpr std::size_t kFilterAddress = 0xDA;
constexpr std::size_t kDelayLength = 0xDE;
constexpr std::size_t kUpdateDelays = 0xE2;
constexpr std::size_t kRoutine = 0xE3;
constexpr std::size_t kOutputVolume = 0xE4;

// --- Values of kRoutine: addresses in the DSP program ---

constexpr uint16_t kInitialize2 = 0x61A;
constexpr uint16_t kLoadFilters1 = 0x039;
constexpr uint16_t kLoadFilters2 = 0x04F;
constexpr uint16_t kPlay1 = 0x314;
constexpr uint16_t kPlay2 = 0x6B2;

// --- Differences between the two modes ---

constexpr std::size_t kWetTaps1 = 95;
constexpr std::size_t kWetTaps2 = 45;
constexpr std::size_t kDryTaps2 = 44;
constexpr uint16_t kEchoStart1 = 0x554; // in the DSP's RAM
constexpr uint16_t kEchoStart2 = 0x53C;

// --- Arithmetic of the DSP ---

// Product of two fractions, as added to the accumulators.
constexpr int64_t product(int16_t a, int16_t b) {
    return int64_t{a} * b * 4;
}

// What is stored when the high word of an accumulator is written. Accumulators have 36 bits,
// and saturate to 32.
constexpr int16_t highWord(int64_t accumulator) {
    constexpr uint32_t kUnusedBits = 64 - 36;
    const int64_t value =
        static_cast<int64_t>(static_cast<uint64_t>(accumulator) << kUnusedBits) >> kUnusedBits;
    return static_cast<int16_t>(
        std::clamp<int64_t>(value, -int64_t{0x80000000}, int64_t{0x7FFFFFFF}) >> 16);
}

int16_t filterCoefficient(uint32_t address) {
    const uint32_t index = address - qsound_tables::kFilterRomStart;
    return index < qsound_tables::kFilterRom.size() ? qsound_tables::kFilterRom[index] : int16_t{0};
}

struct PanLevels {
    int16_t dry = 0;
    int16_t wet = 0;
};

PanLevels panLevels(uint16_t position, bool isRight) {
    constexpr uint32_t kSpatial = 0x110;
    constexpr uint32_t kLinear = 0x140;
    constexpr uint32_t kPositions = qsound_tables::kDryMix.size();
    const uint32_t base = position < kLinear ? kSpatial : kLinear;
    const uint32_t offset = position - base; // huge if below
    if (offset >= kPositions) {
        return {};
    }
    const uint32_t index = isRight ? kPositions - 1 - offset : offset;
    if (base == kLinear) {
        return {qsound_tables::kLinearMix[index], 0};
    }
    return {qsound_tables::kDryMix[index], qsound_tables::kWetMix[index]};
}

} // namespace

QSound::QSound(std::span<const uint8_t> samples) : samples_(samples) {
    reset();
}

void QSound::reset() {
    registers_.fill(0);
    dataLatch_ = 0;
    isReady_ = false;
    output_ = {};
    step_ = 0;
    selectRoutine();
}

// --- Bus ---

void QSound::write(uint32_t port, uint8_t value) {
    switch (port) {
    case 0: dataLatch_ = static_cast<uint16_t>((dataLatch_ & 0x00FF) | (value << 8)); break;
    case 1: dataLatch_ = static_cast<uint16_t>((dataLatch_ & 0xFF00) | value); break;
    case 2: writeRegister(value, dataLatch_); break;
    default: break;
    }
}

void QSound::writeRegister(uint8_t number, uint16_t value) {
    registers_[number] = value;
    isReady_ = false;
}

// --- Program ---

QSound::Sample QSound::clockSample() {
    constexpr uint32_t kInitializeSamples = 3;
    constexpr uint32_t kPlaySamples = 6; // two ADPCM nibbles for each of the three voices
    switch (routine_) {
    case Routine::Initialize:
        if (step_ == 0) {
            initialize();
        }
        if (++step_ == kInitializeSamples) {
            step_ = 0;
            selectRoutine();
        }
        break;
    case Routine::LoadFilters:
        loadFilters();
        selectRoutine();
        break;
    case Routine::Play:
        play();
        if (++step_ == kPlaySamples) {
            step_ = 0;
            selectRoutine();
        }
        break;
    }
    return output_;
}

void QSound::selectRoutine() {
    const uint16_t address = registers_[kRoutine];
    isMode2_ = address == kInitialize2 || address == kLoadFilters2 || address == kPlay2;
    switch (address) {
    case kLoadFilters1:
    case kLoadFilters2: routine_ = Routine::LoadFilters; break;
    case kPlay1:
    case kPlay2: routine_ = Routine::Play; break;
    default: routine_ = Routine::Initialize; break;
    }
}

void QSound::initialize() {
    constexpr uint16_t kCenter = 0x120;
    constexpr uint16_t kSampleRomBank = 0x8000;
    constexpr uint16_t kFullVolume = 0x3FFF;
    registers_.fill(0);
    voiceOutputs_.fill(0);
    adpcm_.fill({});
    channels_.fill({});
    echo_ = {};
    isReady_ = false;

    std::fill_n(&registers_[kPan], kVoices, kCenter);
    for (std::size_t voice = 0; voice < kPcmVoices; ++voice) {
        registers_[voice * kVoiceStride + kPcmBank] = kSampleRomBank;
    }
    for (std::size_t voice = 0; voice < kAdpcmVoices; ++voice) {
        registers_[voice * kAdpcmStride + kAdpcmBank] = kSampleRomBank;
    }
    using FourWords = std::array<uint16_t, 4>;
    const auto filters =
        isMode2_ ? FourWords{0xF73, 0xFA4, 0xF73, 0xFA4} : FourWords{0xDB2, 0, 0xE11, 0};
    const auto delays = isMode2_ ? FourWords{1, 0, 0, 0} : FourWords{0, 46, 0, 48};
    std::ranges::copy(filters, &registers_[kFilterAddress]);
    std::ranges::copy(delays, &registers_[kDelayLength]);
    std::fill_n(&registers_[kOutputVolume], 4, kFullVolume);
    registers_[kEchoEnd] = static_cast<uint16_t>((isMode2_ ? kEchoStart2 : kEchoStart1) + 6);
    registers_[kRoutine] = isMode2_ ? kLoadFilters2 : kLoadFilters1;
    updateDelays();
}

void QSound::loadFilters() {
    const auto load = [this](Filter& filter, std::size_t number, std::size_t tapCount) {
        for (std::size_t tap = 0; tap < tapCount; ++tap) {
            filter.taps[tap] =
                filterCoefficient(registers_[number] + static_cast<uint32_t>(tap));
        }
    };
    for (std::size_t i = 0; i < channels_.size(); ++i) {
        load(channels_[i].wetFilter, kFilterAddress + i * 2, isMode2_ ? kWetTaps2 : kWetTaps1);
        if (isMode2_) {
            load(channels_[i].dryFilter, kFilterAddress + i * 2 + 1, kDryTaps2);
        }
    }
    registers_[kRoutine] = isMode2_ ? kPlay2 : kPlay1;
}

void QSound::updateDelays() {
    for (std::size_t i = 0; i < channels_.size(); ++i) {
        channels_[i].wetDelay.setLength(registers_[kDelayLength + i * 2]);
        channels_[i].dryDelay.setLength(registers_[kDelayLength + i * 2 + 1]);
    }
    registers_[kUpdateDelays] = 0;
}

void QSound::play() {
    isReady_ = true;
    int64_t echoInput = 0;
    for (std::size_t voice = 0; voice < kPcmVoices; ++voice) {
        voiceOutputs_[voice] = playPcm(voice);
        echoInput += product(voiceOutputs_[voice], signedRegister(kEchoLevel + voice));
    }
    playAdpcm(step_ % kAdpcmVoices, step_ >= kAdpcmVoices);
    const int16_t echo = playEcho(echoInput);
    output_ = {mixChannel(0, echo), mixChannel(1, echo)};
    if (registers_[kUpdateDelays] != 0) {
        updateDelays();
    }
}

// --- Voices ---

int16_t QSound::readSample(uint16_t bank, uint16_t address) const {
    // Other banks are the DSP's own ROM.
    if ((bank & 0x8000) == 0 || samples_.empty()) {
        return 0;
    }
    const uint32_t offset = (uint32_t{bank & 0x7FFFU} << 16) | address;
    return static_cast<int16_t>(samples_[offset % samples_.size()] << 8);
}

int16_t QSound::playPcm(std::size_t voice) {
    const std::size_t base = voice * kVoiceStride;
    const std::size_t previous = (voice + kPcmVoices - 1) % kPcmVoices;
    const uint16_t bank = registers_[previous * kVoiceStride + kPcmBank];
    const int16_t sample = readSample(bank, registers_[base + kPcmAddress]);

    // The address is signed, with a fraction of 16 bits.
    constexpr int64_t kOne = 0x10000;
    int64_t position = signedRegister(base + kPcmAddress) * kOne +
                       registers_[base + kPcmFraction] + registers_[base + kPcmRate] * 16;
    if (position >= signedRegister(base + kPcmEnd) * kOne) {
        position -= signedRegister(base + kPcmLoopLength) * kOne;
    }
    position = std::clamp(position, -0x8000 * kOne, 0x8000 * kOne - 1);
    registers_[base + kPcmAddress] = static_cast<uint16_t>(position >> 16);
    registers_[base + kPcmFraction] = static_cast<uint16_t>(position);

    return highWord(product(sample, signedRegister(base + kPcmVolume)));
}

// Each voice plays a nibble every third sample. The volume is only read at the start.
void QSound::playAdpcm(std::size_t voice, bool isLowNibble) {
    const std::size_t base = voice * kAdpcmStride;
    Adpcm& state = adpcm_[voice];
    int16_t& output = voiceOutputs_[kPcmVoices + voice];
    if (!isLowNibble) {
        if (state.address == registers_[base + kAdpcmEnd]) {
            state.volume = 0;
        }
        if (registers_[kAdpcmFlag + voice] != 0) {
            registers_[kAdpcmFlag + voice] = 0;
            output = 0;
            state = {signedRegister(base + kAdpcmVolume), 10, registers_[base + kAdpcmStart]};
        }
    }
    const int32_t byte = readSample(registers_[base + kAdpcmBank], state.address) >> 8;
    int32_t nibble = byte >> 4;
    if (isLowNibble) {
        nibble = ((byte & 0x0F) ^ 8) - 8;
        ++state.address;
    }
    // (|nibble| + 1/2) steps, down for 0. The sum wraps.
    const int32_t half = state.stepSize >> 1;
    const int32_t delta = nibble * state.stepSize + (nibble > 0 ? half : -half);
    const auto sum = static_cast<int16_t>(output + delta);
    output = static_cast<int16_t>((sum * state.volume) >> 16);

    const int32_t factor = qsound_tables::kAdpcmStep[static_cast<std::size_t>(nibble + 8)];
    state.stepSize = static_cast<int16_t>(std::clamp((state.stepSize * factor) >> 6, 1, 2000));
}

// --- Effects ---

int16_t QSound::playEcho(int64_t input) {
    // The end of the buffer is included.
    const int32_t length = registers_[kEchoEnd] - (isMode2_ ? kEchoStart2 : kEchoStart1) + 1;
    const auto size =
        static_cast<std::size_t>(std::clamp(length, 1, static_cast<int32_t>(kMaxEcho)));

    int16_t& slot = echo_.line[echo_.position];
    const auto average = static_cast<int16_t>((slot + echo_.last) >> 1);
    echo_.last = slot;
    slot = highWord(input + product(average, signedRegister(kEchoFeedback)));
    if (++echo_.position >= size) {
        echo_.position = 0;
    }
    return average;
}

int16_t QSound::mixChannel(std::size_t index, int16_t echo) {
    constexpr int64_t kHighWord = 0x10000;
    const bool isRight = index == 1;
    // The echo is dry on the left and wet on the right, which makes it sound wide.
    int64_t dryMix = isRight ? 0 : echo * kHighWord;
    int64_t wetMix = isRight ? echo * kHighWord : 0;
    for (std::size_t voice = 0; voice < kVoices; ++voice) {
        const PanLevels levels = panLevels(registers_[kPan + voice], isRight);
        dryMix -= product(voiceOutputs_[voice], levels.dry);
        wetMix -= product(voiceOutputs_[voice], levels.wet);
    }

    Channel& channel = channels_[index];
    const int16_t wet =
        channel.wetFilter.apply(highWord(wetMix), isMode2_ ? kWetTaps2 : kWetTaps1);
    int16_t dry = highWord(dryMix);
    if (isMode2_) {
        dry = channel.dryFilter.apply(dry, kDryTaps2);
    }
    constexpr int64_t kRounding = 0x8000;
    const std::size_t volume = kOutputVolume + index * 2;
    return highWord(product(channel.wetDelay.apply(wet), signedRegister(volume)) +
                    product(channel.dryDelay.apply(dry), signedRegister(volume + 1)) + kRounding);
}

int16_t QSound::Filter::apply(int16_t input, std::size_t tapCount) {
    const std::size_t size = tapCount - 1;
    if (position >= size) {
        position = 0; // the mode changed
    }
    // From the oldest sample to the input.
    int64_t sum = -product(taps[size], input);
    std::size_t tap = 0;
    for (std::size_t i = position; i < size; ++i) {
        sum -= product(taps[tap++], history[i]);
    }
    for (std::size_t i = 0; i < position; ++i) {
        sum -= product(taps[tap++], history[i]);
    }
    history[position] = input;
    position = (position + 1) % size;
    return highWord(sum);
}

void QSound::Delay::setLength(uint16_t samples) {
    readAt = (writeAt + kDelaySize - samples % kDelaySize) % kDelaySize;
}

int16_t QSound::Delay::apply(int16_t input) {
    line[writeAt] = input;
    writeAt = (writeAt + 1) % kDelaySize;
    const int16_t output = line[readAt];
    readAt = (readAt + 1) % kDelaySize;
    return output;
}

} // namespace emu::cps2
