#include "machines/cps1/ym2151.hpp"

#include "machines/cps1/ym2151_tables.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace emu::cps1 {
namespace {

// Registers. Those from $20 have one byte per channel, those from $40 one per operator.
constexpr uint8_t kTest = 0x01;
constexpr uint8_t kKeyOn = 0x08;
constexpr uint8_t kNoise = 0x0F;
constexpr uint8_t kTimerAHigh = 0x10;
constexpr uint8_t kTimerALow = 0x11;
constexpr uint8_t kTimerB = 0x12;
constexpr uint8_t kTimerControl = 0x14;
constexpr uint8_t kLfoRate = 0x18;
constexpr uint8_t kLfoDepth = 0x19;
constexpr uint8_t kLfoWaveform = 0x1B;
constexpr uint8_t kPanFeedbackAlgorithm = 0x20;
constexpr uint8_t kKeyCode = 0x28;
constexpr uint8_t kKeyFraction = 0x30;
constexpr uint8_t kLfoSensitivity = 0x38;
constexpr uint8_t kDetuneMultiple = 0x40;
constexpr uint8_t kTotalLevel = 0x60;
constexpr uint8_t kKeyScaleAttack = 0x80;
constexpr uint8_t kTremoloDecay = 0xA0;
constexpr uint8_t kDetune2SustainRate = 0xC0;
constexpr uint8_t kSustainLevelRelease = 0xE0;

constexpr uint32_t kM1 = 0;
constexpr uint32_t kM2 = 8;
constexpr uint32_t kC1 = 16;
constexpr uint32_t kC2 = 24;

constexpr uint32_t kNotesPerOctave = 768; // 12 semitones x 64
constexpr uint32_t kInstantAttackRate = 62;

constexpr uint32_t bits(uint32_t value, uint32_t first, uint32_t count) {
    return (value >> first) & ((1U << count) - 1);
}

// The chip's two ROMs. Sines are kept as attenuations, so that applying a volume is an
// addition: -log2(sin(x)) with 8 fractional bits, over a quarter of a period.
std::array<uint16_t, 256> makeSineTable() {
    std::array<uint16_t, 256> table{};
    for (std::size_t i = 0; i < table.size(); ++i) {
        const double angle = (static_cast<double>(i) + 0.5) * std::numbers::pi / 512;
        table[i] = static_cast<uint16_t>(std::lround(-std::log2(std::sin(angle)) * 256));
    }
    return table;
}

// 2^-x for the fractional part of an attenuation, on 13 bits.
std::array<uint16_t, 256> makePowerTable() {
    std::array<uint16_t, 256> table{};
    for (std::size_t i = 0; i < table.size(); ++i) {
        const double exponent = static_cast<double>(255 - i) / 256;
        table[i] = static_cast<uint16_t>(std::lround(std::exp2(exponent) * 1024) * 4);
    }
    return table;
}

const std::array<uint16_t, 256> kSine = makeSineTable();
const std::array<uint16_t, 256> kPower = makePowerTable();

// Change of attenuation in one of the 8 steps of an envelope cycle. Each hexadecimal digit
// is a step, the first one on the right.
uint32_t envelopeIncrement(uint32_t rate, uint32_t step) {
    constexpr std::array<uint32_t, 8> kSlowest{0x00000000, 0x00000000, 0x10101010, 0x10101010,
                                               0x10101010, 0x10101010, 0x11101110, 0x11101110};
    constexpr std::array<uint32_t, 4> kSlow{0x10101010, 0x10111010, 0x11101110, 0x11111110};
    constexpr std::array<uint32_t, 4> kFast{0x11111111, 0x21112111, 0x21212121, 0x22212221};
    if (rate >= 60) {
        return 8;
    }
    const uint32_t steps = rate < 8 ? kSlowest[rate] : rate < 48 ? kSlow[rate % 4] : kFast[rate % 4];
    const uint32_t increment = bits(steps, step * 4, 4);
    return rate < 48 ? increment : increment << (rate / 4 - 12);
}

// The external DAC takes a 10-bit mantissa and a 3-bit exponent.
int16_t convertToDac(int32_t value) {
    const int32_t clamped = std::clamp(value, -32768, 32767);
    const auto magnitude = static_cast<uint32_t>(clamped < 0 ? ~clamped : clamped);
    const int32_t lostBits = std::max(static_cast<int32_t>(std::bit_width(magnitude)) - 9, 0);
    return static_cast<int16_t>(clamped & ~((1 << lostBits) - 1));
}

} // namespace

