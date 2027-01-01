#include "machines/cps2/qsound.hpp"
#include "machines/cps2/qsound_tables.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <vector>

namespace emu::cps2 {
namespace {

constexpr uint16_t kFull = 0x4000; // PCM volume that keeps the level of samples
constexpr uint16_t kLeft = 0x110;
constexpr uint16_t kRight = 0x130;
constexpr uint16_t kPlainLeft = 0x140; // without spatial effect
constexpr uint16_t kPlainRight = 0x160;

class QSoundTest : public ::testing::Test {
protected:
    QSoundTest() { waitUntilReady(); }

    void waitUntilReady() {
        for (int i = 0; i < 20 && chip.readStatus() == 0; ++i) {
            chip.clockSample();
        }
        ASSERT_EQ(chip.readStatus(), 0x80);
    }
    void set(uint32_t number, uint32_t value) {
        chip.writeRegister(static_cast<uint8_t>(number), static_cast<uint16_t>(value));
    }
    // Only the dry mix, without delay.
    void setDryOnly() {
        set(0xE4, 0);
        set(0xE6, 0);
        for (uint32_t i = 0; i < 4; ++i) {
            set(0xDE + i, 0);
        }
        set(0xE2, 1);
    }
    // Voice 0 plays from bank 0, which is set by the registers of voice 15.
    void play(uint32_t voice, uint32_t address, uint32_t rate, uint32_t end, uint32_t loop) {
        set(voice * 8 + 1, address);
        set(voice * 8 + 2, rate);
        set(voice * 8 + 3, 0);
        set(voice * 8 + 4, loop);
        set(voice * 8 + 5, end);
        set(voice * 8 + 6, kFull);
    }
    std::vector<QSound::Sample> run(std::size_t count) {
        std::vector<QSound::Sample> samples(count);
        std::ranges::generate(samples, [this] { return chip.clockSample(); });
        return samples;
    }

