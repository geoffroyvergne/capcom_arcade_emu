#include "machines/cps_dash/dash_bus.hpp"
#include "machines/cps_dash/dash_machine.hpp"
#include "machines/cps_dash/kabuki.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace emu::cps_dash {
namespace {

using Bytes = std::vector<uint8_t>;

// --- Decryption ---

// Checksums computed with a separate transcription of the algorithm.
TEST(Kabuki, DecryptsWithEveryKey) {
    constexpr std::array<std::pair<uint32_t, uint32_t>, 4> kExpected{{
        {0x5E91973C, 0x3D47585E},
        {0x41110B2C, 0x366D8557},
        {0x7EFB5E25, 0x6B7AF3DB},
        {0x901D7FE9, 0xC861E569},
    }};
    Bytes rom(0x8100);
    for (std::size_t i = 0; i < rom.size(); ++i) {
        rom[i] = static_cast<uint8_t>(i * 37 + (i >> 8));
    }
    for (uint32_t key = 1; key <= 4; ++key) {
        const KabukiProgram program = decryptKabuki(rom, kabukiKey(key));
        ASSERT_EQ(program.instructions.size(), 0x8000U);
        ASSERT_EQ(program.data.size(), rom.size());
        EXPECT_EQ(crc32(program.instructions), kExpected[key - 1].first) << key;
        EXPECT_EQ(crc32(std::span(program.data).first(0x8000)), kExpected[key - 1].second) << key;
        // The banks are not encrypted.
        EXPECT_TRUE(std::equal(rom.begin() + 0x8000, rom.end(), program.data.begin() + 0x8000));
    }
    EXPECT_THROW(kabukiKey(0), std::invalid_argument);
    EXPECT_THROW(kabukiKey(5), std::invalid_argument);
}

// --- Bus ---

struct DashBusTest : ::testing::Test {
    const cps1::Game& game = *cps1::findGame("dino");
    cps2::SoundBoard sound{{}};
    std::unique_ptr<Bus> bus =
        std::make_unique<Bus>(game, Bytes{0x12, 0x34}, Bytes{0xAB, 0xCD}, sound);
};

TEST_F(DashBusTest, SharesMemoryOnOddBytes) {
    EXPECT_EQ(bus->read16(0), 0x1234);
    EXPECT_EQ(bus->read16(0xF00000), 0xFFAB); // encrypted ROM
    EXPECT_EQ(bus->read8(0xF00003), 0xCD);
    EXPECT_EQ(bus->read16(0xF00004), 0xFFFF);
    bus->write16(0xF00000, 0);
    EXPECT_EQ(bus->read16(0xF00000), 0xFFAB);

    bus->write16(0xF18000, 0x1234);
    bus->write8(0xF19FFF, 0x77);
    bus->write8(0xF19FFE, 0x99); // not connected
    EXPECT_EQ(sound.sharedRam()[0], 0x34);
    EXPECT_EQ(sound.sharedRam()[0xFFF], 0x77);
    EXPECT_EQ(bus->read16(0xF19FFE), 0xFF77);
    bus->write32(0xF1E000, 0x00110022);
    EXPECT_EQ(sound.ram()[0], 0x11);
    EXPECT_EQ(sound.ram()[1], 0x22);
    EXPECT_EQ(bus->read32(0xF1E000), 0xFF11FF22U);

    bus->write16(0xFF0000, 0xBEEF); // the rest is CPS-1
    EXPECT_EQ(bus->read16(0xFF0000), 0xBEEF);
    EXPECT_EQ(bus->main().workRam()[0], 0xBE);
}

TEST_F(DashBusTest, ThirdPlayer) {
    InputState input;
    input.players[2].press(PlayerButton::Right);
    bus->main().setInputs(input);
    EXPECT_EQ(bus->read16(0xF1C000) & 0xFF, 0xFE);
    EXPECT_EQ(bus->read16(0xF1C002), 0xFFFF);
    EXPECT_EQ(bus->read16(0x800000), 0xFFFF);
}

TEST_F(DashBusTest, EepromKeepsSettings) {
    const auto send = [&](uint32_t value, uint32_t count) {
        while (count-- > 0) {
            const uint32_t data = (value >> count) & 1U;
            bus->write8(0xF1C007, static_cast<uint8_t>(0x80 | data));
            bus->write8(0xF1C007, static_cast<uint8_t>(0xC0 | data));
        }
    };
    const auto end = [&] { bus->write8(0xF1C007, 0); };
    send(0x260, 10); // unlock
    end();
    send(0x283, 10); // write byte 3
    send(0x80, 8);
    end();
    bus->reset();
    EXPECT_EQ(bus->eeprom().words()[3] & 0xFF, 0x80);
    send(0x303, 10); // read
    EXPECT_EQ(bus->read16(0xF1C006) & 1, 0);
    send(0, 1);
    EXPECT_EQ(bus->read16(0xF1C006) & 1, 1);
    send(0, 1);
    EXPECT_EQ(bus->read16(0xF1C006) & 1, 0);
}

// --- Machine ---

void putWords(Bytes& rom, std::size_t at, std::initializer_list<uint16_t> words) {
    for (const uint16_t word : words) {
        rom[at++] = static_cast<uint8_t>(word >> 8);
        rom[at++] = static_cast<uint8_t>(word);
    }
}

// Encrypted form of one byte, found by trying them all.
void putEncrypted(Bytes& rom, std::size_t at, uint8_t wanted, bool isInstruction,
                  const KabukiKey& key) {
    for (uint32_t value = 0; value < 0x100; ++value) {
        rom[at] = static_cast<uint8_t>(value);
        const KabukiProgram program = decryptKabuki(std::span(rom).first(at + 1), key);
        if ((isInstruction ? program.instructions : program.data)[at] == wanted) {
            return;
        }
    }
    FAIL() << "no encrypted value";
}

TEST(DashMachine, BothProcessorsRunAndCommunicate) {
    const cps1::Game& game = *cps1::findGame("dino");
    cps1::RomSet roms;
    roms.program.resize(0x1000);
    putWords(roms.program, 0x000, {0x00FF, 0xF000, 0x0000, 0x0400}); // initial SP and PC
    putWords(roms.program, 0x068, {0x0000, 0x0600});                 // autovector 2
    putWords(roms.program, 0x400, {0x46FC, 0x2000, 0x60FE});         // move #$2000,sr; bra *
    putWords(roms.program, 0x600,
             {0x5239, 0x00F1, 0x8003,                 // addq.b #1,$f18003
              0x13F9, 0x00F1, 0x8001, 0x00FF, 0x0000, // move.b $f18001,$ff0000
              0x4E73});                               // rte
    roms.soundProgram.resize(0x18000);
    // Operands are decrypted as data, not as instructions.
    const std::vector<std::pair<uint8_t, bool>> code{
        {0x3E, true}, {0x5A, false},                // ld a,$5a
        {0x32, true}, {0x00, false}, {0xC0, false}, // ld ($c000),a
        {0x18, true}, {0xFE, false},                // jr *
    };
    for (std::size_t i = 0; i < code.size(); ++i) {
        putEncrypted(roms.soundProgram, i, code[i].first, code[i].second,
                     kabukiKey(game.soundKey));
    }

    const auto machine = std::make_unique<Machine>(game, std::move(roms));
    EXPECT_EQ(machine->name(), game.title);
    EXPECT_NEAR(machine->videoSpec().refreshHz, 59.637, 0.001);
    EXPECT_EQ(machine->audioSampleRate(), 44'100U);
    std::size_t samples = 0;
    for (int frame = 0; frame < 10; ++frame) {
        machine->runFrame({});
        samples += machine->audioSamples().size() / 2;
    }
    EXPECT_EQ(machine->sound().sharedRam()[0], 0x5A);
    EXPECT_EQ(machine->sound().sharedRam()[1], 10);
    EXPECT_EQ(machine->bus().main().workRam()[0], 0x5A);
    EXPECT_NEAR(static_cast<double>(samples), 44'100 * 10 / 59.637, 2);

    EXPECT_THROW(Machine(*cps1::findGame("sf2"), {}), std::invalid_argument);
}

} // namespace
} // namespace emu::cps_dash
