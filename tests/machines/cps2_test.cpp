#include "common/trace.hpp"
#include "machines/cps1/cps1_tracer.hpp"
#include "machines/cps2/cps2_bus.hpp"
#include "machines/cps2/cps2_game.hpp"
#include "machines/cps2/cps2_machine.hpp"
#include "machines/cps2/cps2_raster.hpp"
#include "machines/cps2/cps2_sound.hpp"
#include "machines/cps2/eeprom_93c46.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <initializer_list>
#include <memory>
#include <span>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace emu::cps2 {
namespace {

using cps1::CpsA;

// --- EEPROM ---

class EepromTest : public ::testing::Test {
protected:
    void clockBits(uint32_t value, uint32_t count) {
        while (count-- > 0) {
            const bool bit = ((value >> count) & 1U) != 0;
            eeprom.setPins(true, false, bit);
            eeprom.setPins(true, true, bit);
        }
    }
    void begin(uint32_t command) { // start bit, 2 bits of opcode, 6 bits of address
        eeprom.setPins(true, false, false);
        clockBits(0, 2); // leading zeros are ignored
        clockBits(0x100 | command, 9);
    }
    void end() { eeprom.setPins(false, false, false); }
    void write(uint32_t address, uint16_t value) {
        begin(0x40 | address);
        clockBits(value, 16);
        end();
    }
    uint32_t read(uint32_t address) {
        begin(0x80 | address);
        EXPECT_FALSE(eeprom.dataOut()); // dummy bit
        uint32_t value = 0;
        for (int i = 0; i < 16; ++i) {
            clockBits(0, 1);
            value = (value << 1) | (eeprom.dataOut() ? 1U : 0U);
        }
        end();
        return value;
    }

    Eeprom93c46 eeprom;
};

TEST_F(EepromTest, WritesOnlyWhenUnlocked) {
    EXPECT_TRUE(eeprom.dataOut()); // ready
    write(5, 0x1234);
    EXPECT_EQ(read(5), 0xFFFFU);
    begin(0x30); // unlock
    end();
    write(5, 0x1234);
    write(63, 0x8001);
    EXPECT_EQ(read(5), 0x1234U);
    EXPECT_EQ(read(63), 0x8001U);
    EXPECT_EQ(read(4), 0xFFFFU);
    begin(0x00); // lock
    end();
    write(5, 0x5555);
    EXPECT_EQ(read(5), 0x1234U);

    eeprom.reset();
    EXPECT_EQ(eeprom.words()[5], 0x1234);
}

TEST(Eeprom, CanBe128Bytes) {
    Eeprom93c46 eeprom{true};
    EXPECT_EQ(eeprom.words().size(), 128U);
    const auto send = [&](uint32_t value, uint32_t count) {
        while (count-- > 0) {
            const bool bit = ((value >> count) & 1U) != 0;
            eeprom.setPins(true, false, bit);
            eeprom.setPins(true, true, bit);
        }
    };
    const auto end = [&] { eeprom.setPins(false, false, false); };
    end();
    send(0x260, 10); // unlock: start bit, 2 bits of opcode, 7 bits of address
    end();
    send(0x280 | 100, 10); // write
    send(0xA7, 8);
    end();
    EXPECT_EQ(eeprom.words()[100] & 0xFF, 0xA7);
    send(0x300 | 100, 10); // read
    EXPECT_FALSE(eeprom.dataOut());
    uint32_t value = 0;
    for (int i = 0; i < 8; ++i) {
        send(0, 1);
        value = value << 1 | (eeprom.dataOut() ? 1U : 0U);
    }
    EXPECT_EQ(value, 0xA7U);
}

TEST_F(EepromTest, ErasesAndFills) {
    begin(0x30);
    end();
    begin(0x10); // write all
    clockBits(0xA5A5, 16);
    end();
    EXPECT_EQ(read(0), 0xA5A5U);
    begin(0xC0 | 7); // erase one word
    end();
    EXPECT_EQ(read(7), 0xFFFFU);
    EXPECT_EQ(read(8), 0xA5A5U);
    begin(0x20); // erase all
    end();
    EXPECT_EQ(read(8), 0xFFFFU);
}

TEST_F(EepromTest, ChipSelectAbortsCommand) {
    begin(0x30);
    end();
    begin(0x40 | 3);
    clockBits(0, 15);
    end();
    EXPECT_EQ(read(3), 0xFFFFU);
}

// --- Raster counters ---

TEST(RasterCounters, InterruptWhenCounterReachesZero) {
    RasterCounters raster;
    raster.write(0x10, 100);
    raster.write(0x12, 200);
    raster.write(0x0E, 0x30 << 1);
    std::vector<uint32_t> lines;
    for (uint32_t line = 0; line < 262; ++line) {
        if (raster.beginLine(line)) {
            lines.push_back(line);
        }
    }
    EXPECT_EQ(lines, (std::vector<uint32_t>{100, 200}));
    EXPECT_EQ(raster.interruptColumn(), 0x60U);
}

TEST(RasterCounters, ReloadBitRestartsCounter) {
    RasterCounters raster;
    raster.beginLine(0);
    raster.write(0x10, 0x8000 | 2);
    EXPECT_EQ(raster.read(0x10, 0), 2);
    EXPECT_FALSE(raster.beginLine(1));
    EXPECT_TRUE(raster.beginLine(2));
}

TEST(RasterCounters, DefaultValuesNeverInterrupt) {
    RasterCounters raster;
    for (int frame = 0; frame < 3; ++frame) {
        for (uint32_t line = 0; line < 262; ++line) {
            EXPECT_FALSE(raster.beginLine(line));
        }
    }
}

// --- Bus ---

class Cps2BusTest : public ::testing::Test {
protected:
    Bus makeBus(std::span<const ControlBit> controls) {
        return {controls, {0x11, 0x22, 0x33, 0x44}, {0xAA, 0xBB, 0xCC, 0xDD}, sound};
    }

