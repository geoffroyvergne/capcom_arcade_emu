#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace emu::cps2 {

// Capcom QSound sound chip (DL-1425): a DSP16A with a fixed program, reproduced here at the
// level of its samples. It plays 16 PCM voices with their own pitch, volume, position and echo
// level, and 3 ADPCM voices. Each speaker gets a dry mix, and a wet mix that passes through a
// filter to place sounds outside of the speakers. Registers are words of the DSP's RAM:
//   $00-$7F  PCM voices, 8 registers each: bank of the *next* voice, address, rate (4.12),
//            address fraction, loop length, end address, volume, unused
//   $80-$92  positions of the 16 PCM and 3 ADPCM voices: $110 (left) to $130 (right) with
//            spatial effect, $140 to $160 without
//   $93      echo feedback
//   $BA-$C9  echo levels of the PCM voices
//   $CA-$D5  ADPCM voices, 4 registers each: start address, end address, bank, volume
//   $D6-$D8  ADPCM start flags
//   $D9      end of the echo buffer
//   $DA-$DD  filters: left wet, left dry, right wet, right dry (dry: mode 2 only)
//   $DE-$E1  delays, in samples: same order
//   $E2      set to apply new delays
//   $E3      address of the DSP routine to run
//   $E4-$E7  output volumes: same order as the filters
class QSound {
public:
    static constexpr uint32_t kClockHz = 60'000'000;
    static constexpr uint32_t kClocksPerSample = 2 * 1248; // 24038 Hz

    struct Sample {
        int16_t left = 0;
        int16_t right = 0;
    };

    // `samples` holds signed 8-bit PCM; it must outlive the chip. Addresses past the end wrap.
    explicit QSound(std::span<const uint8_t> samples);

    void reset();

    // Bus ports: 0 and 1 are the high and low bytes of a word, 2 writes it to a register.
    void write(uint32_t port, uint8_t value);
    // Bit 7 is set when the chip accepts a new register write.
    uint8_t readStatus() const { return isReady_ ? 0x80 : 0x00; }

    void writeRegister(uint8_t number, uint16_t value);

    // Runs the DSP for kClocksPerSample.
    Sample clockSample();

private:
    static constexpr std::size_t kPcmVoices = 16;
    static constexpr std::size_t kAdpcmVoices = 3;
    static constexpr std::size_t kVoices = kPcmVoices + kAdpcmVoices;
    static constexpr std::size_t kMaxTaps = 95;
    static constexpr std::size_t kDelaySize = 51;
    static constexpr std::size_t kMaxEcho = 1024;

    // Parts of the DSP program that take whole samples.
    enum class Routine : uint8_t { Initialize, LoadFilters, Play };

    struct Adpcm {
        int16_t volume = 0;
        int16_t stepSize = 0;
        uint16_t address = 0;
    };

    struct Filter {
        std::array<int16_t, kMaxTaps> taps{};
        std::array<int16_t, kMaxTaps - 1> history{};
        std::size_t position = 0; // of the oldest sample

        int16_t apply(int16_t input, std::size_t tapCount);
    };

    struct Delay {
        std::array<int16_t, kDelaySize> line{};
        std::size_t writeAt = 0;
        std::size_t readAt = 0;

        void setLength(uint16_t samples);
        int16_t apply(int16_t input);
    };

    struct Echo {
        std::array<int16_t, kMaxEcho> line{};
        std::size_t position = 0;
        int16_t last = 0;
    };

    // One for each speaker.
    struct Channel {
        Filter wetFilter;
        Filter dryFilter;
        Delay wetDelay;
        Delay dryDelay;
    };

    int16_t signedRegister(std::size_t number) const {
        return static_cast<int16_t>(registers_[number]);
    }
    void selectRoutine();
    void initialize();
    void loadFilters();
    void updateDelays();
    void play();
    int16_t readSample(uint16_t bank, uint16_t address) const;
    int16_t playPcm(std::size_t voice);
    void playAdpcm(std::size_t voice, bool isLowNibble);
    int16_t playEcho(int64_t input);
    int16_t mixChannel(std::size_t index, int16_t echo);

    std::span<const uint8_t> samples_;
    std::array<uint16_t, 256> registers_{};
    std::array<int16_t, kVoices> voiceOutputs_{};
    std::array<Adpcm, kAdpcmVoices> adpcm_{};
    std::array<Channel, 2> channels_{};
    Echo echo_;

    Routine routine_ = Routine::Initialize;
    bool isMode2_ = false;
    uint32_t step_ = 0; // samples since the routine started
    uint16_t dataLatch_ = 0;
    bool isReady_ = false;
    Sample output_;
};

} // namespace emu::cps2
