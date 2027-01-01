#include "machines/cps1/cps1_bus.hpp"
#include "machines/cps1/cps1_game.hpp"
#include "machines/cps1/cps1_machine.hpp"
#include "machines/cps1/cps1_sound.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <initializer_list>
#include <memory>
#include <vector>

namespace emu::cps1 {
namespace {

TEST(Cps1GameSound, RomsHaveTheHardwareSizes) {
    for (const Game& game : games()) {
        const bool hasQSound = game.board == Board::QSound;
        EXPECT_GE(game.soundProgram.size, 0x18000U) << game.name;
        EXPECT_EQ(game.soundProgram.files.at(0).segments.at(0).length, 0x8000U) << game.name;
        EXPECT_GE(game.soundSamples.size, hasQSound ? 0x200000U : 0U) << game.name;
        if (!hasQSound && game.soundSamples.size != 0) { // area88 and others have no samples
            EXPECT_EQ(game.soundSamples.size, Msm6295::kRomSize) << game.name;
        }
    }
}

class Cps1SoundTest : public ::testing::Test {
protected:
    static constexpr uint32_t kClocksPerFrame = 60022;

    void put(std::size_t address, std::initializer_list<uint8_t> bytes) {
        std::ranges::copy(bytes, rom.begin() + static_cast<std::ptrdiff_t>(address));
    }
    void start() {
        bus = std::make_unique<Bus>(game, std::vector<uint8_t>{});
        sound = std::make_unique<Sound>(rom, samples, *bus);
    }

    // Sets up the YM2151 from a table, waits for a command, then plays an A (440 Hz).
    // Timer A interrupts every 512 samples and is counted at $D000.
    void loadMusicDriver() {
        put(0x0000, {
                        0xF3,             // di
                        0x31, 0x00, 0xD8, // ld   sp,$d800
                        0xED, 0x56,       // im   1
                        0xC3, 0x00, 0x01, // jp   $0100
                    });
        put(0x0038, {
                        0xF5,             // push af
                        0x3A, 0x00, 0xD0, // ld   a,($d000)
                        0x3C,             // inc  a
                        0x32, 0x00, 0xD0, // ld   ($d000),a
                        0x3E, 0x14,       // ld   a,$14
                        0x32, 0x00, 0xF0, // ld   ($f000),a
                        0x3E, 0x15,       // ld   a,$15
                        0x32, 0x01, 0xF0, // ld   ($f001),a
                        0xF1,             // pop  af
                        0xFB,             // ei
                        0xC9,             // ret
                    });
        put(0x0100, {
                        0x21, 0x00, 0x02, // ld   hl,$0200
                        0x7E,             // ld   a,(hl)       $0103
                        0xB7,             // or   a
                        0x28, 0x0B,       // jr   z,$0112
                        0x32, 0x00, 0xF0, // ld   ($f000),a
                        0x23,             // inc  hl
                        0x7E,             // ld   a,(hl)
                        0x32, 0x01, 0xF0, // ld   ($f001),a
                        0x23,             // inc  hl
                        0x18, 0xF1,       // jr   $0103
                        0xFB,             // ei                $0112
                        0x3A, 0x08, 0xF0, // ld   a,($f008)    $0113
                        0x32, 0x01, 0xD0, // ld   ($d001),a
                        0xB7,             // or   a
                        0x28, 0xF7,       // jr   z,$0113
                        0xF3,             // di
                        0x3E, 0x08,       // ld   a,8
                        0x32, 0x00, 0xF0, // ld   ($f000),a
                        0x3E, 0x78,       // ld   a,$78
                        0x32, 0x01, 0xF0, // ld   ($f001),a
                        0xFB,             // ei
                        0x18, 0xFE,       // jr   *
                    });
        put(0x0200, {
                        0x20, 0xC7, 0x28, 0x4A,                         // operators in parallel
                        0x40, 0x01, 0x48, 0x01, 0x50, 0x01, 0x58, 0x01, // frequency x 1
                        0x68, 0x7F, 0x70, 0x7F, 0x78, 0x7F,             // only M1 is audible
                        0x80, 0x1F, 0x88, 0x1F, 0x90, 0x1F, 0x98, 0x1F, // instant attack
                        0x10, 0x80, 0x14, 0x15,                         // timer A
                        0x00,
                    });
    }

