#include "machines/zn2/zn2_spu.hpp"

#include "machines/zn2/zn2_spu_tables.hpp"

#include <algorithm>

namespace emu::zn2 {
namespace {

// --- Registers, relative to $1F801C00 ---

// 16 bytes for each voice.
constexpr uint32_t kVoiceStride = 0x10;
constexpr uint32_t kVoiceLeft = 0x0;
constexpr uint32_t kVoiceRight = 0x2;
constexpr uint32_t kVoicePitch = 0x4;
constexpr uint32_t kVoiceStart = 0x6;
constexpr uint32_t kVoiceAttackDecay = 0x8;
constexpr uint32_t kVoiceSustainRelease = 0xA;
constexpr uint32_t kVoiceEnvelope = 0xC;
constexpr uint32_t kVoiceLoop = 0xE;

constexpr uint32_t kControlBlock = 0x180; // after the voices
constexpr uint32_t kMainLeft = 0x180;
constexpr uint32_t kMainRight = 0x182;
constexpr uint32_t kReverbLeft = 0x184;
constexpr uint32_t kReverbRight = 0x186;
constexpr uint32_t kKeyOn = 0x188;
constexpr uint32_t kKeyOff = 0x18C;
constexpr uint32_t kPitchModulation = 0x190;
constexpr uint32_t kNoiseOn = 0x194;
constexpr uint32_t kReverbOn = 0x198;
constexpr uint32_t kEnded = 0x19C;
constexpr uint32_t kReverbStart = 0x1A2;
constexpr uint32_t kInterruptAddress = 0x1A4;
constexpr uint32_t kTransferAddress = 0x1A6;
constexpr uint32_t kTransferData = 0x1A8;
constexpr uint32_t kControl = 0x1AA;
constexpr uint32_t kRamControl = 0x1AC;
constexpr uint32_t kStatus = 0x1AE;
constexpr uint32_t kCurrentMainLeft = 0x1B8;
constexpr uint32_t kCurrentMainRight = 0x1BA;
constexpr uint32_t kCurrentVolumes = 0x200; // left and right, for each voice
constexpr uint32_t kCurrentVolumesEnd = 0x260;

// Reverb. Registers with a left and a right version are in pairs.
constexpr uint32_t kAllPass1Offset = 0x1C0;
constexpr uint32_t kAllPass2Offset = 0x1C2;
constexpr uint32_t kReflectVolume1 = 0x1C4;
constexpr uint32_t kCombVolumes = 0x1C6; // 4 words
constexpr uint32_t kReflectVolume2 = 0x1CE;
constexpr uint32_t kAllPass1Volume = 0x1D0;
constexpr uint32_t kAllPass2Volume = 0x1D2;
constexpr uint32_t kSameSideWrite = 0x1D4;
constexpr std::array<uint32_t, 4> kCombAddresses{0x1D8, 0x1DC, 0x1E8, 0x1EC};
constexpr uint32_t kSameSideRead = 0x1E0;
constexpr uint32_t kOtherSideWrite = 0x1E4;
constexpr uint32_t kOtherSideRead = 0x1F0;
constexpr uint32_t kAllPass1Address = 0x1F4;
constexpr uint32_t kAllPass2Address = 0x1F8;
constexpr uint32_t kReverbInputVolume = 0x1FC;

// Bits of kControl.
constexpr uint16_t kEnable = 0x8000;
constexpr uint16_t kUnmute = 0x4000;
constexpr uint16_t kReverbWrites = 0x0080;
constexpr uint16_t kInterruptEnable = 0x0040;
constexpr uint16_t kTransferMode = 0x0030;
constexpr uint16_t kManualWrite = 0x0010;
constexpr uint16_t kDmaWrite = 0x0020;
constexpr uint16_t kDmaRead = 0x0030;

// Flags of an ADPCM block.
constexpr uint8_t kLoopEnd = 1;
constexpr uint8_t kLoopRepeat = 2;
constexpr uint8_t kLoopStart = 4;

constexpr uint32_t kBlockSize = 16;
constexpr uint32_t kCaptureSize = 0x400; // bytes, for each of the 4 buffers

// --- Arithmetic ---

constexpr int16_t saturate(int32_t value) {
    return static_cast<int16_t>(std::clamp(value, -0x8000, 0x7FFF));
}
// Volumes are fractions: $8000 is unity.
constexpr int32_t scale(int32_t value, int16_t volume) {
    return static_cast<int32_t>((int64_t{value} * volume) >> 15);
}
// Address registers count units of 8 bytes.
constexpr uint32_t toBytes(uint16_t address) { return uint32_t{address} * 8; }

} // namespace

// --- State ---

Spu::Spu() : ram_(kRamSize) {}

void Spu::reset() {
    std::ranges::fill(ram_, uint8_t{0});
    registers_.fill(0);
    voices_.fill({});
    pendingKeyOn_ = 0;
    pendingKeyOff_ = 0;
    ended_ = 0;
    mainLeft_ = {};
    mainRight_ = {};
    noiseTimer_ = 0;
    noise_ = 0;
    reverb_.fill({});
    reverbPosition_ = 0;
    isReverbRight_ = false;
    fifoCount_ = 0;
    transferAddress_ = 0;
    appliedControl_ = 0;
    captureOffset_ = 0;
    hasInterrupt_ = false;
    clocks_ = 0;
    outputSize_ = 0;
}

// --- RAM ---

int16_t Spu::readRam(uint32_t address) {
    checkInterrupt(address, 2);
    return static_cast<int16_t>(ram_[address] | (ram_[address + 1] << 8));
}

void Spu::writeRam(uint32_t address, int16_t value) {
    checkInterrupt(address, 2);
    ram_[address] = static_cast<uint8_t>(value);
    ram_[address + 1] = static_cast<uint8_t>(value >> 8);
}

// Any access to the chosen address raises the interrupt, whoever makes it.
void Spu::checkInterrupt(uint32_t address, uint32_t size) {
    constexpr uint16_t kBoth = kEnable | kInterruptEnable;
    const uint32_t target = toBytes(reg(kInterruptAddress));
    if (target >= address && target < address + size && (reg(kControl) & kBoth) == kBoth) {
        hasInterrupt_ = true;
    }
}

bool Spu::isDmaRequested() const {
    const uint32_t mode = reg(kControl) & kTransferMode;
    return mode == kDmaWrite || mode == kDmaRead;
}

uint16_t Spu::readDma() {
    const auto value = static_cast<uint16_t>(readRam(transferAddress_));
    transferAddress_ = (transferAddress_ + 2) % kRamSize;
    return value;
}

void Spu::writeDma(uint16_t value) {
    writeRam(transferAddress_, static_cast<int16_t>(value));
    transferAddress_ = (transferAddress_ + 2) % kRamSize;
}

void Spu::flushFifo() {
    for (std::size_t i = 0; i < fifoCount_; ++i) {
        writeDma(fifo_[i]);
    }
    fifoCount_ = 0;
}

// --- Registers ---

uint16_t Spu::readRegister(uint32_t offset) const {
    if (offset < kControlBlock) {
        const Voice& voice = voices_[offset / kVoiceStride];
        switch (offset % kVoiceStride) {
        case kVoiceEnvelope: return static_cast<uint16_t>(voice.envelope.value);
        case kVoiceLoop: return static_cast<uint16_t>(voice.loopAddress / 8);
        default: return reg(offset);
        }
    }
    if (offset >= kCurrentVolumes && offset < kCurrentVolumesEnd) {
        const Voice& voice = voices_[(offset - kCurrentVolumes) / 4];
        return static_cast<uint16_t>((offset & 2) == 0 ? voice.left.value : voice.right.value);
    }
    switch (offset) {
    case kEnded: return static_cast<uint16_t>(ended_);
    case kEnded + 2: return static_cast<uint16_t>(ended_ >> 16);
    case kCurrentMainLeft: return static_cast<uint16_t>(mainLeft_.value);
    case kCurrentMainRight: return static_cast<uint16_t>(mainRight_.value);
    case kStatus: {
        uint32_t status = appliedControl_ & 0x3F;
        const uint32_t mode = status & kTransferMode;
        status |= hasInterrupt_ ? 0x40U : 0U;
        status |= (status & 0x20) << 2;
        status |= mode == kDmaWrite ? 0x100U : 0U;
        status |= mode == kDmaRead ? 0x200U : 0U;
        status |= captureOffset_ >= kCaptureSize / 2 ? 0x800U : 0U;
        return static_cast<uint16_t>(status);
    }
    default: return reg(offset);
    }
}

void Spu::writeRegister(uint32_t offset, uint16_t value) {
    if (offset == kControl) {
        writeControl(value);
        return;
    }
    registers_[offset / 2] = value;
    if (offset < kControlBlock) {
        Voice& voice = voices_[offset / kVoiceStride];
        if (offset % kVoiceStride == kVoiceEnvelope) {
            voice.envelope.value = static_cast<int16_t>(value);
        } else if (offset % kVoiceStride == kVoiceLoop) {
            voice.loopAddress = toBytes(value);
        }
        return;
    }
    switch (offset) {
    case kKeyOn: pendingKeyOn_ |= value; break;
    case kKeyOn + 2: pendingKeyOn_ |= uint32_t{value} << 16; break;
    case kKeyOff: pendingKeyOff_ |= value; break;
    case kKeyOff + 2: pendingKeyOff_ |= uint32_t{value} << 16; break;
    case kReverbStart: reverbPosition_ = toBytes(value); break;
    case kTransferAddress: transferAddress_ = toBytes(value); break;
    case kTransferData:
        if (fifoCount_ < fifo_.size()) {
            fifo_[fifoCount_++] = value;
        }
        if ((reg(kControl) & kTransferMode) == kManualWrite) {
            flushFifo();
        }
        break;
    default: break;
    }
}

void Spu::writeControl(uint16_t value) {
    registers_[kControl / 2] = value;
    if ((value & kInterruptEnable) == 0) {
        hasInterrupt_ = false;
    }
    if ((value & kEnable) == 0) {
        for (Voice& voice : voices_) {
            voice.phase = Phase::Off;
            voice.envelope = {};
        }
    }
    if ((value & kTransferMode) == kManualWrite) {
        flushFifo();
    }
}

// --- Volume changes ---

void Spu::Level::step(const Slope& slope) {
    int32_t change = static_cast<int32_t>(7 - slope.step);
    if (slope.isDecreasing != slope.isNegative) {
        change = ~change; // -8 to -5
    }
    change *= 1 << (slope.shift < 11 ? 11 - slope.shift : 0);
    uint32_t increment = 0x8000U >> (slope.shift > 11 ? slope.shift - 11 : 0);
    if (slope.isExponential) {
        if (slope.isDecreasing) {
            change = (change * value) >> 15;
        } else if (value > 0x6000) { // not a real exponential: just slower near the top
            if (slope.shift < 10) {
                change >>= 2;
            } else if (slope.shift > 10) {
                increment >>= 2;
            } else {
                change >>= 1;
                increment >>= 1;
            }
        }
    }
    if (!slope.isFrozen) {
        increment = std::max(increment, 1U);
    }
    counter += increment;
    if ((counter & 0x8000) == 0) {
        return;
    }
    counter = 0;
    const int32_t next = value + change;
    if (!slope.isDecreasing) {
        value = saturate(next);
    } else if (slope.isNegative) {
        value = static_cast<int16_t>(std::clamp(next, -0x8000, 0));
    } else {
        value = static_cast<int16_t>(std::max(next, 0));
    }
}

void Spu::Level::follow(uint16_t volumeRegister) {
    if ((volumeRegister & 0x8000) == 0) {
        value = static_cast<int16_t>(volumeRegister << 1);
        counter = 0;
        return;
    }
    const uint32_t rate = volumeRegister & 0x7F;
    step({.shift = rate >> 2,
          .step = rate & 3,
          .isExponential = (volumeRegister & 0x4000) != 0,
          .isDecreasing = (volumeRegister & 0x2000) != 0,
          .isNegative = (volumeRegister & 0x1000) != 0,
          .isFrozen = rate == 0x7F});
}

void Spu::updateEnvelope(Voice& voice, std::size_t index) {
    const uint32_t base = static_cast<uint32_t>(index) * kVoiceStride;
    const uint32_t low = reg(base + kVoiceAttackDecay);
    const uint32_t high = reg(base + kVoiceSustainRelease);
    const auto enter = [&voice](Phase phase) {
        voice.phase = phase;
        voice.envelope.counter = 0;
    };
    Level& level = voice.envelope;
    switch (voice.phase) {
    case Phase::Off: break;
    case Phase::Attack:
        level.step({.shift = (low >> 10) & 0x1F,
                    .step = (low >> 8) & 3,
                    .isExponential = (low & 0x8000) != 0,
                    .isFrozen = ((low >> 8) & 0x7F) == 0x7F});
        if (level.value == 0x7FFF) {
            enter(Phase::Decay);
        }
        break;
    case Phase::Decay: {
        level.step({.shift = (low >> 4) & 0xF, .isExponential = true, .isDecreasing = true});
        const auto sustain = static_cast<int32_t>(((low & 0xF) + 1) * 0x800);
        if (level.value <= sustain) {
            enter(Phase::Sustain);
        }
        break;
    }
    case Phase::Sustain: // until the key is released
        level.step({.shift = (high >> 8) & 0x1F,
                    .step = (high >> 6) & 3,
                    .isExponential = (high & 0x8000) != 0,
                    .isDecreasing = (high & 0x4000) != 0,
                    .isFrozen = ((high >> 6) & 0x7F) == 0x7F});
        break;
    case Phase::Release:
        level.step({.shift = high & 0x1F,
                    .isExponential = (high & 0x20) != 0,
                    .isDecreasing = true,
                    .isFrozen = (high & 0x1F) == 0x1F});
        if (level.value == 0) {
            enter(Phase::Off);
        }
        break;
    }
}

// --- Voices ---

void Spu::updateKeys() {
    for (std::size_t i = 0; i < voices_.size(); ++i) {
        Voice& voice = voices_[i];
        const uint32_t bit = 1U << i;
        if ((pendingKeyOff_ & bit) != 0 && voice.phase != Phase::Off) {
            voice.phase = Phase::Release;
            voice.envelope.counter = 0;
        }
        if ((pendingKeyOn_ & bit) != 0) {
            voice.phase = Phase::Attack;
            voice.envelope = {};
            voice.address = toBytes(reg(static_cast<uint32_t>(i) * kVoiceStride + kVoiceStart)) &
                            ~(kBlockSize - 1);
            voice.hasBlock = false;
            voice.position = 0;
            voice.decoded.fill(0);
            ended_ &= ~bit;
        }
    }
    pendingKeyOn_ = 0;
    pendingKeyOff_ = 0;
}

void Spu::loadBlock(Voice& voice) {
    constexpr std::array<int32_t, 5> kPrevious{0, 60, 115, 98, 122};
    constexpr std::array<int32_t, 5> kBeforePrevious{0, 0, -52, -55, -60};

    checkInterrupt(voice.address, kBlockSize);
    const uint8_t* block = &ram_[voice.address];
    const uint32_t shift = (block[0] & 0xF) > 12 ? 9 : block[0] & 0xF;
    const std::size_t filter = std::min((block[0] >> 4) & 7, 4);
    voice.flags = block[1];
    if ((voice.flags & kLoopStart) != 0) {
        voice.loopAddress = voice.address;
    }
    auto& decoded = voice.decoded;
    std::copy_n(decoded.end() - 3, 3, decoded.begin());
    for (std::size_t i = 0; i < kBlockSamples; ++i) {
        const uint32_t nibble = (uint32_t{block[2 + i / 2]} >> (i % 2 * 4)) & 0xF;
        const int32_t delta = static_cast<int16_t>(nibble << 12) >> shift;
        const int32_t prediction =
            (decoded[i + 2] * kPrevious[filter] + decoded[i + 1] * kBeforePrevious[filter] + 32) >>
            6;
        decoded[i + 3] = saturate(delta + prediction);
    }
    voice.hasBlock = true;
}

void Spu::endBlock(std::size_t index) {
    Voice& voice = voices_[index];
    voice.hasBlock = false;
    if ((voice.flags & kLoopEnd) == 0) {
        voice.address = (voice.address + kBlockSize) % kRamSize;
        return;
    }
    ended_ |= 1U << index;
    voice.address = voice.loopAddress & ~(kBlockSize - 1);
    if ((voice.flags & kLoopRepeat) == 0) {
        voice.phase = Phase::Off;
        voice.envelope = {};
    }
}

int16_t Spu::interpolate(const Voice& voice) const {
    const auto& gauss = spu_tables::kGauss;
    const std::size_t fraction = (voice.position >> 4) & 0xFF;
    const int16_t* samples = &voice.decoded[voice.position >> 12]; // 4, the oldest first
    return saturate(scale(samples[0], gauss[0x0FF - fraction]) +
                    scale(samples[1], gauss[0x1FF - fraction]) +
                    scale(samples[2], gauss[0x100 + fraction]) +
                    scale(samples[3], gauss[fraction]));
}

void Spu::advanceVoice(std::size_t index) {
    Voice& voice = voices_[index];
    uint32_t step = reg(static_cast<uint32_t>(index) * kVoiceStride + kVoicePitch);
    if (index > 0 && ((voiceBits(kPitchModulation) >> index) & 1) != 0) {
        // The previous voice changes the pitch, from 0 to twice the normal value.
        const int32_t factor = voices_[index - 1].output + 0x8000;
        step = static_cast<uint32_t>((static_cast<int16_t>(step) * factor) >> 15) & 0xFFFF;
    }
    voice.position += std::min(step, 0x4000U);
    constexpr uint32_t kBlockLength = kBlockSamples << 12;
    if (voice.position >= kBlockLength) {
        voice.position -= kBlockLength;
        endBlock(index);
    }
}

// Voices read their samples even when they are silent, which matters for interrupts.
void Spu::playVoice(std::size_t index) {
    Voice& voice = voices_[index];
    if (!voice.hasBlock) {
        loadBlock(voice);
    }
    const bool isNoise = ((voiceBits(kNoiseOn) >> index) & 1) != 0;
    const int16_t source = isNoise ? noise_ : interpolate(voice);
    voice.output = static_cast<int16_t>(scale(source, voice.envelope.value));
    updateEnvelope(voice, index);
    advanceVoice(index);

    const uint32_t base = static_cast<uint32_t>(index) * kVoiceStride;
    voice.left.follow(reg(base + kVoiceLeft));
    voice.right.follow(reg(base + kVoiceRight));
}

void Spu::updateNoise() {
    const uint32_t control = reg(kControl);
    const auto period = static_cast<int32_t>(0x20000U >> ((control >> 10) & 0xF));
    noiseTimer_ -= static_cast<int32_t>(4 + ((control >> 8) & 3));
    if (noiseTimer_ < 0) {
        const auto bits = static_cast<uint32_t>(noise_);
        const uint32_t parity = ((bits >> 15) ^ (bits >> 12) ^ (bits >> 11) ^ (bits >> 10) ^ 1) & 1;
        noise_ = static_cast<int16_t>((bits << 1) | parity);
        noiseTimer_ += period;
        if (noiseTimer_ < 0) {
            noiseTimer_ += period;
        }
    }
}

// The first 4 KB of the RAM record the external input, which is silent, and two voices.
void Spu::writeCapture() {
    const std::array<int16_t, 4> values{0, 0, voices_[1].output, voices_[3].output};
    const bool canInterrupt = (reg(kRamControl) & 0xC) != 0;
    const bool hadInterrupt = hasInterrupt_;
    for (uint32_t i = 0; i < values.size(); ++i) {
        writeRam(i * kCaptureSize + captureOffset_, values[i]);
    }
    if (!canInterrupt) {
        hasInterrupt_ = hadInterrupt;
    }
    captureOffset_ = (captureOffset_ + 2) % kCaptureSize;
}

// --- Reverb ---

// The reverb runs at half the sample rate, one side after the other.
Spu::Sample Spu::playReverb(int16_t left, int16_t right) {
    const auto push = [](auto& history, int16_t value) {
        std::copy_backward(history.begin(), history.end() - 1, history.end());
        history.front() = value;
    };
    push(reverb_[0].input, left);
    push(reverb_[1].input, right);

    ReverbChannel& active = reverb_[isReverbRight_ ? 1 : 0];
    int32_t input = 0;
    for (std::size_t tap = 0; tap < kFilterTaps; ++tap) {
        input += active.input[tap] * spu_tables::kReverbFilter[tap];
    }
    push(active.output, reverbStep(isReverbRight_, saturate(input >> 15)));

    // Back to the full rate: the same filter, with a 0 between samples and twice the gain. The
    // odd coefficients are 0, except for the one in the middle, which becomes 1.
    std::array<int16_t, 2> output{};
    for (std::size_t side = 0; side < output.size(); ++side) {
        const auto& history = reverb_[side].output;
        if ((side == 1) == isReverbRight_) {
            int32_t sum = 0;
            for (std::size_t i = 0; i < history.size(); ++i) {
                sum += history[i] * spu_tables::kReverbFilter[i * 2];
            }
            output[side] = saturate(sum >> 14);
        } else {
            output[side] = history[kFilterTaps / 4];
        }
    }

    if (isReverbRight_) {
        reverbPosition_ += 2;
        if (reverbPosition_ >= kRamSize) {
            reverbPosition_ = toBytes(reg(kReverbStart));
        }
    }
    isReverbRight_ = !isReverbRight_;
    return {static_cast<int16_t>(scale(output[0], signedReg(kReverbLeft))),
            static_cast<int16_t>(scale(output[1], signedReg(kReverbRight)))};
}

// `offset` is in bytes from the current position. The buffer goes from its start register to
// the end of the RAM, and wraps.
uint32_t Spu::reverbAddress(int32_t offset) const {
    const auto start = static_cast<int32_t>(toBytes(reg(kReverbStart)));
    const int32_t size = static_cast<int32_t>(kRamSize) - start;
    int32_t relative = (static_cast<int32_t>(reverbPosition_) - start + offset) % size;
    if (relative < 0) {
        relative += size;
    }
    return static_cast<uint32_t>(start + relative);
}

int16_t Spu::reverbStep(bool isRight, int16_t input) {
    const uint32_t side = isRight ? 2 : 0;
    const uint32_t otherSide = 2 - side;
    const bool isWriting = (reg(kControl) & kReverbWrites) != 0;
    const auto address = [this](uint32_t offset) {
        return static_cast<int32_t>(toBytes(reg(offset)));
    };
    const auto read = [this](int32_t offset) { return readRam(reverbAddress(offset)); };
    const auto write = [this, isWriting](int32_t offset, int16_t value) {
        if (isWriting) {
            writeRam(reverbAddress(offset), value);
        }
    };

    const int32_t source = scale(input, signedReg(kReverbInputVolume + side));

    // Reflections on two walls, which absorb the high frequencies.
    const auto reflect = [&](uint32_t from, uint32_t to) {
        const int16_t volume = signedReg(kReflectVolume1);
        const int16_t previous = read(address(to) - 2);
        const int32_t incoming =
            saturate(source + scale(read(address(from)), signedReg(kReflectVolume2)));
        int32_t result = scale(incoming - previous, volume) + previous;
        if (volume == -0x8000) {
            result = -result; // a quirk of the hardware
        }
        write(address(to), saturate(result));
    };
    reflect(kSameSideRead + side, kSameSideWrite + side);
    reflect(kOtherSideRead + otherSide, kOtherSideWrite + side);

    int32_t echoes = 0;
    for (uint32_t i = 0; i < kCombAddresses.size(); ++i) {
        echoes += scale(read(address(kCombAddresses[i] + side)), signedReg(kCombVolumes + i * 2));
    }
    int16_t output = saturate(echoes);

    // All-pass filters multiply the echoes.
    const auto diffuse = [&](uint32_t to, uint32_t delay, uint32_t volumeOffset) {
        const int16_t volume = signedReg(volumeOffset);
        const int16_t delayed = read(address(to) - address(delay));
        const int16_t stored = saturate(output - scale(delayed, volume));
        write(address(to), stored);
        output = saturate(scale(stored, volume) + delayed);
    };
    diffuse(kAllPass1Address + side, kAllPass1Offset, kAllPass1Volume);
    diffuse(kAllPass2Address + side, kAllPass2Offset, kAllPass2Volume);
    return output;
}

// --- Output ---

Spu::Sample Spu::clockSample() {
    appliedControl_ = reg(kControl);
    updateKeys();
    updateNoise();

    int32_t left = 0;
    int32_t right = 0;
    int32_t reverbLeft = 0;
    int32_t reverbRight = 0;
    const uint32_t reverbVoices = voiceBits(kReverbOn);
    for (std::size_t i = 0; i < voices_.size(); ++i) {
        playVoice(i);
        const Voice& voice = voices_[i];
        const int32_t voiceLeft = scale(voice.output, voice.left.value);
        const int32_t voiceRight = scale(voice.output, voice.right.value);
        left += voiceLeft;
        right += voiceRight;
        if (((reverbVoices >> i) & 1) != 0) {
            reverbLeft += voiceLeft;
            reverbRight += voiceRight;
        }
    }
    writeCapture();
    if ((reg(kControl) & kUnmute) == 0) {
        left = 0;
        right = 0;
        reverbLeft = 0;
        reverbRight = 0;
    }
    const Sample reverb = playReverb(saturate(reverbLeft), saturate(reverbRight));
    mainLeft_.follow(reg(kMainLeft));
    mainRight_.follow(reg(kMainRight));
    return {static_cast<int16_t>(scale(saturate(left + reverb.left), mainLeft_.value)),
            static_cast<int16_t>(scale(saturate(right + reverb.right), mainRight_.value))};
}

void Spu::run(uint32_t clocks) {
    clocks_ += clocks;
    while (clocks_ >= kClocksPerSample) {
        clocks_ -= kClocksPerSample;
        const Sample sample = clockSample();
        if (outputSize_ < output_.size()) {
            output_[outputSize_++] = sample.left;
            output_[outputSize_++] = sample.right;
        }
    }
}

} // namespace emu::zn2
