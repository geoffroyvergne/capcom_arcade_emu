#include "machines/cps1/ym2151.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <memory>
#include <vector>

namespace emu::cps1 {
namespace {

class Ym2151Test : public ::testing::Test {
protected:
    void write(uint32_t reg, uint32_t value) {
        chip->writeAddress(static_cast<uint8_t>(reg));
        chip->writeData(static_cast<uint8_t>(value));
    }
    Ym2151::Sample next() {
        while (!chip->advance(16)) {
        }
        return chip->sample();
    }
    // Channel 0 plays the sum of its operators, of which only M1 is audible.
    void setUpTone(uint32_t keyCode, uint32_t pan = 0xC0) {
        write(0x20, pan | 7);
        write(0x28, keyCode);
        for (uint32_t op = 0; op < 32; op += 8) {
            write(0x40 + op, 1);                     // frequency x 1
            write(0x60 + op, op == 0 ? 0 : 0x7F);    // volume
            write(0x80 + op, 0x1F);                  // instant attack
            write(0xE0 + op, 0x0F);                  // fast release
        }
    }
    uint32_t countRisingEdges(uint32_t samples) {
        uint32_t edges = 0;
        bool wasPositive = true;
        for (uint32_t i = 0; i < samples; ++i) {
            const bool isPositive = next().left > 0;
            edges += isPositive && !wasPositive ? 1 : 0;
            wasPositive = isPositive;
        }
        return edges;
    }

    std::unique_ptr<Ym2151> chip = std::make_unique<Ym2151>();
};

constexpr uint32_t kSamplesPerSecond = 3'579'545 / 64;

TEST_F(Ym2151Test, IsSilentAfterReset) {
    for (int i = 0; i < 1000; ++i) {
        EXPECT_EQ(next(), Ym2151::Sample{});
    }
}

TEST_F(Ym2151Test, KeyCodesGiveMusicalNotes) {
    const struct {
        uint32_t keyCode;
        double hertz;
    } notes[] = {{0x4A, 440.0}, {0x3A, 220.0}, {0x5A, 880.0}, {0x4E, 523.25}};
    for (const auto& note : notes) {
        chip->reset();
        setUpTone(note.keyCode);
        write(0x08, 0x78);
        EXPECT_NEAR(countRisingEdges(kSamplesPerSecond), note.hertz, 2.0);
    }
}

TEST_F(Ym2151Test, KeyOffReleasesNote) {
    setUpTone(0x4A);
    write(0x08, 0x78);
    int32_t peak = 0;
    for (int i = 0; i < 500; ++i) {
        peak = std::max<int32_t>(peak, next().left);
    }
    EXPECT_GT(peak, 8100); // a full-volume operator has 14 bits
    write(0x08, 0x00);
    for (int i = 0; i < 2000; ++i) {
        next();
    }
    for (int i = 0; i < 200; ++i) {
        EXPECT_EQ(next(), Ym2151::Sample{});
    }
}

TEST_F(Ym2151Test, PanSelectsOutputs) {
    setUpTone(0x4A, 0x40);
    write(0x08, 0x78);
    int32_t left = 0;
    int32_t right = 0;
    for (int i = 0; i < 500; ++i) {
        const Ym2151::Sample sample = next();
        left += std::abs(sample.left);
        right += std::abs(sample.right);
    }
    EXPECT_GT(left, 0);
    EXPECT_EQ(right, 0);
}

TEST_F(Ym2151Test, TimerASetsFlagAndInterrupt) {
    write(0x10, 0xFF); // 1024 - 1021 = 3 samples
    write(0x11, 0x01);
    write(0x14, 0x05);
    next();
    next();
    EXPECT_FALSE(chip->interruptRequested());
    next();
    EXPECT_TRUE(chip->interruptRequested());
    EXPECT_EQ(chip->readStatus() & 3, 1);
    write(0x14, 0x15); // clears the flag; the timer keeps its pace
    EXPECT_FALSE(chip->interruptRequested());
    next();
    next();
    EXPECT_FALSE(chip->interruptRequested());
    next();
    EXPECT_TRUE(chip->interruptRequested());
}

TEST_F(Ym2151Test, TimerBCountsSixteenTimesSlower) {
    write(0x12, 0xFE); // 2 x 16 samples
    write(0x14, 0x0A);
    for (int i = 0; i < 31; ++i) {
        next();
        ASSERT_FALSE(chip->interruptRequested()) << i;
    }
    next();
    EXPECT_EQ(chip->readStatus() & 3, 2);
}

TEST_F(Ym2151Test, TimerWithoutFlagEnableIsSilent) {
    write(0x10, 0xFF);
    write(0x14, 0x01);
    for (int i = 0; i < 20; ++i) {
        next();
    }
    EXPECT_FALSE(chip->interruptRequested());
}

TEST_F(Ym2151Test, BusyFor64ClocksAfterWrite) {
    EXPECT_EQ(chip->readStatus() & 0x80, 0);
    write(0x20, 0);
    EXPECT_EQ(chip->readStatus() & 0x80, 0x80);
    chip->advance(63);
    EXPECT_EQ(chip->readStatus() & 0x80, 0x80);
    chip->advance(1);
    EXPECT_EQ(chip->readStatus() & 0x80, 0);
}

// Every feature at once: a checksum of the output, which was identical to that of ymfm.
TEST_F(Ym2151Test, MatchesReferenceOutput) {
    uint32_t random = 1;
    const auto nextRandom = [&random] {
        random = random * 1103515245 + 12345;
        return (random >> 16) & 0xFF;
    };
    for (uint32_t reg = 0x20; reg < 0x100; ++reg) {
        const uint32_t value = nextRandom();
        write(reg, reg >= 0x60 && reg < 0x80 ? value & 0x3F : value);
    }
    write(0x18, 0xD0);
    write(0x19, 0x7F);
    write(0x19, 0xFF);
    write(0x1B, 0x02);
    write(0x0F, 0x90);
    uint32_t hash = 2166136261;
    for (uint32_t i = 0; i < 50000; ++i) {
        if (i % 100 == 0) {
            write(0x08, nextRandom() & 0x7F);
        }
        const Ym2151::Sample sample = next();
        for (const int16_t value : {sample.left, sample.right}) {
            hash = (hash ^ static_cast<uint16_t>(value)) * 16777619;
        }
    }
    EXPECT_EQ(hash, 3771487530U);
}

} // namespace
} // namespace emu::cps1