    Game game = *findGame("ffight");
    std::vector<uint8_t> rom = std::vector<uint8_t>(0x18000);
    std::vector<uint8_t> samples = std::vector<uint8_t>(Msm6295::kRomSize);
    std::unique_ptr<Bus> bus;
    std::unique_ptr<Sound> sound;
};

TEST_F(Cps1SoundTest, MemoryMap) {
    rom[0x10000] = 0x11;
    rom[0x13FFF] = 0x22;
    rom[0x14000] = 0x33;
    put(0, {
               0x31, 0x00, 0xD8, // ld   sp,$d800
               0x3A, 0x00, 0x80, // ld   a,($8000)
               0x32, 0x00, 0xD0, // ld   ($d000),a
               0x3A, 0xFF, 0xBF, // ld   a,($bfff)
               0x32, 0x01, 0xD0, // ld   ($d001),a
               0x3E, 0x01,       // ld   a,1
               0x32, 0x04, 0xF0, // ld   ($f004),a
               0x3A, 0x00, 0x80, // ld   a,($8000)
               0x32, 0x02, 0xD0, // ld   ($d002),a
               0x3A, 0x08, 0xF0, // ld   a,($f008)
               0x32, 0x03, 0xD0, // ld   ($d003),a
               0x3A, 0x0A, 0xF0, // ld   a,($f00a)
               0x32, 0xFF, 0xD7, // ld   ($d7ff),a
               0x3A, 0x02, 0xF0, // ld   a,($f002)
               0x32, 0x04, 0xD0, // ld   ($d004),a
               0x18, 0xFE,       // jr   *
           });
    start();
    bus->write8(0x800181, 0x44);
    bus->write8(0x800189, 0x55);
    sound->run(1000);
    EXPECT_EQ(sound->ram()[0], 0x11);
    EXPECT_EQ(sound->ram()[1], 0x22);
    EXPECT_EQ(sound->ram()[2], 0x33);
    EXPECT_EQ(sound->ram()[3], 0x44);
    EXPECT_EQ(sound->ram()[0x7FF], 0x55);
    EXPECT_EQ(sound->ram()[4], 0xF0);
}

TEST_F(Cps1SoundTest, TimerInterruptsReachTheCpu) {
    loadMusicDriver();
    start();
    sound->run(100 * 512 * 64 + 5000);
    EXPECT_EQ(sound->ram()[0], 100);
}

TEST_F(Cps1SoundTest, SamplePlayerIsMixed) {
    samples[8 + 1] = 0x04; // phrase 1: $000400 to $0007FF
    samples[8 + 4] = 0x07;
    samples[8 + 5] = 0xFF;
    std::fill_n(samples.begin() + 0x400, 0x400, uint8_t{0x77}); // rises to the maximum
    put(0, {
               0x3E, 0x81,       // ld   a,$81
               0x32, 0x02, 0xF0, // ld   ($f002),a
               0x3E, 0x10,       // ld   a,$10
               0x32, 0x02, 0xF0, // ld   ($f002),a
               0x18, 0xFE,       // jr   *
           });
    start();
    sound->run(kClocksPerFrame);
    EXPECT_NEAR(sound->samples().back(), 2047 * 16 * 30 / 100, 2);
    // 2048 samples at 1 MHz / 132 last 270 ms.
    for (int i = 0; i < 15; ++i) {
        sound->clearSamples();
        sound->run(kClocksPerFrame);
    }
    EXPECT_NEAR(sound->samples()[100], 9825, 2);
    sound->clearSamples();
    sound->run(kClocksPerFrame);
    EXPECT_EQ(sound->samples().back(), 0);
}

TEST_F(Cps1SoundTest, UnreadSamplesDoNotOverflow) {
    start();
    sound->run(kClocksPerFrame * 5);
    EXPECT_EQ(sound->samples().size(), 2048U);
}

// The whole chain: the 68000 sends a command, and a note comes out of IMachine.
class Cps1SoundMachineTest : public Cps1SoundTest {
protected:
    std::unique_ptr<Machine> makeMachine() {
        loadMusicDriver();
        std::vector<uint8_t> program(0x1000);
        const uint16_t code[] = {0x13FC, 0x0001, 0x0080, 0x0181, 0x60FE}; // move.b #1,$800181
        program[1] = 0xFF;
        program[2] = 0xF0;
        program[6] = 0x04;
        std::size_t at = 0x400;
        for (const uint16_t word : code) {
            program[at++] = static_cast<uint8_t>(word >> 8);
            program[at++] = static_cast<uint8_t>(word);
        }
        return std::make_unique<Machine>(game, RomSet{program, {}, rom, samples});
    }
};

TEST_F(Cps1SoundMachineTest, CommandFromMainCpuPlaysNote) {
    const auto machine = makeMachine();
    EXPECT_EQ(machine->audioSampleRate(), 44100U);
    std::vector<int16_t> audio;
    for (int i = 0; i < 120; ++i) {
        machine->runFrame({});
        const auto frame = machine->audioSamples();
        EXPECT_NEAR(static_cast<double>(frame.size()), 1479, 3);
        audio.insert(audio.end(), frame.begin(), frame.end());
    }
    EXPECT_EQ(machine->sound().ram()[1], 1);

    uint32_t edges = 0;
    for (std::size_t i = 2; i < 44100 * 2; i += 2) {
        ASSERT_EQ(audio[i], audio[i + 1]);
        edges += audio[i] > 0 && audio[i - 2] <= 0 ? 1 : 0;
    }
    EXPECT_NEAR(edges, 440, 2);
    EXPECT_NEAR(*std::ranges::max_element(audio), 8188 * 70 / 100, 60);
}

TEST_F(Cps1SoundMachineTest, SoundIsDeterministicAcrossReset) {
    const auto used = makeMachine();
    const auto fresh = makeMachine();
    for (int i = 0; i < 7; ++i) {
        used->runFrame({});
    }
    used->reset();
    EXPECT_TRUE(used->audioSamples().empty());
    for (int i = 0; i < 5; ++i) {
        used->runFrame({});
        fresh->runFrame({});
        ASSERT_TRUE(std::ranges::equal(used->audioSamples(), fresh->audioSamples())) << i;
    }
}

} // namespace
} // namespace emu::cps1
