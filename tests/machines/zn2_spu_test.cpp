#include "machines/zn2/zn2_spu.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <memory>
#include <numeric>
#include <random>
#include <span>
#include <utility>
#include <vector>

namespace {

using emu::zn2::Spu;

constexpr uint32_t kMainLeft = 0x180;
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

constexpr uint16_t kOn = 0xC000; // enabled, not muted
constexpr uint16_t kManualWrite = 0x10;
constexpr uint16_t kInterruptOn = 0x40;

constexpr uint16_t kFull = 0x3FFF; // fixed volume of $7FFE

constexpr uint32_t kSamples = 0x2000; // where the tests put their ADPCM data

struct SpuTest : testing::Test {
    SpuTest() {
        write(kControl, kOn);
        write(kMainLeft, kFull);
        write(kMainLeft + 2, kFull);
    }

    uint16_t read(uint32_t offset) const { return spu->readRegister(offset); }
    void write(uint32_t offset, uint32_t value) {
        spu->writeRegister(offset, static_cast<uint16_t>(value));
    }
    void voice(uint32_t index, uint32_t offset, uint32_t value) {
        write(index * 0x10 + offset, value);
    }
    int envelope(uint32_t index = 0) const {
        return static_cast<int16_t>(read(index * 0x10 + 0xC));
    }

    void upload(uint32_t address, std::span<const uint8_t> bytes) {
        write(kTransferAddress, address / 8);
        for (std::size_t i = 0; i < bytes.size(); i += 2) {
            spu->writeDma(static_cast<uint16_t>(bytes[i] | (bytes[i + 1] << 8)));
        }
    }
    // A block where all 28 values are the same nibble.
    static std::array<uint8_t, 16> block(int nibble, int flags, int shift = 0, int filter = 0) {
        std::array<uint8_t, 16> bytes{};
        bytes.fill(static_cast<uint8_t>(nibble * 0x11));
        bytes[0] = static_cast<uint8_t>(shift | (filter << 4));
        bytes[1] = static_cast<uint8_t>(flags);
        return bytes;
    }
    // A level that holds: instant attack, no decay, endless sustain, instant release.
    void startVoice(uint32_t index, uint32_t address, uint32_t pitch = 0x1000) {
        voice(index, 0x0, kFull);
        voice(index, 0x2, kFull);
        voice(index, 0x4, pitch);
        voice(index, 0x6, address / 8);
        voice(index, 0x8, 0x00FF);
        voice(index, 0xA, 0x1FC0);
        write(kKeyOn + index / 16 * 2, 1U << (index % 16));
    }
    Spu::Sample clock(int count = 1) {
        Spu::Sample sample;
        for (int i = 0; i < count; ++i) {
            sample = spu->clockSample();
        }
        return sample;
    }
    std::vector<int> record(int count) {
        std::vector<int> left;
        for (int i = 0; i < count; ++i) {
            left.push_back(spu->clockSample().left);
        }
        return left;
    }