    std::vector<uint8_t> rom = std::vector<uint8_t>(0x20000);
    QSound chip{rom};
};

// --- Bus ---

TEST_F(QSoundTest, StartsAfterInitialization) {
    chip.reset();
    for (int i = 0; i < 4; ++i) {
        chip.clockSample();
        EXPECT_EQ(chip.readStatus(), 0) << i;
    }
    chip.clockSample();
    EXPECT_EQ(chip.readStatus(), 0x80);
}

TEST_F(QSoundTest, IsBusyUntilNextSampleAfterWrite) {
    chip.write(0, 0x12);
    chip.write(1, 0x34);
    EXPECT_EQ(chip.readStatus(), 0x80);
    chip.write(2, 0x01);
    EXPECT_EQ(chip.readStatus(), 0);
    chip.clockSample();
    EXPECT_EQ(chip.readStatus(), 0x80);
}

TEST_F(QSoundTest, PortsWriteBigEndianWords) {
    rom[0x1234] = 64;
    setDryOnly();
    set(0x80, kPlainLeft);
    set(0x05, 0x7FFF);
    set(0x06, kFull);
    chip.write(0, 0x12);
    chip.write(1, 0x34);
    chip.write(2, 0x01);
    run(1); // the new delays apply at the end of this sample
    EXPECT_NEAR(chip.clockSample().left, 64 * 256, 8);
}

// --- PCM voices ---

TEST_F(QSoundTest, PansBetweenSpeakers) {
    std::ranges::fill(rom, uint8_t{64});
    setDryOnly();
    play(0, 0, 0, 0x7FFF, 0);
    const auto level = [this](uint32_t pan) {
        set(0x80, pan);
        return run(60).back();
    };
    EXPECT_NEAR(level(kPlainLeft).left, 16384, 8);
    EXPECT_EQ(level(kPlainLeft).right, 0);
    EXPECT_EQ(level(kPlainRight).left, 0);
    EXPECT_NEAR(level(kPlainRight).right, 16384, 8);
    EXPECT_NEAR(level(0x150).left, 11729, 8); // -3 dB in the middle
    EXPECT_EQ(level(0x150).left, level(0x150).right);
    for (uint32_t i = 0; i <= 32; ++i) {
        const QSound::Sample sample = level(kLeft + i);
        const QSound::Sample mirrored = level(kRight - i);
        EXPECT_EQ(sample.left, mirrored.right) << i;
        EXPECT_NEAR(sample.left, -qsound_tables::kDryMix.at(i), 4) << i;
    }
    // Positions outside of the tables are silent.
    for (const uint32_t pan : {0x000U, 0x10FU, 0x131U, 0x13FU, 0x161U, 0xFFFFU}) {
        EXPECT_EQ(level(pan).left, 0) << pan;
        EXPECT_EQ(level(pan).right, 0) << pan;
    }
}

TEST_F(QSoundTest, RateSetsPitch) {
    for (std::size_t i = 0; i < rom.size(); ++i) {
        rom[i] = (i & 32) != 0 ? 50 : 206; // square wave, 64 samples per period
    }
    setDryOnly();
    set(0x80, kPlainLeft);
    const auto periodsFor = [this](uint32_t rate) {
        play(0, 0, rate, 0x4000, 0x4000);
        const auto samples = run(6400);
        int rises = 0;
        for (std::size_t i = 1; i < samples.size(); ++i) {
            rises += samples[i - 1].left < 0 && samples[i].left > 0 ? 1 : 0;
        }
        return rises;
    };
    EXPECT_NEAR(periodsFor(0x1000), 100, 1);
    EXPECT_NEAR(periodsFor(0x0800), 50, 1);
    EXPECT_NEAR(periodsFor(0x1800), 150, 1);
    EXPECT_NEAR(periodsFor(0x4000), 400, 1);
}

TEST_F(QSoundTest, LoopsBeforeEndAddress) {
    rom[60] = 100;
    rom[100] = 50; // the end address itself is not played
    setDryOnly();
    set(0x80, kPlainLeft);
    run(1);
    play(0, 0, 0x1000, 100, 50);
    const auto samples = run(300);
    std::vector<std::size_t> peaks;
    for (std::size_t i = 0; i < samples.size(); ++i) {
        if (samples[i].left != 0) {
            EXPECT_NEAR(samples[i].left, 25600, 16);
            peaks.push_back(i);
        }
    }
    EXPECT_EQ(peaks, (std::vector<std::size_t>{60, 110, 160, 210, 260}));
}

TEST_F(QSoundTest, BankRegisterBelongsToNextVoice) {
    rom[0x00000] = 10;
    rom[0x10000] = 80;
    setDryOnly();
    set(0x81, kPlainLeft);
    play(1, 0, 0, 0x7FFF, 0);
    run(10);
    EXPECT_NEAR(chip.clockSample().left, 10 * 256, 4);
    set(0x08, 0x8001); // bank for voice 2
    EXPECT_NEAR(chip.clockSample().left, 10 * 256, 4);
    set(0x00, 0x8001);
    EXPECT_NEAR(chip.clockSample().left, 80 * 256, 16);
    set(0x00, 0x8002); // past the end of the ROM
    EXPECT_NEAR(chip.clockSample().left, 10 * 256, 4);
    set(0x00, 0x0000); // the DSP's own ROM
    EXPECT_EQ(chip.clockSample().left, 0);
}

TEST_F(QSoundTest, SaturatesInsteadOfWrapping) {
    std::ranges::fill(rom, uint8_t{127});
    setDryOnly();
    for (uint32_t voice = 0; voice < 16; ++voice) {
        play(voice, 0, 0, 0x7FFF, 0);
        set(voice * 8 + 6, 0x7FFF);
        set(0x80 + voice, kPlainLeft);
    }
    EXPECT_GT(run(10).back().left, 32700);
    std::ranges::fill(rom, uint8_t{128});
    EXPECT_LT(run(10).back().left, -32700);
}

// --- ADPCM voices ---

TEST_F(QSoundTest, PlaysAdpcm) {
    rom[0x200] = 0x77;
    rom[0x201] = 0x90;
    setDryOnly();
    set(0x90, kLeft);
    set(0xCA, 0x200);
    set(0xCB, 0x202);
    set(0xCD, 0x7FFF);
    set(0xD6, 1);
    // Steps are 10, 24, 57, 137; the volume halves the output, which is also the next input:
    //   (0 + 75) / 2, (37 + 180) / 2, (108 - 7 * 57 - 28) / 2, (-160 - 68) / 2, then the end
    std::vector<int> levels{0};
    for (const QSound::Sample& sample : run(40)) {
        if (sample.left != levels.back()) {
            levels.push_back(sample.left);
        }
        EXPECT_EQ(sample.right, 0);
    }
    EXPECT_EQ(levels, (std::vector<int>{0, 37, 108, -160, -114, 0}));
}

// --- Effects ---

TEST_F(QSoundTest, EchoRepeatsSound) {
    constexpr uint32_t kLength = 100;
    rom[0] = 100;
    setDryOnly();
    set(0x80, kPlainLeft);
    set(0xBA, 0x4000);              // full level
    set(0x93, 0x2000);              // half
    set(0xD9, 0x554 + kLength - 1); // the end is included
    run(1);
    play(0, 0, 0x1000, 0x7000, 0);
    const auto samples = run(250);
    EXPECT_NEAR(samples[0].left, 25600, 16);
    // Each pass averages two samples.
    EXPECT_NEAR(samples[kLength].left, 12800, 16);
    EXPECT_NEAR(samples[kLength + 1].left, 12800, 16);
    EXPECT_NEAR(samples[kLength * 2].left, 3200, 16);
    EXPECT_NEAR(samples[kLength * 2 + 1].left, 6400, 16);
    EXPECT_NEAR(samples[kLength * 2 + 2].left, 3200, 16);
    EXPECT_EQ(std::ranges::count_if(samples, [](const auto& s) { return std::abs(s.left) > 1; }),
              6);
    // On the right, the echo is only in the wet mix, which is off.
    EXPECT_TRUE(std::ranges::all_of(samples, [](const auto& s) { return s.right == 0; }));
}

// The response to a single sample gives the coefficients, the last one first.
void expectFilter(const std::vector<int>& response, uint32_t address, std::size_t taps) {
    for (std::size_t i = 0; i < response.size(); ++i) {
        const int expected =
            i < taps ? -qsound_tables::kFilterRom.at(address - qsound_tables::kFilterRomStart +
                                                     taps - 1 - i)
                     : 0;
        EXPECT_NEAR(response[i], expected, 3) << i;
    }
}

TEST_F(QSoundTest, WetMixIsFiltered) {
    rom[0] = 64;
    set(0xE5, 0); // no dry mix
    set(0xE7, 0);
    set(0x80, kLeft); // the wet mix is for the opposite speaker
    play(0, 0, 0x1000, 0x7000, 0);
    std::vector<int> response;
    for (const QSound::Sample& sample : run(120)) {
        EXPECT_EQ(sample.left, 0);
        response.push_back(sample.right);
    }
    expectFilter(response, 0xE11, 95);
}

TEST_F(QSoundTest, SelectsOtherFilters) {
    rom[0] = 64;
    set(0xE7, 0);
    set(0x80, kLeft);
    set(0xDC, 0xD53);
    set(0xE3, 0x039);
    run(10);
    play(0, 0, 0x1000, 0x7000, 0);
    std::vector<int> response;
    for (const QSound::Sample& sample : run(120)) {
        response.push_back(sample.right);
    }
    expectFilter(response, 0xD53, 95);
}

TEST_F(QSoundTest, DelaysDryMix) {
    rom[0] = 64;
    set(0xE4, 0);
    set(0xE6, 0);
    set(0x80, 0x150);
    play(0, 0, 0x1000, 0x7000, 0);
    const auto samples = run(80);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        EXPECT_NEAR(samples[i].left, i == 46 ? 11729 : 0, 8) << i;
        EXPECT_NEAR(samples[i].right, i == 48 ? 11729 : 0, 8) << i;
    }
}

TEST_F(QSoundTest, Mode2FiltersBothMixes) {
    rom[0] = 64;
    set(0xE3, 0x61A);
    run(6);
    waitUntilReady();
    set(0x80, kLeft); // only dry on the left, only wet on the right
    play(0, 0, 0x1000, 0x7000, 0);
    std::vector<int> dry;
    std::vector<int> wet;
    for (const QSound::Sample& sample : run(80)) {
        dry.push_back(sample.left);
        wet.push_back(sample.right);
    }
    expectFilter(dry, 0xFA4, 44);
    expectFilter(wet, 0xF73, 45);
}

// --- Robustness ---

TEST_F(QSoundTest, AcceptsAnyRegisterValues) {
    uint32_t random = 1;
    const auto next = [&random] { return (random = random * 1664525 + 1013904223) >> 16; };
    for (int i = 0; i < 20'000; ++i) {
        const uint32_t number = next() & 0xFF;
        if (number != 0xE3) {
            set(number, next());
        } else {
            constexpr uint16_t kRoutines[] = {0x288, 0x61A, 0x039, 0x04F, 0x314, 0x6B2, 0x123};
            set(number, kRoutines[next() % 7]);
        }
        chip.clockSample();
    }
    chip.reset();
    waitUntilReady();
    const auto samples = run(200);
    EXPECT_TRUE(std::ranges::all_of(
        samples, [](const auto& sample) { return sample.left == 0 && sample.right == 0; }));
}

TEST(QSoundWithoutSamples, IsSilent) {
    QSound chip{std::span<const uint8_t>{}};
    for (int i = 0; i < 100; ++i) {
        chip.writeRegister(6, 0x7FFF);
        EXPECT_EQ(chip.clockSample().left, 0);
    }
}

} // namespace
} // namespace emu::cps2