void Ym2151::reset() {
    registers_.fill(0);
    std::fill_n(registers_.begin() + kPanFeedbackAlgorithm, kChannels, uint8_t{0xC0});
    address_ = 0;
    tremoloDepth_ = 0;
    vibratoDepth_ = 0;
    registersChanged_ = true;
    operators_.fill({});
    feedback_ = {};
    sampleCounter_ = 0;
    envelopeDivider_ = 0;
    envelopeCounter_ = 0;
    noiseShifter_ = 1;
    noiseCounter_ = 0;
    noiseOutput_ = false;
    lfoCounter_ = 0;
    lfoStep_ = 0;
    lfoNoise_ = 0;
    lfoNextNoise_ = 0;
    tremolo_ = 0;
    vibrato_ = 0;
    timerA_ = {};
    timerB_ = {};
    timerFlags_ = 0;
    timerKeysOn_ = false;
    clocks_ = 0;
    busyClocks_ = 0;
    sample_ = {};
}

// --- Registers ---

void Ym2151::writeData(uint8_t value) {
    busyClocks_ = kClocksPerSample;
    if (address_ == kLfoDepth) {
        ((value & 0x80) != 0 ? vibratoDepth_ : tremoloDepth_) = value & 0x7F;
        return;
    }
    registers_[address_] = value;
    if (address_ == kKeyOn) {
        const uint32_t channel = value & 7U;
        operators_[channel + kM1].keyRegister = (value & 0x08) != 0;
        operators_[channel + kC1].keyRegister = (value & 0x10) != 0;
        operators_[channel + kM2].keyRegister = (value & 0x20) != 0;
        operators_[channel + kC2].keyRegister = (value & 0x40) != 0;
    } else if (address_ == kTimerControl) {
        writeTimerControl(value);
    } else if (address_ >= kPanFeedbackAlgorithm) {
        registersChanged_ = true;
    }
}

uint8_t Ym2151::readStatus() const {
    return static_cast<uint8_t>(timerFlags_ | (busyClocks_ != 0 ? 0x80 : 0));
}

// Bits 0-1 run timers A and B, bits 2-3 let them set their flag, bits 4-5 clear the flags.
void Ym2151::writeTimerControl(uint8_t value) {
    timerFlags_ = static_cast<uint8_t>(timerFlags_ & ~(value >> 4));
    const auto control = [](Timer& timer, bool run, uint32_t period) {
        if (run && !timer.isRunning) {
            timer.remaining = period;
        }
        timer.isRunning = run;
    };
    control(timerA_, (value & 1) != 0,
            1024U - (registers_[kTimerAHigh] * 4U + (registers_[kTimerALow] & 3U)));
    control(timerB_, (value & 2) != 0, 256U - registers_[kTimerB]);
}

// --- Decoding ---

// Octave (3 bits), note (4 bits) and fraction (6 bits).
uint32_t Ym2151::channelKeyCode(uint32_t channel) const {
    return (bits(registers_[kKeyCode + channel], 0, 7) << 6) |
           (registers_[kKeyFraction + channel] >> 2U);
}

namespace {

// Notes 3, 7, 11 and 15 of an octave are unused: 3/4 of the codes give 12 semitones.
constexpr uint32_t removeKeyCodeGaps(uint32_t note) { return note - note / 4; }

// Coarse detune (DT2): 0, 600, 781 and 950 cents, in 1/64 of a semitone.
constexpr std::array<uint32_t, 4> kDetune2{0, 384, 500, 608};

uint32_t basePhaseStep(uint32_t keyCode, int32_t delta) {
    constexpr auto kOctave = static_cast<int32_t>(kNotesPerOctave);
    auto octave = static_cast<int32_t>(keyCode >> 10);
    int32_t note =
        static_cast<int32_t>(removeKeyCodeGaps(bits(keyCode, 6, 4)) * 64 + (keyCode & 63)) + delta;
    while (note < 0) {
        note += kOctave;
        --octave;
    }
    while (note >= kOctave) {
        note -= kOctave;
        ++octave;
    }
    if (octave < 0) {
        octave = 0;
        note = 0;
    } else if (octave > 7) {
        octave = 7;
        note = kOctave - 1;
    }
    return (ym2151_tables::kPhaseSteps[static_cast<std::size_t>(note)] * 32U) >> (7 - octave);
}

} // namespace