    std::unique_ptr<Spu> spu = std::make_unique<Spu>();
};

// --- ADPCM ---

TEST_F(SpuTest, PlaysASteadyLevel) {
    upload(kSamples, block(7, 7));
    startVoice(0, kSamples);
    clock(100);
    EXPECT_NEAR(clock().left, 0x7000 * 0x7F80 / 0x8000, 12);
    EXPECT_NEAR(clock().right, 0x7000 * 0x7F80 / 0x8000, 12);
}

TEST_F(SpuTest, ShiftReducesTheLevelAndInvalidOnesActAs9) {
    const auto level = [this](int shift) {
        upload(kSamples, block(4, 7, shift));
        startVoice(0, kSamples);
        clock(100);
        return static_cast<int>(clock().left);
    };
    EXPECT_NEAR(level(2), 0x1000, 24);
    EXPECT_NEAR(level(9), 0x20, 7); // each of the 7 multiplications rounds down
    for (const int shift : {13, 14, 15}) {
        EXPECT_EQ(level(shift), level(9)) << shift;
    }
}

TEST_F(SpuTest, NegativeNibblesAndLowNibbleFirst) {
    auto bytes = block(0, 7);
    bytes[2] = 0x08; // first value -8, second 0
    upload(kSamples, bytes);
    startVoice(0, kSamples);
    // The attack is over when the value comes back in the loop.
    clock(28);
    const auto wave = record(28);
    const auto low = std::ranges::min_element(wave);
    EXPECT_LT(*low, -15000);
    EXPECT_EQ(std::ranges::max(wave), 0);
    EXPECT_EQ(low - wave.begin(), 2); // the interpolation delays the peak by 2 samples
}

TEST_F(SpuTest, FiltersPredictFromThePreviousSamples) {
    // With a constant input d, the output tends to d / (1 - (positive + negative) / 64).
    const std::array<double, 5> gain{1, 64.0 / 4, 64.0 / 1, 64.0 / 21, 64.0 / 2};
    for (int filter = 0; filter < 5; ++filter) {
        upload(kSamples, block(1, 7, 4, filter)); // d = $100
        startVoice(0, kSamples, 0x4000);
        clock(2000);
        const double expected = 256 * gain[static_cast<std::size_t>(filter)] * 0x7F80 / 0x8000;
        EXPECT_NEAR(clock().left, expected, expected * 0.02 + 2) << filter;
    }
}

TEST_F(SpuTest, PredictionIsRounded) {
    upload(kSamples, block(0xF, 7, 12, 1)); // always -1
    startVoice(0, kSamples);
    clock(200);
    // The decoder settles at -8, or -16 without rounding. Volumes can remove 7 more.
    EXPECT_LE(clock().left, -8);
    EXPECT_GT(clock().left, -16);
}

TEST_F(SpuTest, PredictionSaturates) {
    upload(kSamples, block(7, 7, 0, 1));
    startVoice(0, kSamples);
    clock(200);
    EXPECT_NEAR(clock().left, 0x7F80, 16);
}

TEST_F(SpuTest, ContinuesWithTheNextBlockThenLoops) {
    upload(kSamples, block(1, 0));
    upload(kSamples + 16, block(2, 4)); // loop start
    upload(kSamples + 32, block(3, 3)); // back to it
    startVoice(0, kSamples);
    const auto wave = record(28 * 5);
    const auto middle = [&wave](std::size_t index) { return wave[index * 28 + 16]; };
    EXPECT_NEAR(middle(0), 0x1000, 24);
    EXPECT_NEAR(middle(1), 0x2000, 48);
    EXPECT_NEAR(middle(2), 0x3000, 64);
    EXPECT_NEAR(middle(3), 0x2000, 48);
    EXPECT_NEAR(middle(4), 0x3000, 64);
    EXPECT_EQ(read(0xE), (kSamples + 16) / 8);
}

TEST_F(SpuTest, LoopAddressCanBeSetByTheProgram) {
    upload(kSamples, block(1, 3)); // no loop start
    upload(kSamples + 0x100, block(5, 3));
    startVoice(0, kSamples);
    voice(0, 0xE, (kSamples + 0x100) / 8);
    clock(28 + 16);
    EXPECT_NEAR(clock().left, 0x5000, 100);
}

TEST_F(SpuTest, EndWithoutRepeatSilencesTheVoice) {
    upload(kSamples, block(7, 1));
    startVoice(17, kSamples);
    clock(27);
    EXPECT_EQ(read(kEnded + 2), 0);
    EXPECT_GT(envelope(17), 0x7000);
    clock(2);
    EXPECT_EQ(read(kEnded), 0);
    EXPECT_EQ(read(kEnded + 2), 2);
    EXPECT_EQ(envelope(17), 0);
    EXPECT_EQ(clock().left, 0);
}

TEST_F(SpuTest, KeyOnClearsTheEndFlag) {
    upload(kSamples, block(7, 7));
    startVoice(0, kSamples);
    clock(60);
    EXPECT_EQ(read(kEnded) & 1, 1);
    write(kEnded, 0); // read-only
    EXPECT_EQ(read(kEnded) & 1, 1);
    write(kKeyOn, 1);
    clock();
    EXPECT_EQ(read(kEnded) & 1, 0);
}

// --- Pitch ---

// Samples needed to reach the end of one block.
int blockDuration(SpuTest& test, uint32_t index = 0) {
    int count = 0;
    while ((test.read(kEnded) >> index & 1) == 0 && count < 100'000) {
        test.clock();
        ++count;
    }
    return count;
}

TEST_F(SpuTest, PitchSetsTheSpeed) {
    upload(kSamples, block(1, 7));
    for (const auto& [pitch, duration] :
         {std::pair{0x1000U, 28}, {0x800U, 56}, {0x2000U, 14}, {0x4000U, 7}, {0xFFFFU, 7}}) {
        startVoice(0, kSamples, pitch);
        clock();
        EXPECT_EQ(blockDuration(*this), duration - 1) << pitch;
    }
}

TEST_F(SpuTest, PositionKeepsItsFractionBetweenBlocks) {
    upload(kSamples, block(1, 0));
    upload(kSamples + 16, block(1, 0));
    upload(kSamples + 32, block(1, 7));
    startVoice(0, kSamples, 0x3000);
    EXPECT_EQ(blockDuration(*this), 28); // 3 * 28 / 3
}

TEST_F(SpuTest, PreviousVoiceModulatesThePitch) {
    upload(kSamples, block(4, 7)); // half level: 1.5 times the pitch
    upload(kSamples + 0x100, block(1, 7));
    startVoice(0, kSamples);
    clock(100);
    write(kPitchModulation, 3); // no effect on voice 0
    startVoice(1, kSamples + 0x100, 0x800);
    clock();
    EXPECT_NEAR(blockDuration(*this, 1), 56 / 1.5, 1.5);
}

TEST_F(SpuTest, InterpolationIsSmooth) {
    // One value every 16 samples: a filter must spread each step over several samples.
    auto bytes = block(0, 7);
    for (std::size_t i = 2; i < 16; ++i) {
        bytes[i] = i % 2 == 0 ? 0x66 : 0xAA;
    }
    upload(kSamples, bytes);
    startVoice(0, kSamples, 0x100);
    clock(100);
    const auto wave = record(1000);
    int largest = 0;
    for (std::size_t i = 1; i < wave.size(); ++i) {
        largest = std::max(largest, std::abs(wave[i] - wave[i - 1]));
    }
    EXPECT_GT(std::ranges::max(wave), 0x5000);
    EXPECT_LT(largest, 0xC000 / 16);
}

// --- Envelope ---

struct EnvelopeTest : SpuTest {
    EnvelopeTest() { upload(kSamples, block(7, 7)); }

