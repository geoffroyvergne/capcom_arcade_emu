#include "machines/cps1/msm6295.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <initializer_list>
#include <vector>

namespace emu::cps1 {
namespace {

class Msm6295Test : public ::testing::Test {
protected:
    Msm6295Test() {
        addPhrase(1, 0x400, {0x77, 0x0F});
        addPhrase(2, 0x500, {0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77});
    }
    void addPhrase(std::size_t phrase, std::size_t address, std::initializer_list<uint8_t> data) {
        const std::size_t last = address + data.size() - 1;
        for (std::size_t i = 0; i < 3; ++i) {
            rom[phrase * 8 + i] = static_cast<uint8_t>(address >> (16 - i * 8));
            rom[phrase * 8 + 3 + i] = static_cast<uint8_t>(last >> (16 - i * 8));
        }
        for (const uint8_t byte : data) {
            rom[address++] = byte;
        }
    }
    void play(uint32_t phrase, uint32_t voices, uint32_t attenuation) {
        chip.write(static_cast<uint8_t>(0x80 | phrase));
        chip.write(static_cast<uint8_t>((voices << 4) | attenuation));
    }

    std::vector<uint8_t> rom = std::vector<uint8_t>(Msm6295::kRomSize);
    Msm6295 chip{rom};
};

TEST_F(Msm6295Test, DecodesAdpcmHighNibbleFirst) {
    play(1, 1, 0);
    EXPECT_EQ(chip.readStatus(), 0xF1);
    EXPECT_EQ(chip.clockSample(), 30);            // 2 + 16 + 8 + 4
    EXPECT_EQ(chip.clockSample(), 30 + 63);       // step 34: 4 + 34 + 17 + 8
    EXPECT_EQ(chip.clockSample(), 93 + 9);        // step 73, code 0
    EXPECT_EQ(chip.readStatus(), 0xF1);
    EXPECT_EQ(chip.clockSample(), 102 - (8 + 66 + 33 + 16)); // step 66, negative
    EXPECT_EQ(chip.readStatus(), 0xF0);           // finished
    EXPECT_EQ(chip.clockSample(), 0);
}

TEST_F(Msm6295Test, AttenuationScalesAndSaturates) {
    play(2, 1, 0);
    int32_t last = 0;
    for (int i = 0; i < 16; ++i) {
        last = chip.clockSample();
    }
    EXPECT_EQ(last, 2047);
    play(2, 1, 2); // 6 dB
    EXPECT_EQ(chip.clockSample(), 15);
    chip.reset();
    play(2, 1, 9);
    EXPECT_EQ(chip.readStatus(), 0xF1);
    EXPECT_EQ(chip.clockSample(), 0);
}

TEST_F(Msm6295Test, VoicesAddUpAndStopSeparately) {
    play(2, 1, 0);
    play(2, 8, 0);
    EXPECT_EQ(chip.readStatus(), 0xF9);
    EXPECT_EQ(chip.clockSample(), 60);
    chip.write(0x08); // stop voice 0
    EXPECT_EQ(chip.readStatus(), 0xF8);
    EXPECT_EQ(chip.clockSample(), 93);
    chip.write(0x40);
    EXPECT_EQ(chip.readStatus(), 0xF0);
}

TEST_F(Msm6295Test, BusyVoiceAndEmptyPhraseAreIgnored) {
    play(2, 1, 0);
    chip.clockSample();
    play(1, 1, 0);
    EXPECT_EQ(chip.clockSample(), 93); // still phrase 2
    play(5, 2, 0);
    EXPECT_EQ(chip.readStatus(), 0xF1);
}

TEST_F(Msm6295Test, Pin7SelectsRate) {
    EXPECT_EQ(chip.clocksPerSample(), 132U);
    chip.setPin7(false);
    EXPECT_EQ(chip.clocksPerSample(), 165U);
}

} // namespace
} // namespace emu::cps1