// The 32 key codes (4 per octave) that scale fine detune and envelope rates.
uint32_t Ym2151::envelopeKeyCode(uint32_t channel, uint32_t index) const {
    const uint32_t keyCode = channelKeyCode(channel);
    const uint32_t notes = (keyCode >> 10) * kNotesPerOctave +
                           removeKeyCodeGaps(bits(keyCode, 6, 4)) * 64 + (keyCode & 63);
    const uint32_t detune2 = kDetune2[registers_[kDetune2SustainRate + index] >> 6];
    return std::min((notes + detune2) / (kNotesPerOctave / 4), 31U);
}

uint32_t Ym2151::phaseStep(uint32_t channel, uint32_t index, int32_t vibrato) const {
    auto delta = static_cast<int32_t>(kDetune2[registers_[kDetune2SustainRate + index] >> 6]);
    const uint32_t sensitivity = bits(registers_[kLfoSensitivity + channel], 4, 3);
    if (sensitivity >= 6) {
        delta += vibrato * (1 << (sensitivity - 5));
    } else if (sensitivity != 0) {
        delta += vibrato >> (6 - sensitivity);
    }
    uint32_t step = basePhaseStep(channelKeyCode(channel), delta);

    const uint32_t detuneMultiple = registers_[kDetuneMultiple + index];
    const uint32_t detune =
        ym2151_tables::kDetune[envelopeKeyCode(channel, index)][bits(detuneMultiple, 4, 2)];
    step = (detuneMultiple & 0x40) != 0 ? step - detune : step + detune;

    const uint32_t multiple = detuneMultiple & 0x0F;
    return multiple == 0 ? step >> 1 : step * multiple;
}

void Ym2151::decodeOperators() {
    for (uint32_t index = 0; index < kOperators; ++index) {
        Operator& op = operators_[index];
        const uint32_t channel = index % kChannels;
        op.phaseStep = phaseStep(channel, index, 0);
        op.totalLevel = bits(registers_[kTotalLevel + index], 0, 7) << 3;

        const uint32_t sustainRelease = registers_[kSustainLevelRelease + index];
        const uint32_t sustain = sustainRelease >> 4;
        op.sustainLevel = (sustain == 15 ? 31 : sustain) << 5;

        const uint32_t keyScaleAttack = registers_[kKeyScaleAttack + index];
        const uint32_t boost = envelopeKeyCode(channel, index) >> (3 - (keyScaleAttack >> 6));
        const auto scaledRate = [boost](uint32_t rate) {
            return rate == 0 ? 0 : std::min(rate + boost, 63U);
        };
        op.rates[Attack] = scaledRate(bits(keyScaleAttack, 0, 5) * 2);
        op.rates[Decay] = scaledRate(bits(registers_[kTremoloDecay + index], 0, 5) * 2);
        op.rates[Sustain] = scaledRate(bits(registers_[kDetune2SustainRate + index], 0, 5) * 2);
        op.rates[Release] = scaledRate((sustainRelease & 0x0F) * 4 + 2);
    }
}

// --- Clocking ---

bool Ym2151::advance(uint32_t clocks) {
    busyClocks_ -= std::min(busyClocks_, clocks);
    clocks_ += clocks;
    if (clocks_ < kClocksPerSample) {
        return false;
    }
    clocks_ -= kClocksPerSample;
    clockSample();
    return true;
}