    void start(uint32_t attackDecay, uint32_t sustainRelease) {
        startVoice(0, kSamples);
        voice(0, 0x8, attackDecay);
        voice(0, 0xA, sustainRelease);
    }
    std::vector<int> levels(int count, int stride = 1) {
        std::vector<int> result;
        for (int i = 0; i < count; ++i) {
            clock(stride);
            result.push_back(envelope());
        }
        return result;
    }
};

TEST_F(EnvelopeTest, FastestAttack) {
    start(0x00FF, 0x1FC0);
    EXPECT_EQ(levels(4), (std::vector{14336, 28672, 32767, 32767}));
}

TEST_F(EnvelopeTest, AttackRate) {
    start(0x37FF, 0x1FC0); // shift 13, step 3: +4 every 4 samples
    EXPECT_EQ(levels(4, 4), (std::vector{4, 8, 12, 16}));
    start(0x24FF, 0x1FC0); // shift 9, step 0: +28
    EXPECT_EQ(levels(3), (std::vector{28, 56, 84}));
}

TEST_F(EnvelopeTest, ExponentialAttackSlowsDownNearTheTop) {
    for (const uint32_t shift : {8U, 10U, 12U}) {
        const int step = shift < 11 ? 7 << (11 - shift) : 7;
        const int period = shift > 11 ? 1 << (shift - 11) : 1;
        start(0x8000 | (shift << 10) | 0xFF, 0x1FC0);
        clock();
        voice(0, 0xC, 0x3000);
        clock(16);
        EXPECT_EQ(envelope(), 0x3000 + 16 * step / period) << shift;
        voice(0, 0xC, 0x6001);
        clock(16);
        EXPECT_EQ(envelope(), 0x6001 + 16 * step / period / 4) << shift;
    }
    start(0x8000 | (9U << 10) | 0xFF, 0x1FC0);
    clock();
    voice(0, 0xC, 0x6001);
    clock();
    EXPECT_EQ(envelope(), 0x6001 + 7);
}

TEST_F(EnvelopeTest, DecayStopsAtTheSustainLevel) {
    start(0x0043, 0x1FC0); // decay shift 4, sustain level 4 * $800
    clock(3);
    EXPECT_EQ(envelope(), 0x7FFF);
    clock();
    EXPECT_EQ(envelope(), 0x7FFF - 1024); // -8 << 7, scaled by the level
    clock(200);
    const int held = envelope();
    EXPECT_LE(held, 0x2000);
    EXPECT_GT(held, 0x2000 - 0x110);
    clock(1000);
    EXPECT_EQ(envelope(), held);
}

TEST_F(EnvelopeTest, SustainCanMoveBothWays) {
    start(0x00FF, 0x4000 | (9 << 8)); // linear decrease, -8 << 2
    clock(4);
    const int top = envelope();
    clock(10);
    EXPECT_EQ(envelope(), top - 320);
    voice(0, 0xA, 3 << 6 | 9 << 8); // linear increase, +4 << 2
    clock(10);
    EXPECT_EQ(envelope(), top - 160);
    voice(0, 0xA, 0xC000 | (5 << 8)); // exponential decrease
    clock(500);
    EXPECT_LT(envelope(), 64);
    EXPECT_GE(envelope(), 0);
}

TEST_F(EnvelopeTest, ReleaseEndsAtZero) {
    start(0x00FF, 0x1FC0 | 5); // linear release, -8 << 6
    clock(10);
    write(kKeyOff, 1);
    clock(2);
    EXPECT_EQ(envelope(), 0x7FFF - 1024);
    clock(100);
    EXPECT_EQ(envelope(), 0);
    clock(100);
    EXPECT_EQ(envelope(), 0);
}

TEST_F(EnvelopeTest, ReleaseStartsAWholeStep) {
    start(0x37FF, 0x1FC0 | 13); // both have steps of 4 samples
    clock(2);
    voice(0, 0xC, 0x1000);
    write(kKeyOff, 1);
    clock(3);
    EXPECT_EQ(envelope(), 0x1000);
    clock();
    EXPECT_EQ(envelope(), 0x1000 - 8);
}

TEST_F(EnvelopeTest, ExponentialReleaseSlowsDown) {
    start(0x00FF, 0x1FC0 | 0x20 | 5);
    clock(10);
    write(kKeyOff, 1);
    clock(64); // each step removes 1/64
    EXPECT_NEAR(envelope(), 32767 * std::pow(1 - 1.0 / 64, 64), 80);
}

TEST_F(EnvelopeTest, SlowestRatesStillMoveExceptTheLastOne) {
    start(0x7E00 | 0xFF, 0x1FC0); // shift 31, step 2: every 32768 samples
    clock(0x8000);
    EXPECT_EQ(envelope(), 5);
    clock(0x7FFF);
    EXPECT_EQ(envelope(), 5);
    clock();
    EXPECT_EQ(envelope(), 10);
    start(0x7F00 | 0xFF, 0x1FC0);
    clock(0x10000);
    EXPECT_EQ(envelope(), 0);
}

TEST_F(EnvelopeTest, KeyOnRestartsTheAttack) {
    start(0x37FF, 0x1FC0);
    clock(400);
    EXPECT_EQ(envelope(), 400);
    write(kKeyOn, 1);
    clock(4);
    EXPECT_EQ(envelope(), 4);
}

TEST_F(EnvelopeTest, ScalesTheVoice) {
    start(0x7FFF, 0x1FC0); // the attack never moves
    clock(30);
    voice(0, 0xC, 0x4000);
    clock();
    EXPECT_NEAR(clock().left, 0x7000 / 2, 64);
}

TEST_F(EnvelopeTest, DisablingTheChipStopsTheVoices) {
    start(0x00FF, 0x1FC0);
    clock(10);
    write(kControl, 0x4000);
    EXPECT_EQ(envelope(), 0);
    write(kControl, kOn);
    clock(10);
    EXPECT_EQ(envelope(), 0);
}

// --- Volume ---

struct VolumeTest : EnvelopeTest {
    VolumeTest() {
        start(0x00FF, 0x1FC0);
        clock(50);
    }
};

TEST_F(VolumeTest, SidesAreIndependentAndCanBeInverted) {
    voice(0, 0x0, 0x2000);
    voice(0, 0x2, 0x7000); // -$1000
    const auto sample = clock();
    EXPECT_NEAR(sample.left, 0x3800, 64);
    EXPECT_NEAR(sample.right, -0x1C00, 32);
    EXPECT_EQ(read(0x200), 0x4000);
    EXPECT_EQ(read(0x202), 0xE000);
}

TEST_F(VolumeTest, MainVolume) {
    write(kMainLeft, 0x1000);
    write(kMainLeft + 2, 0);
    const auto sample = clock();
    EXPECT_NEAR(sample.left, 0x1C00, 32);
    EXPECT_EQ(sample.right, 0);
    EXPECT_EQ(read(0x1B8), 0x2000);
    EXPECT_EQ(read(0x1BA), 0);
}

TEST_F(VolumeTest, Sweep) {
    voice(0, 0x0, 0x1000);
    clock();
    voice(0, 0x0, 0x8000 | (9 << 2)); // linear increase: +28
    clock(10);
    EXPECT_EQ(read(0x200), 0x2000 + 280);
    voice(0, 0x0, 0x8000 | 0x2000 | (9 << 2) | 3); // decrease: -5 << 2
    clock(10);
    EXPECT_EQ(read(0x200), 0x2000 + 80);
    clock(1000);
    EXPECT_EQ(read(0x200), 0);
    voice(0, 0x0, 0x8000 | 0x1000 | (9 << 2)); // inverted phase, goes down: -8 << 2
    clock(10);
    EXPECT_EQ(static_cast<int16_t>(read(0x200)), -320);
    voice(0, 0x0, 0x8000 | 0x3000 | (9 << 2)); // and back to 0: +28
    clock(100);
    EXPECT_EQ(read(0x200), 0);
    voice(0, 0x0, 0x8000 | 0x7F); // never moves
    clock(1000);
    EXPECT_EQ(read(0x200), 0);
}

TEST_F(VolumeTest, SumSaturates) {
    startVoice(1, kSamples);
    startVoice(2, kSamples);
    clock(50);
    EXPECT_EQ(clock().left, 0x7FFF * 0x7FFE / 0x8000);
}

TEST_F(VolumeTest, Mute) {
    write(kControl, 0x8000);
    EXPECT_EQ(clock().left, 0);
    EXPECT_EQ(envelope(), 0x7FFF); // still playing
}

// --- Noise ---

struct NoiseTest : VolumeTest {
    // The timer is in its longest period, 32768 samples. Let it end, with a short one next.
    NoiseTest() {
        write(kControl, kOn | (15 << 10));
        clock(0x8000);
    }
};

TEST_F(NoiseTest, ReplacesTheSamples) {
    write(kNoiseOn, 1);
    write(kControl, kOn | (15 << 10)); // fastest
    const auto wave = record(4000);
    const double mean =
        static_cast<double>(std::accumulate(wave.begin(), wave.end(), 0L)) / 4000;
    EXPECT_NEAR(mean, 0, 2500);
    EXPECT_GT(std::ranges::max(wave), 0x7000);
    EXPECT_LT(std::ranges::min(wave), -0x7000);
}

TEST_F(NoiseTest, StartsWithTheKnownSequence) {
    spu->reset();
    write(kControl, kOn | (15 << 10)); // a new value for every sample
    write(kMainLeft, kFull);
    write(kNoiseOn, 1);
    startVoice(0, kSamples);
    voice(0, 0x8, 0x7FFF);
    voice(0, 0xC, 0);
    clock();
    voice(0, 0xC, 0x7FFF);
    // Shift register: 1, 3, 7... The parity changes when bit 10 becomes set.
    uint16_t expected = 1;
    for (int i = 0; i < 100; ++i) {
        const int parity =
            ((expected >> 15) ^ (expected >> 12) ^ (expected >> 11) ^ (expected >> 10) ^ 1) & 1;
        expected = static_cast<uint16_t>((expected << 1) | parity);
        EXPECT_NEAR(clock().left, static_cast<int16_t>(expected), 7) << i;
    }
}

TEST_F(NoiseTest, Frequency) {
    write(kNoiseOn, 1);
    const auto changes = [this](uint32_t shift, uint32_t step) {
        write(kControl, kOn | (shift << 10) | (step << 8));
        clock(200);
        const auto wave = record(8192);
        int count = 0;
        for (std::size_t i = 1; i < wave.size(); ++i) {
            count += wave[i] != wave[i - 1] ? 1 : 0;
        }
        return count;
    };
    EXPECT_NEAR(changes(10, 0), 8192 * 4 / 128, 3);
    EXPECT_NEAR(changes(10, 3), 8192 * 7 / 128, 4);
    EXPECT_NEAR(changes(12, 0), 8192 * 4 / 32, 12);
}

// --- Transfers and status ---

TEST_F(SpuTest, FifoWaitsForTheTransferMode) {
    write(kTransferAddress, 0x1000 / 8);
    for (uint32_t i = 0; i < 40; ++i) { // more than its 32 words
        write(kTransferData, 0x1100 + i);
    }
    EXPECT_EQ(spu->ram()[0x1000], 0);
    write(kControl, kOn | kManualWrite);
    EXPECT_EQ(spu->ram()[0x1000], 0x00);
    EXPECT_EQ(spu->ram()[0x1001], 0x11);
    EXPECT_EQ(spu->ram()[0x103E], 0x1F);
    EXPECT_EQ(spu->ram()[0x1041], 0);
    write(kTransferData, 0xABCD); // continues
    EXPECT_EQ(spu->ram()[0x1040], 0xCD);
    EXPECT_EQ(read(kTransferAddress), 0x1000 / 8);
}

TEST_F(SpuTest, DmaBothWaysWrapsAtTheEndOfTheRam) {
    write(kTransferAddress, (Spu::kRamSize - 8) / 8);
    for (uint16_t i = 0; i < 6; ++i) {
        spu->writeDma(static_cast<uint16_t>(0x0201 * i));
    }
    EXPECT_EQ(spu->ram()[Spu::kRamSize - 2], 3);
    EXPECT_EQ(spu->ram()[0], 4);
    write(kTransferAddress, (Spu::kRamSize - 8) / 8);
    for (uint16_t i = 0; i < 6; ++i) {
        EXPECT_EQ(spu->readDma(), 0x0201 * i);
    }
}

TEST_F(SpuTest, StatusShowsTheControlOneSampleLater) {
    EXPECT_FALSE(spu->isDmaRequested());
    write(kControl, kOn | 0x25);
    EXPECT_TRUE(spu->isDmaRequested());
    EXPECT_EQ(read(kStatus) & 0x3FF, 0);
    clock();
    EXPECT_EQ(read(kStatus) & 0x3FF, 0x1A5); // request and write request
    write(kControl, kOn | 0x30);
    clock();
    EXPECT_EQ(read(kStatus) & 0x3FF, 0x2B0);
    write(kControl, kOn | kManualWrite);
    clock();
    EXPECT_EQ(read(kStatus) & 0x3FF, 0x010);
    EXPECT_FALSE(spu->isDmaRequested());
}

TEST_F(SpuTest, OtherRegistersKeepTheirValue) {
    for (const uint32_t offset : {0x1A0U, 0x1BCU, 0x1C0U, 0x1FEU, 0x260U, 0x27EU, 0x4U}) {
        write(offset, 0x1234 + offset);
        EXPECT_EQ(read(offset), 0x1234 + offset) << offset;
    }
}

// --- Interrupts ---

TEST_F(SpuTest, InterruptWhenAVoiceReachesTheAddress) {
    upload(kSamples, block(0, 4));
    upload(kSamples + 16, block(0, 3));
    write(kInterruptAddress, (kSamples + 16) / 8);
    write(kControl, kOn | kInterruptOn);
    startVoice(0, kSamples);
    clock(28);
    EXPECT_FALSE(spu->interruptRequested());
    clock();
    EXPECT_TRUE(spu->interruptRequested());
    EXPECT_EQ(read(kStatus) & 0x40, 0x40);
    write(kControl, kOn); // acknowledges
    EXPECT_FALSE(spu->interruptRequested());
    clock(200);
    EXPECT_FALSE(spu->interruptRequested());
}

TEST_F(SpuTest, InterruptOnTransfer) {
    write(kInterruptAddress, 0x3000 / 8);
    write(kTransferAddress, 0x2FF8 / 8);
    write(kControl, kOn | kInterruptOn);
    for (int i = 0; i < 4; ++i) {
        spu->writeDma(0);
    }
    EXPECT_FALSE(spu->interruptRequested());
    spu->writeDma(0);
    EXPECT_TRUE(spu->interruptRequested());
}

TEST_F(SpuTest, CaptureInterruptNeedsRamControl) {
    write(kInterruptAddress, 0x200 / 8);
    write(kControl, kOn | kInterruptOn);
    write(0x6, kSamples / 8);
    for (uint32_t i = 0; i < 24; ++i) { // keep the voices away from the capture buffers
        voice(i, 0x4, 0);
        voice(i, 0x6, kSamples / 8);
    }
    write(kKeyOn, 0xFFFF);
    write(kKeyOn + 2, 0xFF);
    clock(0x400);
    write(kControl, kOn); // clears what the voices did before their key on
    write(kControl, kOn | kInterruptOn);
    clock(0x400);
    EXPECT_FALSE(spu->interruptRequested());
    write(kRamControl, 0x4);
    clock(0x100);
    EXPECT_FALSE(spu->interruptRequested());
    clock();
    EXPECT_TRUE(spu->interruptRequested());
}

// --- Capture ---

TEST_F(SpuTest, CapturesVoices1And3) {
    upload(kSamples, block(2, 7));
    upload(kSamples + 0x10, block(6, 7));
    startVoice(1, kSamples);
    startVoice(3, kSamples + 0x10);
    voice(1, 0x0, 0); // before the volume
    clock(0x100);
    EXPECT_EQ(read(kStatus) & 0x800, 0x800);
    clock(0x100);
    EXPECT_EQ(read(kStatus) & 0x800, 0);
    const auto word = [this](std::size_t address) {
        return static_cast<int16_t>(spu->ram()[address] | (spu->ram()[address + 1] << 8));
    };
    EXPECT_EQ(word(0x3FE), 0);
    EXPECT_EQ(word(0x7FE), 0);
    EXPECT_NEAR(word(0xBFE), 0x2000, 40);
    EXPECT_NEAR(word(0xFFE), 0x6000, 110);
}

// --- Reverb ---

struct ReverbTest : SpuTest {
    static constexpr uint32_t kBuffer = 0x70000;