    SoundBoard sound{{}};
};

TEST_F(Cps2BusTest, OnlyFetchesAreDecrypted) {
    const auto bus = std::make_unique<Bus>(makeBus(findGame("ssf2")->controls));
    EXPECT_EQ(bus->read16(2), 0x3344);
    EXPECT_EQ(bus->read8(1), 0x22);
    EXPECT_EQ(bus->fetch16(2), 0xCCDD);
    EXPECT_EQ(bus->fetch8(1), 0xBB);
    EXPECT_EQ(bus->peek16(0), 0x1122);
    EXPECT_EQ(bus->peekCode(0), 0xAABB);
    bus->write16(0, 0);
    EXPECT_EQ(bus->read16(0), 0x1122);

    bus->write16(0xFF0000, 0x4E71); // RAM is never encrypted
    EXPECT_EQ(bus->fetch16(0xFF0000), 0x4E71);
    EXPECT_THROW(Bus(findGame("ssf2")->controls, {1, 2}, {}, sound), std::invalid_argument);
}

TEST_F(Cps2BusTest, RamAreasCoverTheirWholeRange) {
    const auto bus = std::make_unique<Bus>(makeBus(findGame("ssf2")->controls));
    for (const uint32_t address : {0x660000U, 0x663FFEU, 0x664000U, 0x700000U, 0x701FFEU, 0x708000U,
                                   0x709FFEU, 0x900000U, 0x92FFFEU, 0xFF0000U, 0xFFFFFEU}) {
        bus->write32(address & ~2U, 0);
        bus->write16(address, 0xA55A);
        bus->write8(address + 1, 0x11);
        EXPECT_EQ(bus->read16(address), 0xA511) << std::hex << address;
        EXPECT_EQ(bus->read8(address), 0xA5) << std::hex << address;
    }
    for (const uint32_t address : {0x000004U, 0x664002U, 0x65FFFEU, 0x702000U, 0x930000U}) {
        EXPECT_FALSE(bus->peek16(address).has_value()) << std::hex << address;
        EXPECT_EQ(bus->read16(address), 0xFFFF) << std::hex << address;
    }
}

TEST_F(Cps2BusTest, SpriteRamBanksAreExchanged) {
    const auto bus = std::make_unique<Bus>(makeBus(findGame("ssf2")->controls));
    bus->write16(0x700010, 0x1111);
    bus->write16(0x708010, 0x2222);
    EXPECT_EQ(bus->read16(0x70E010), 0x2222); // mirror
    EXPECT_EQ(bus->objectRam()[0x10], 0x11);
    bus->write16(0x8040E0, 1);
    EXPECT_EQ(bus->read16(0x700010), 0x2222);
    EXPECT_EQ(bus->read16(0x708010), 0x1111);
    EXPECT_EQ(bus->objectRam()[0x10], 0x22);
    bus->write8(0x8040E0, 0); // the bit is on the lower half
    EXPECT_EQ(bus->read16(0x700010), 0x2222);
    bus->write8(0x8040E1, 0);
    EXPECT_EQ(bus->read16(0x700010), 0x1111);
}

TEST_F(Cps2BusTest, VideoRegistersHaveAMirror) {
    const auto bus = std::make_unique<Bus>(makeBus(findGame("ssf2")->controls));
    bus->write16(0x804102, 0x9000);
    EXPECT_EQ(bus->video().cpsA(CpsA::Scroll1Base), 0x9000);
    bus->write16(0x800102, 0x9040);
    EXPECT_EQ(bus->video().cpsA(CpsA::Scroll1Base), 0x9040);
    bus->write16(0x804140, 0x1234);
    bus->write16(0x800142, 0x5678);
    EXPECT_EQ(bus->read16(0x804144), 0x0060);
    EXPECT_EQ(bus->read16(0x800146), 0x0626);
    bus->write16(0x804150, 0x8042);
    EXPECT_EQ(bus->read16(0x804150), 0x0042);
    bus->write16(0x400004, 0x1230);
    bus->write8(0x400005, 0x40);
    EXPECT_EQ(bus->objectRegister(ObjectReg::LayerPriority), 0x1240);
}

// "Phoenix" sets are modified to reach the sprite registers through the end of RAM.
TEST_F(Cps2BusTest, PhoenixSetsReachSpriteRegistersThroughRam) {
    for (const bool isPhoenix : {false, true}) {
        const auto bus = std::make_unique<Bus>(findGame("ssf2")->controls, std::vector<uint8_t>{},
                                               std::vector<uint8_t>{}, sound, isPhoenix);
        bus->write16(0xFFFFF4, 0x1230);
        bus->write8(0xFFFFF5, 0x40);
        EXPECT_EQ(bus->read16(0xFFFFF4), 0x1240);
        EXPECT_EQ(bus->objectRegister(ObjectReg::LayerPriority), isPhoenix ? 0x1240 : 0);
    }
}

TEST_F(Cps2BusTest, SharedRamIsOnOddBytes) {
    const auto bus = std::make_unique<Bus>(makeBus(findGame("ssf2")->controls));
    bus->write16(0x618000, 0x1234);
    bus->write8(0x619FFF, 0x77);
    bus->write8(0x619FFE, 0x99);
    EXPECT_EQ(sound.sharedRam()[0], 0x34);
    EXPECT_EQ(sound.sharedRam()[0xFFF], 0x77);
    EXPECT_EQ(bus->read16(0x618000), 0xFF34);
    EXPECT_EQ(bus->read8(0x619FFF), 0x77);
}

TEST_F(Cps2BusTest, EepromIsReachedThroughPorts) {
    const auto bus = std::make_unique<Bus>(makeBus(findGame("ssf2")->controls));
    EXPECT_EQ(bus->read16(0x804020), 0xFFFF);
    const auto clockBits = [&](uint32_t value, uint32_t count) {
        while (count-- > 0) {
            const uint32_t data = ((value >> count) & 1U) << 4;
            bus->write8(0x804040, static_cast<uint8_t>(0x40 | data));
            bus->write8(0x804040, static_cast<uint8_t>(0x60 | data));
        }
    };
    const auto end = [&] { bus->write8(0x804040, 0); };
    clockBits(0x130, 9); // unlock
    end();
    clockBits(0x142, 9); // write word 2
    clockBits(0x7FFF, 16);
    end();
    EXPECT_EQ(bus->eeprom().words()[2], 0x7FFF);
    clockBits(0x182, 9); // read it back
    clockBits(0, 1);
    EXPECT_EQ(bus->read16(0x804020), 0xFFFE);
    clockBits(0, 1);
    EXPECT_EQ(bus->read16(0x804020), 0xFFFF);
    bus->reset();
    EXPECT_EQ(bus->eeprom().words()[2], 0x7FFF);
}

struct InputCase {
    std::size_t player;
    PlayerButton button;
    std::size_t port; // $804000, $804010, $804020
    uint16_t bit;     // 0: not connected
};

void checkInputs(Bus& bus, std::initializer_list<InputCase> cases) {
    for (const InputCase& test : cases) {
        InputState input;
        input.players[test.player].press(test.button);
        bus.setInputs(input);
        for (std::size_t port = 0; port < 3; ++port) {
            const uint32_t expected = port == test.port ? 0xFFFFU & ~test.bit : 0xFFFFU;
            EXPECT_EQ(bus.read16(0x804000 + static_cast<uint32_t>(port) * 0x10), expected)
                << "player " << test.player + 1 << " button " << static_cast<int>(test.button);
        }
    }
}

TEST_F(Cps2BusTest, SixButtonControls) {
    const auto bus = std::make_unique<Bus>(makeBus(findGame("ssf2")->controls));
    checkInputs(*bus, {{0, PlayerButton::Right, 0, 0x0001},   {0, PlayerButton::Left, 0, 0x0002},
                       {0, PlayerButton::Down, 0, 0x0004},    {1, PlayerButton::Up, 0, 0x0800},
                       {0, PlayerButton::Button1, 0, 0x0010}, {1, PlayerButton::Button3, 0, 0x4000},
                       {0, PlayerButton::Button4, 1, 0x0001}, {0, PlayerButton::Button5, 1, 0x0002},
                       {0, PlayerButton::Button6, 1, 0x0004}, {1, PlayerButton::Button4, 1, 0x0010},
                       {1, PlayerButton::Button5, 1, 0x0020}, {1, PlayerButton::Button6, 2, 0x4000},
                       {0, PlayerButton::Start, 2, 0x0100},   {1, PlayerButton::Start, 2, 0x0200},
                       {0, PlayerButton::Coin, 2, 0x1000},    {1, PlayerButton::Coin, 2, 0x2000},
                       {2, PlayerButton::Coin, 2, 0x0000}});
}

TEST_F(Cps2BusTest, FourPlayerControls) {
    const auto bus = std::make_unique<Bus>(makeBus(findGame("ddtod")->controls));
    checkInputs(*bus, {{0, PlayerButton::Button4, 0, 0x0080}, {1, PlayerButton::Button4, 0, 0x8000},
                       {2, PlayerButton::Right, 1, 0x0001},   {3, PlayerButton::Button4, 1, 0x8000},
                       {0, PlayerButton::Button5, 0, 0x0000}, {2, PlayerButton::Start, 2, 0x0400},
                       {3, PlayerButton::Coin, 2, 0x8000}});
    InputState input;
    input.service = true;
    input.test = true;
    bus->setInputs(input);
    EXPECT_EQ(bus->read16(0x804020), 0xFFF9);
}

// --- Sound board ---

TEST(Cps2Sound, Z80WaitsForReleaseThenRuns) {
    std::vector<uint8_t> program(0x14000);
    const std::vector<uint8_t> main{0x31, 0x00, 0xF8,  // ld   sp,$f800
                                    0x3E, 0x01,        // ld   a,1
                                    0x32, 0x03, 0xD0,  // ld   ($d003),a
                                    0x3A, 0x00, 0x80,  // ld   a,($8000)
                                    0x32, 0xFF, 0xCF,  // ld   ($cfff),a
                                    0x3A, 0x07, 0xD0,  // ld   a,($d007)
                                    0x32, 0xFE, 0xCF,  // ld   ($cffe),a
                                    0xED, 0x56, 0xFB,  // im 1; ei
                                    0x18, 0xFE};       // jr   *
    std::ranges::copy(main, program.begin());
    const std::vector<uint8_t> handler{0x21, 0x00, 0xC0, 0x34, 0xFB, 0xC9}; // inc ($c000)
    std::ranges::copy(handler, program.begin() + 0x38);
    program.resize(0x18000);
    program[0x14000] = 0x77;

    SoundBoard board(program);
    board.run(10'000);
    EXPECT_EQ(board.sharedRam()[0xFFF], 0);
    board.setCpuReset(false);
    board.run(SoundBoard::kClockHz / 10);
    EXPECT_EQ(board.sharedRam()[0xFFF], 0x77);
    EXPECT_EQ(board.sharedRam()[0xFFE], 0x80);
    EXPECT_NEAR(board.sharedRam()[0], 25, 1); // 250 interrupts per second
    board.setCpuReset(true);
    EXPECT_EQ(board.cpu().programCounter(), 0U);
}

// Z80 program that writes a list of DSP registers, then stops.
std::vector<uint8_t> dspProgram(std::initializer_list<std::pair<uint8_t, uint16_t>> writes) {
    std::vector<uint8_t> program(0x8000);
    const std::vector<uint8_t> main{0x21, 0x00, 0x01,  // ld   hl,$0100
                                    0x06, static_cast<uint8_t>(writes.size()), // ld b,count
                                    0x3A, 0x07, 0xD0,  // wait: ld a,($d007)
                                    0xB7,              // or   a
                                    0xF2, 0x05, 0x00,  // jp   p,wait
                                    0x11, 0x00, 0xD0,  // ld   de,$d000
                                    0x7E, 0x23, 0x12, 0x13, // ld a,(hl); inc hl; ld (de),a; inc de
                                    0x7E, 0x23, 0x12, 0x13,
                                    0x7E, 0x23, 0x12, 0x13,
                                    0x10, 0xE8,        // djnz wait
                                    0x18, 0xFE};       // jr   *
    std::ranges::copy(main, program.begin());
    auto at = program.begin() + 0x100;
    for (const auto& [number, value] : writes) {
        *at++ = static_cast<uint8_t>(value >> 8);
        *at++ = static_cast<uint8_t>(value);
        *at++ = number;
    }
    return program;
}

TEST(Cps2Sound, Z80PlaysNoteOnDsp) {
    std::vector<uint8_t> samples(0x10000);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = (i & 16) != 0 ? 40 : 216; // 32 samples per period
    }
    // Voice 0 at half speed, on the right.
    SoundBoard board(dspProgram({{0x80, 0x160}, {0x02, 0x0800}, {0x04, 0x1000}, {0x05, 0x1000},
                                 {0x06, 0x4000}}),
                     samples);
    board.setCpuReset(false);
    std::size_t frames = 0;
    int rises = 0;
    bool isHigh = false;
    int peakLeft = 0;
    for (int i = 0; i < 100; ++i) { // one second
        board.clearSamples();
        board.run(SoundBoard::kClockHz / 100);
        const auto output = board.samples();
        frames += output.size() / 2;
        for (std::size_t at = 0; at < output.size(); at += 2) {
            peakLeft = std::max(peakLeft, std::abs(output[at]));
            const int16_t right = output[at + 1];
            rises += !isHigh && right > 5000 ? 1 : 0;
            isHigh = right > 5000 || (isHigh && right > -5000);
        }
    }
    EXPECT_NEAR(static_cast<double>(frames), 44100, 2);
    EXPECT_NEAR(rises, 24038.46 / 64, 2); // Hz
    EXPECT_EQ(peakLeft, 0);
}

TEST(Cps2Sound, ExcessOutputIsLost) {
    SoundBoard board{{}};
    board.run(SoundBoard::kClockHz / 10);
    EXPECT_EQ(board.samples().size(), 2048U);
    board.reset();
    EXPECT_TRUE(board.samples().empty());
}

// --- Machine ---

// Boots like a real game: the instructions only exist in the decrypted copy, and the data
// between them only in the original one.
class Cps2MachineTest : public ::testing::Test {
protected:
    Cps2MachineTest() {
        code(0x000, {0x00FF, 0xF000, 0x0000, 0x0400}); // the reset vector is encrypted...
        data(0x068, {0x0000, 0x0600});                 // ...the others are not
        data(0x070, {0x0000, 0x0700});
        code(0x400, {
                        0x33F8, 0x0800, 0x00FF, 0x0000, // move.w $800.w,$ff0000
                        0x33FC, 0x0032, 0x0080, 0x4150, // move.w #50,$804150
                        0x13FC, 0x0008, 0x0080, 0x4041, // move.b #8,$804041
                        0x46FC, 0x2000,                 // move   #$2000,sr
                        0x60FE,                         // bra.s  *
                    });
        data(0x800, {0xBEEF});
        code(0x600, {0x5279, 0x00FF, 0x0002, 0x4E73}); // addq.w #1,$ff0002; rte
        code(0x700, {
                        0x5279, 0x00FF, 0x0004,         // addq.w #1,$ff0004
                        0x33F9, 0x0080, 0x4150, 0x00FF, 0x0006, // move.w $804150,$ff0006
                        0x4E73,                         // rte
                    });
    }