void Ym2151::clockSample() {
    if (registersChanged_) {
        decodeOperators();
        registersChanged_ = false;
    }
    clockKeys();
    ++sampleCounter_;
    // Envelopes move every third sample.
    envelopeDivider_ = (envelopeDivider_ + 1) % 3;
    if (envelopeDivider_ == 0) {
        ++envelopeCounter_;
    }
    clockNoise();
    clockLfo();

    const bool holdPhases = (registers_[kTest] & 0x08) != 0;
    for (uint32_t index = 0; index < kOperators; ++index) {
        Operator& op = operators_[index];
        if (envelopeDivider_ == 0) {
            clockEnvelope(op, envelopeCounter_);
        }
        const uint32_t channel = index % kChannels;
        const bool hasVibrato =
            vibrato_ != 0 && (registers_[kLfoSensitivity + channel] & 0x70) != 0;
        op.phase = (holdPhases ? 0 : op.phase) +
                   (hasVibrato ? phaseStep(channel, index, vibrato_) : op.phaseStep);
    }

    int32_t left = 0;
    int32_t right = 0;
    for (uint32_t channel = 0; channel < kChannels; ++channel) {
        const int32_t output = channelOutput(channel);
        const uint32_t pan = registers_[kPanFeedbackAlgorithm + channel];
        left += (pan & 0x40) != 0 ? output : 0;
        right += (pan & 0x80) != 0 ? output : 0;
    }
    sample_ = {convertToDac(left), convertToDac(right)};
    clockTimers();
}

void Ym2151::clockKeys() {
    for (Operator& op : operators_) {
        const bool key = op.keyRegister || timerKeysOn_;
        if (key && !op.isKeyed && op.state != Attack) {
            op.state = Attack;
            op.phase = 0;
            if (op.rates[Attack] >= kInstantAttackRate) {
                op.attenuation = 0;
            }
        } else if (!key && op.isKeyed) {
            op.state = Release;
        }
        op.isKeyed = key;
    }
    timerKeysOn_ = false;
}

void Ym2151::clockNoise() {
    const uint32_t period = 31 - bits(registers_[kNoise], 0, 5);
    for (int i = 0; i < 2; ++i) {
        const uint32_t input = bits(noiseShifter_, 16, 1) ^ bits(noiseShifter_, 13, 1) ^ 1U;
        noiseShifter_ = (noiseShifter_ << 1) | input;
        if (noiseCounter_++ >= period) {
            noiseCounter_ = 0;
            noiseOutput_ = bits(noiseShifter_, 17, 1) != 0;
        }
    }
}

void Ym2151::clockLfo() {
    const uint32_t rate = registers_[kLfoRate];
    lfoCounter_ += (0x10 | (rate & 0x0F)) << (rate >> 4);
    if ((registers_[kTest] & 0x02) != 0) {
        lfoCounter_ = 0;
    }
    const auto step = static_cast<uint8_t>(lfoCounter_ >> 22);
    if (step != lfoStep_) {
        lfoStep_ = step;
        lfoNoise_ = lfoNextNoise_;
    }
    lfoNextNoise_ = static_cast<uint8_t>(noiseShifter_ >> 17);

    uint8_t amplitude = 0;
    uint8_t pitch = 0; // signed
    switch (registers_[kLfoWaveform] & 3) {
    case 0: // sawtooth
        amplitude = static_cast<uint8_t>(~step);
        pitch = step;
        break;
    case 1: // square
        amplitude = step < 0x80 ? 0xFF : 0;
        pitch = step < 0x80 ? 0x7F : 0x80;
        break;
    case 2: // triangle
        amplitude = static_cast<uint8_t>((step < 0x80 ? ~step : step) << 1);
        pitch = static_cast<uint8_t>((step & 0x40) != 0 ? amplitude : ~amplitude);
        break;
    default:
        amplitude = lfoNoise_;
        pitch = lfoNoise_;
        break;
    }
    tremolo_ = (uint32_t{amplitude} * tremoloDepth_) >> 7;
    vibrato_ = (static_cast<int8_t>(pitch) * int32_t{vibratoDepth_}) >> 7;
}

void Ym2151::clockEnvelope(Operator& op, uint32_t counter) {
    if (op.state == Attack && op.attenuation == 0) {
        op.state = Decay;
    }
    if (op.state == Decay && op.attenuation >= op.sustainLevel) {
        op.state = Sustain;
    }
    const uint32_t rate = op.rates[op.state];
    const uint32_t shift = rate / 4;
    const uint32_t scaled = counter << shift; // moves when the low 11 bits are 0
    if (bits(scaled, 0, 11) != 0) {
        return;
    }
    const uint32_t increment = envelopeIncrement(rate, bits(scaled, std::max(shift, 11U), 3));
    if (op.state != Attack) {
        op.attenuation = std::min(op.attenuation + increment, kMaxAttenuation);
    } else if (rate < kInstantAttackRate) {
        // Exponential: the step is proportional to the distance left.
        op.attenuation -= ((op.attenuation + 1) * increment + 15) >> 4;
    }
}