    // One echo, on the left only.
    ReverbTest() {
        write(kReverbStart, kBuffer / 8);
        write(0x1C0, 1); // all-pass delays: 8 bytes, so 8 samples each
        write(0x1C2, 1);
        write(0x1C4, 0x7FFF); // reflection without low-pass
        write(0x1C6, 0x4000); // first comb
        write(0x1D4, 0x200);  // written here...
        write(0x1D8, 0x180);  // ...and read 1024 samples later
        write(0x1D6, 0x600);
        write(0x1DA, 0x580);
        write(0x1E4, 0x700);
        write(0x1E6, 0x780);
        write(0x1F4, 0x800);
        write(0x1F6, 0x880);
        write(0x1F8, 0x900);
        write(0x1FA, 0x980);
        write(0x1FC, 0x7FFF);
        write(0x1FE, 0x7FFF);
        write(kReverbLeft, 0x7FFF);
        write(kReverbRight, 0x7FFF);
        write(kControl, kOn | 0x80);
        for (uint32_t i = 0; i < 4; ++i) {
            upload(kSamples + i * 16, block(4, i == 3 ? 1 : 0));
        }
        write(kReverbOn, 1);
    }

    struct Wave {
        std::vector<int> left;
        std::vector<int> right;
    };
    Wave burst(int count = 3000) {
        startVoice(0, kSamples);
        voice(0, 0x2, 0);
        Wave wave;
        for (int i = 0; i < count; ++i) {
            const auto sample = spu->clockSample();
            wave.left.push_back(sample.left);
            wave.right.push_back(sample.right);
        }
        return wave;
    }
    static int peak(const std::vector<int>& wave, int first, int last) {
        int result = 0;
        for (int i = first; i < last; ++i) {
            result = std::max(result, std::abs(wave[static_cast<std::size_t>(i)]));
        }
        return result;
    }
};

TEST_F(ReverbTest, EchoArrivesAfterTheDelay) {
    const auto wave = burst();
    EXPECT_NEAR(peak(wave.left, 0, 130), 0x4000, 300);
    EXPECT_EQ(peak(wave.left, 130, 1030), 0);
    // Half of the level, 1024 + 2 * 8 samples later, and 38 for the filters.
    const auto start = std::find_if(wave.left.begin() + 1030, wave.left.end(),
                                    [](int value) { return value > 0x1000; });
    EXPECT_NEAR(static_cast<double>(start - wave.left.begin()), 1024 + 16 + 38, 6);
    EXPECT_NEAR(peak(wave.left, 1030, 1300), 0x2000, 0x500);
    EXPECT_LE(peak(wave.left, 1300, 3000), 2); // rounding
    EXPECT_EQ(peak(wave.right, 0, 3000), 0);
}

TEST_F(ReverbTest, OnlyForTheChosenVoices) {
    write(kReverbOn, 2);
    EXPECT_EQ(peak(burst().left, 130, 3000), 0);
}

TEST_F(ReverbTest, OtherSideReflectionCrosses) {
    write(0x1FC, 0x7FFF);
    write(0x1C6, 0);      // no direct echo
    write(0x1CE, 0x7FFF); // reflect what is read
    write(0x1F0, 0x100);  // left source, read by the right side
    write(0x1F2, 0x5000); // right source: far away
    write(0x1E0, 0x5000);
    write(0x1E2, 0x5000);
    write(0x1C8, 0x4000); // second comb
    write(0x1DC, 0x5000);
    write(0x1DE, 0x740); // the right side listens to its other-side reflection
    auto wave = burst(8000);
    EXPECT_EQ(peak(wave.left, 130, 8000), 0);
    EXPECT_GT(peak(wave.right, 130, 8000), 0x1000);
    write(kReverbLeft, 0);
    wave = burst(8000);
    EXPECT_GT(peak(wave.right, 130, 8000), 0x1000);
    write(kReverbRight, 0);
    wave = burst(8000);
    EXPECT_EQ(peak(wave.right, 130, 8000), 0);
}

TEST_F(ReverbTest, FeedbackDecays) {
    write(0x1CE, 0x4000); // half
    write(0x1E0, 0x100);  // 2048 samples after the write
    write(0x1E2, 0x5000);
    write(0x1F0, 0x5000);
    write(0x1F2, 0x5000);
    const auto wave = burst(8000);
    const int first = peak(wave.left, 1030, 1300);
    const int second = peak(wave.left, 3000, 3400);
    const int third = peak(wave.left, 5000, 5500);
    EXPECT_NEAR(second, first / 2, first / 10);
    EXPECT_NEAR(third, first / 4, first / 10);
}

TEST_F(ReverbTest, ReflectionIsALowPassFilter) {
    write(0x1C4, 0x2000); // takes 1/4 of each input: slower, but it reaches the same level
    const auto wave = burst();
    EXPECT_NEAR(peak(wave.left, 1030, 1400), 0x2000, 0x200);
    EXPECT_LT(wave.left[1024 + 16 + 38 + 4], 0x1000);
}

TEST_F(ReverbTest, LowestReflectionVolumeInvertsTheResult) {
    write(0x1C4, 0x8000);
    burst(300);
    // Each value is the input minus twice the previous one, so the signs alternate.
    int alternations = 0;
    for (std::size_t i = kBuffer + 0x1002; i < kBuffer + 0x1100; i += 2) {
        const auto high = static_cast<int8_t>(spu->ram()[i + 1]);
        const auto previous = static_cast<int8_t>(spu->ram()[i - 1]);
        alternations += high > 1 && previous < -1 ? 1 : 0;
    }
    EXPECT_GT(alternations, 10);
}

TEST_F(ReverbTest, OutputIsSmoothAtTheFullRate) {
    upload(kSamples, block(7, 7));
    startVoice(0, kSamples);
    voice(0, 0x0, 0x1000);
    voice(0, 0x8, 0x24FF); // a long linear attack
    write(kMainLeft, kFull);
    clock(1300);
    voice(0, 0x4, 0);
    const auto wave = record(500);
    for (std::size_t i = 1; i < wave.size(); ++i) {
        EXPECT_GE(wave[i], wave[i - 1] - 1) << i;
    }
    EXPECT_GT(wave.back(), wave.front() + 1000);
}

TEST_F(ReverbTest, AllPassMultipliesTheEchoes) {
    write(0x1C0, 0x20); // 256 samples
    write(0x1D0, 0x4000);
    const auto wave = burst();
    // Gains: g = 0.5, then 1 - g^2, then -g * (1 - g^2).
    const auto level = [&wave](int position) {
        return wave.left[static_cast<std::size_t>(position)];
    };
    const int start = 1024 + 8 + 38 + 60;
    EXPECT_NEAR(level(start), 0x1000, 0x180);
    EXPECT_NEAR(level(start + 256), 0x1800, 0x200);
    EXPECT_NEAR(level(start + 512), -0xC00, 0x180);
}

TEST_F(ReverbTest, WithoutWritesTheBufferIsLeftAlone) {
    write(kControl, kOn);
    const auto wave = burst();
    EXPECT_EQ(peak(wave.left, 130, 3000), 0);
    const auto buffer = spu->ram().subspan(kBuffer);
    EXPECT_TRUE(std::ranges::all_of(buffer, [](uint8_t value) { return value == 0; }));
}

TEST_F(ReverbTest, BufferWrapsInsideItsArea) {
    write(kReverbStart, 0x7D000 / 8); // 12 KB: 12288 samples
    write(0x1D4, 0x3F0);
    write(0x1D8, 0x370);
    // Everything else stays out of the way of the echo.
    write(0x1D6, 0x300);
    write(0x1DA, 0x2C0);
    write(0x1E4, 0x280);
    write(0x1E6, 0x200);
    write(0x1F4, 0x100);
    write(0x1F6, 0x140);
    write(0x1F8, 0x180);
    write(0x1FA, 0x1C0);
    upload(0x7CF00, std::vector<uint8_t>(0x100, 0x5A));
    // Wraps between the sound and its echo, then again.
    for (const int wait : {11'700, 9'000}) {
        clock(wait);
        EXPECT_GT(peak(burst().left, 1030, 1300), 0x1800) << wait;
    }
    const auto before = spu->ram().subspan(0x7CF00, 0x100);
    EXPECT_TRUE(std::ranges::all_of(before, [](uint8_t value) { return value == 0x5A; }));
}

// --- Whole chip ---

TEST_F(SpuTest, RunCountsClocks) {
    spu->run(767);
    EXPECT_EQ(spu->samples().size(), 0U);
    spu->run(1);
    EXPECT_EQ(spu->samples().size(), 2U);
    spu->run(Spu::kClockHz / 60);
    EXPECT_EQ(spu->samples().size(), 2U + 735 * 2);
    spu->run(Spu::kClockHz); // the excess is lost
    EXPECT_EQ(spu->samples().size(), 2048U);
    spu->clearSamples();
    EXPECT_TRUE(spu->samples().empty());
}

TEST_F(SpuTest, SurvivesRandomRegistersAndCopiesAreIdentical) {
    std::mt19937 random(1);
    std::vector<uint8_t> data(Spu::kRamSize);
    std::ranges::generate(data, [&random] { return static_cast<uint8_t>(random()); });
    upload(0, data);
    for (int round = 0; round < 300; ++round) {
        for (int i = 0; i < 40; ++i) {
            write(random() % 0x200 * 2, random());
        }
        write(kControl, random() | kOn);
        clock(20);
    }
    const auto copy = std::make_unique<Spu>(*spu);
    int energy = 0;
    for (int i = 0; i < 2000; ++i) {
        const auto a = spu->clockSample();
        const auto b = copy->clockSample();
        ASSERT_EQ(a.left, b.left);
        ASSERT_EQ(a.right, b.right);
        energy |= a.left | a.right;
    }
    EXPECT_NE(energy, 0);
    EXPECT_TRUE(std::ranges::equal(spu->ram(), copy->ram()));
    spu->reset();
    const auto fresh = std::make_unique<Spu>();
    for (uint32_t offset = 0; offset < 0x400; offset += 2) {
        ASSERT_EQ(read(offset), fresh->readRegister(offset)) << offset;
    }
    for (Spu* chip : {spu.get(), fresh.get()}) {
        chip->writeRegister(kControl, kOn | (12 << 10));
        chip->writeRegister(kNoiseOn, 2);
        chip->writeRegister(kKeyOn, 2);
        for (int i = 0; i < 40'000; ++i) {
            chip->clockSample();
        }
    }
    EXPECT_TRUE(std::ranges::equal(spu->ram(), fresh->ram())); // captures the noise
}

} // namespace