    static void put(std::vector<uint8_t>& rom, uint32_t address,
                    std::initializer_list<uint32_t> words) {
        for (const uint32_t word : words) {
            rom[address++] = static_cast<uint8_t>(word >> 8);
            rom[address++] = static_cast<uint8_t>(word);
        }
    }
    void code(uint32_t address, std::initializer_list<uint32_t> words) {
        put(roms.instructions, address, words);
    }
    void data(uint32_t address, std::initializer_list<uint32_t> words) {
        put(roms.program, address, words);
    }
    std::unique_ptr<Machine> boot() const {
        return std::make_unique<Machine>(*findGame("ssf2"), roms);
    }

    RomSet roms{.program = std::vector<uint8_t>(0x1000, 0xFF),
                .instructions = std::vector<uint8_t>(0x1000, 0xFF)};
};

TEST_F(Cps2MachineTest, RunsEncryptedProgramAndInterrupts) {
    const auto machine = boot();
    for (int i = 0; i < 10; ++i) {
        machine->runFrame({});
    }
    EXPECT_FALSE(machine->cpu().isHalted());
    EXPECT_EQ(machine->bus().peek16(0xFF0000), 0xBEEF);
    EXPECT_EQ(machine->bus().peek16(0xFF0002), 10); // vertical blank
    EXPECT_EQ(machine->bus().peek16(0xFF0004), 9);  // set after line 0 of the first frame
    EXPECT_EQ(machine->bus().peek16(0xFF0006), 0);  // on the line where the counter ends
    EXPECT_NEAR(machine->videoSpec().refreshHz, 59.637, 0.001);
}

TEST_F(Cps2MachineTest, FramesHaveStereoSound) {
    const auto machine = boot();
    std::size_t values = 0;
    constexpr int kFrames = 240;
    for (int i = 0; i < kFrames; ++i) {
        machine->runFrame({});
        ASSERT_EQ(machine->audioSamples().size() % 2, 0U);
        values += machine->audioSamples().size();
    }
    // The length follows the exact frame rate, less at most one DSP sample in progress.
    EXPECT_NEAR(static_cast<double>(values) / 2,
                kFrames * machine->audioSampleRate() / machine->videoSpec().refreshHz, 3);
}

TEST_F(Cps2MachineTest, RasterInterruptSplitsPicture) {
    // The raster interrupt enables scroll 1, all white, and the vertical blank disables it.
    code(0x700, {0x33FC, 0x0042, 0x0080, 0x4166, 0x4E73}); // move.w #$42,$804166
    code(0x600, {0x33FC, 0x0000, 0x0080, 0x4166,           // move.w #0,$804166
                 0x33FC, 0xFFFF, 0x0092, 0x0000,           // move.w #$ffff,$920000
                 0x33FC, 0x0002, 0x0080, 0x4170,           // move.w #2,$804170
                 0x33FC, 0x9200, 0x0080, 0x410A,           // move.w #$9200,$80410a
                 0x4E73});
    roms.graphics.assign(0x200, 0x00);
    const auto machine = boot();
    for (int i = 0; i < 3; ++i) {
        machine->runFrame({});
    }
    const auto line = [&](uint32_t y) { return machine->framebuffer()[y * Machine::kWidth]; };
    const uint32_t white = packRgba8888(0xFF, 0xFF, 0xFF);
    EXPECT_EQ(line(0), packRgba8888(0, 0, 0));
    EXPECT_EQ(line(50 - 16), packRgba8888(0, 0, 0)); // the line of the interrupt
    EXPECT_EQ(line(51 - 16), white);
    EXPECT_EQ(line(223), white);
}

TEST_F(Cps2MachineTest, ResetRestartsDeterministically) {
    const auto used = boot();
    for (int i = 0; i < 5; ++i) {
        used->runFrame({});
    }
    used->reset();
    const auto fresh = boot();
    for (int i = 0; i < 3; ++i) {
        used->runFrame({});
        fresh->runFrame({});
    }
    EXPECT_EQ(used->cpu().registers(), fresh->cpu().registers());
    EXPECT_TRUE(std::ranges::equal(used->bus().workRam(), fresh->bus().workRam()));
    EXPECT_TRUE(std::ranges::equal(used->framebuffer(), fresh->framebuffer()));
}

TEST_F(Cps2MachineTest, TraceShowsDecryptedCodeAndRegisterNames) {
    if (!kTraceEnabled) {
        GTEST_SKIP() << "tracing is compiled out";
    }
    const auto machine = boot();
    std::ostringstream output;
    cps1::Tracer tracer(output, cps1::Tracer::Mode::NewCode, machine->bus());
    machine->setTracer(&tracer);
    machine->runFrame({});
    const std::string text = output.str();
    EXPECT_NE(text.find("move.w  #$32,$804150"), std::string::npos) << text;
    EXPECT_NE(text.find("> write 804150 CPS-B raster line 1 = 0032"), std::string::npos) << text;
    EXPECT_NE(text.find("> write 804041 EEPROM, coin control and Z80 reset = 08"),
              std::string::npos)
        << text;
}

} // namespace
} // namespace emu::cps2