void Ym2151::clockTimers() {
    const uint32_t control = registers_[kTimerControl];
    if (timerA_.isRunning && --timerA_.remaining == 0) {
        timerA_.remaining = 1024U - (registers_[kTimerAHigh] * 4U + (registers_[kTimerALow] & 3U));
        timerFlags_ |= static_cast<uint8_t>(bits(control, 2, 1));
        timerKeysOn_ = (control & 0x80) != 0;
    }
    // Timer B counts the ticks of a free-running divider by 16.
    if (sampleCounter_ % 16 == 0 && timerB_.isRunning && --timerB_.remaining == 0) {
        timerB_.remaining = 256U - registers_[kTimerB];
        timerFlags_ |= static_cast<uint8_t>(bits(control, 3, 1) << 1);
    }
}

// --- Output ---

uint32_t Ym2151::envelope(uint32_t index, uint32_t tremolo) const {
    const Operator& op = operators_[index];
    const bool hasTremolo = (registers_[kTremoloDecay + index] & 0x80) != 0;
    return std::min(op.attenuation + op.totalLevel + (hasTremolo ? tremolo : 0), kMaxAttenuation);
}

// Signed 14-bit value.
int32_t Ym2151::operatorOutput(uint32_t index, int32_t modulation, uint32_t tremolo) const {
    const uint32_t phase = (operators_[index].phase >> 10) + static_cast<uint32_t>(modulation);
    const uint32_t quarter = (phase & 0x100) != 0 ? ~phase : phase;
    const uint32_t attenuation = kSine[quarter & 0xFF] + envelope(index, tremolo) * 4;
    const int32_t value = kPower[attenuation & 0xFF] >> (attenuation >> 8);
    return (phase & 0x200) != 0 ? -value : value;
}

int32_t Ym2151::noiseOutput(uint32_t index, uint32_t tremolo) const {
    const auto value = static_cast<int32_t>((kMaxAttenuation - envelope(index, tremolo)) * 2);
    return noiseOutput_ ? -value : value;
}

int32_t Ym2151::channelOutput(uint32_t channel) {
    const uint32_t control = registers_[kPanFeedbackAlgorithm + channel];
    const uint32_t sensitivity = registers_[kLfoSensitivity + channel] & 3U;
    const uint32_t tremolo = sensitivity == 0 ? 0 : tremolo_ << (sensitivity - 1);

    const uint32_t feedbackLevel = bits(control, 3, 3);
    std::array<int32_t, 2>& history = feedback_[channel];
    const int32_t feedback =
        feedbackLevel == 0 ? 0 : (history[0] + history[1]) >> (10 - feedbackLevel);
    const int32_t m1 = operatorOutput(channel + kM1, feedback, tremolo);
    history = {history[1], m1};

    const auto c1 = [&](int32_t input) {
        return operatorOutput(channel + kC1, input >> 1, tremolo);
    };
    const auto m2 = [&](int32_t input) {
        return operatorOutput(channel + kM2, input >> 1, tremolo);
    };
    const auto c2 = [&](int32_t input) {
        if (channel == 7 && (registers_[kNoise] & 0x80) != 0) {
            return noiseOutput(channel + kC2, tremolo);
        }
        return operatorOutput(channel + kC2, input >> 1, tremolo);
    };
    switch (control & 7) {
    case 0: return c2(m2(c1(m1)));
    case 1: return c2(m2(m1 + c1(0)));
    case 2: return c2(m1 + m2(c1(0)));
    case 3: return c2(c1(m1) + m2(0));
    case 4: return c1(m1) + c2(m2(0));
    case 5: return c1(m1) + m2(m1) + c2(m1);
    case 6: return c1(m1) + m2(0) + c2(0);
    default: return m1 + c1(0) + m2(0) + c2(0);
    }
}

} // namespace emu::cps1
