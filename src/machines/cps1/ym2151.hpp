#pragma once

#include <array>
#include <cstdint>

namespace emu::cps1 {

// Yamaha YM2151 (OPM): 8 FM channels of 4 operators, an LFO, noise and two timers.
//
// Works at the rate of the output samples, one every 64 clocks. Behaviour verified
// against ymfm by Aaron Giles.
class Ym2151 {
public:
    static constexpr uint32_t kClocksPerSample = 64;

    struct Sample {
        int16_t left = 0;
        int16_t right = 0;
        bool operator==(const Sample&) const = default;
    };

    Ym2151() { reset(); }

    void reset();

    void writeAddress(uint8_t address) { address_ = address; }
    void writeData(uint8_t value);
    // Bit 0: timer A, bit 1: timer B, bit 7: busy with the last write.
    uint8_t readStatus() const;
    bool interruptRequested() const { return (timerFlags_ != 0); }

    // Advances by up to one sample period. Returns true if this completes a sample, then
    // available from sample().
    bool advance(uint32_t clocks);
    Sample sample() const { return sample_; }

private:
    static constexpr uint32_t kChannels = 8;
    static constexpr uint32_t kOperators = 32;
    static constexpr uint32_t kMaxAttenuation = 0x3FF;

    enum EnvelopeState : uint8_t { Attack, Decay, Sustain, Release };

    // Numbered as in the registers: channel + 8 x (0: M1, 1: M2, 2: C1, 3: C2).
    struct Operator {
        uint32_t phase = 0; // 10.10 fixed point, on more bits
        uint32_t attenuation = kMaxAttenuation;
        EnvelopeState state = Release;
        bool keyRegister = false; // as last written to the key on register
        bool isKeyed = false;     // as seen by the envelope

        // Decoded from the registers.
        uint32_t phaseStep = 0; // without vibrato
        uint32_t totalLevel = 0;
        uint32_t sustainLevel = 0;
        std::array<uint32_t, 4> rates{}; // by EnvelopeState
    };

    struct Timer {
        bool isRunning = false;
        uint32_t remaining = 0;
    };

    uint32_t channelKeyCode(uint32_t channel) const;
    uint32_t phaseStep(uint32_t channel, uint32_t index, int32_t vibrato) const;
    uint32_t envelopeKeyCode(uint32_t channel, uint32_t index) const;
    void decodeOperators();
    void writeTimerControl(uint8_t value);

    void clockSample();
    void clockKeys();
    void clockNoise();
    void clockLfo();
    void clockEnvelope(Operator& op, uint32_t counter);
    void clockTimers();

    uint32_t envelope(uint32_t index, uint32_t tremolo) const;
    int32_t operatorOutput(uint32_t index, int32_t modulation, uint32_t tremolo) const;
    int32_t noiseOutput(uint32_t index, uint32_t tremolo) const;
    int32_t channelOutput(uint32_t channel);

    std::array<uint8_t, 256> registers_{};
    uint8_t address_ = 0;
    uint8_t tremoloDepth_ = 0; // both depths are written to register $19
    uint8_t vibratoDepth_ = 0;
    bool registersChanged_ = false;

    std::array<Operator, kOperators> operators_{};
    std::array<std::array<int32_t, 2>, kChannels> feedback_{}; // last outputs of M1

    uint32_t sampleCounter_ = 0;
    uint32_t envelopeDivider_ = 0;
    uint32_t envelopeCounter_ = 0;

    uint32_t noiseShifter_ = 1;
    uint32_t noiseCounter_ = 0;
    bool noiseOutput_ = false;

    uint32_t lfoCounter_ = 0;
    uint8_t lfoStep_ = 0;
    uint8_t lfoNoise_ = 0;
    uint8_t lfoNextNoise_ = 0;
    uint32_t tremolo_ = 0;
    int32_t vibrato_ = 0;

    Timer timerA_;
    Timer timerB_;
    uint8_t timerFlags_ = 0;
    bool timerKeysOn_ = false; // CSM mode: timer A plays all channels for one sample

    uint32_t clocks_ = 0; // since the last sample
    uint32_t busyClocks_ = 0;
    Sample sample_;
};

} // namespace emu::cps1
