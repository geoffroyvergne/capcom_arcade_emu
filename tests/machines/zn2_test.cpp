#include "machines/zn2/zn2_bus.hpp"
#include "machines/zn2/zn2_game.hpp"
#include "machines/zn2/zn2_machine.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <set>
#include <utility>
#include <vector>

namespace emu::zn2 {
namespace {

using Bytes = std::vector<uint8_t>;

void setWord(Bytes& rom, uint32_t offset, uint32_t value) {
    for (uint32_t i = 0; i < 4; ++i) {
        rom[offset + i] = static_cast<uint8_t>(value >> (8 * i));
    }
}

// --- Games ---

TEST(Zn2Game, EveryGameIsFullyDescribed) {
    std::set<std::string_view> names;
    for (const Game& game : games()) {
        EXPECT_TRUE(names.insert(game.name).second) << game.name;
        EXPECT_EQ(findGame(game.name), &game);
        EXPECT_FALSE(game.controls.empty()) << game.name;
        EXPECT_EQ(game.region.size, 0x80000U) << game.name;
        EXPECT_EQ(game.program.size % 0x400000, 0U) << game.name;
        EXPECT_EQ(game.soundProgram.size, 0x48000U) << game.name;
        EXPECT_EQ(game.soundSamples.size, 0x400000U) << game.name;
        EXPECT_EQ(game.key.size, SecurityChip::kKeySize) << game.name;
        for (const RomRegion* region : {&game.region, &game.program, &game.soundProgram,
                                        &game.soundSamples, &game.key}) {
            EXPECT_FALSE(region->files.empty()) << game.name;
        }
        if (!game.parent.empty()) {
            ASSERT_NE(findGame(game.parent), nullptr) << game.name;
        }
    }
    EXPECT_EQ(names.size(), 28U);
    EXPECT_EQ(findGame("coh3002c"), nullptr); // the board is not a game
}

// --- Bus ---

struct Zn2BusTest : testing::Test {
    static RomSet makeRoms() {
        RomSet roms;
        roms.bios = {0x11, 0x22, 0x33, 0x44};
        roms.region = {0x55, 0x66};
        roms.program.resize(0xC00000);
        roms.program[0] = 1;
        roms.program[0x400000] = 2;
        roms.program[0x800000] = 3;
        return roms;
    }

    const Game& game = *findGame("sfex2");
    cps2::SoundBoard sound{{}};
    std::unique_ptr<Bus> bus = std::make_unique<Bus>(game, makeRoms(), sound);
};

TEST_F(Zn2BusTest, Memories) {
    bus->write32(0x1F801060, 0x300); // 4 MB
    bus->write32(0x3FFFFC, 0x12345678);
    EXPECT_EQ(bus->read8(0x3FFFFC), 0x78);
    EXPECT_EQ(bus->read16(0x3FFFFE), 0x1234);
    EXPECT_EQ(bus->fetch32(0x3FFFFC), 0x12345678U);
    bus->write16(0x1F8003FE, 0xABCD);
    EXPECT_EQ(bus->read32(0x1F8003FC), 0xABCD0000U);

    EXPECT_EQ(bus->read32(0x1FC00000), 0x44332211U);
    EXPECT_EQ(bus->read16(0x1FB80000), 0x6655);
    EXPECT_EQ(bus->read8(0x1F000000), 1);
    EXPECT_EQ(bus->read8(0x1F400000), 2);
    bus->write16(0x1FB00000, 1);
    EXPECT_EQ(bus->read8(0x1F400000), 3);
    bus->write16(0x1FB00000, 5); // beyond the ROM
    EXPECT_EQ(bus->read8(0x1F400000), 0);
    bus->write8(0x1F000000, 9);
    EXPECT_EQ(bus->read8(0x1F000000), 1);

    bus->write8(0x1FAF0005, 0x42);
    bus->reset(); // like a power cut
    EXPECT_EQ(bus->read8(0x1FAF0005), 0x42);
    bus->write32(0x1F801060, 0x300);
    EXPECT_EQ(bus->read8(0x3FFFFC), 0);
}

TEST_F(Zn2BusTest, Controls) {
    EXPECT_EQ(bus->read8(0x1FA00000), 0xFF);
    EXPECT_EQ(bus->read8(0x1FA10200), 0x69);
    InputState input;
    input.players[0].press(PlayerButton::Left);
    input.players[0].press(PlayerButton::Button3);
    input.players[0].press(PlayerButton::Button6);
    input.players[0].press(PlayerButton::Coin);
    input.players[1].press(PlayerButton::Up);
    input.players[1].press(PlayerButton::Button4);
    input.players[1].press(PlayerButton::Start);
    input.test = true;
    bus->setInputs(input);
    EXPECT_EQ(bus->read8(0x1FA00000), 0xBB);
    EXPECT_EQ(bus->read8(0x1FA00100), 0xFE);
    EXPECT_EQ(bus->read8(0x1FA00200), 0xFE);
    EXPECT_EQ(bus->read8(0x1FA00300), 0xED);
    EXPECT_EQ(bus->read8(0x1FA10000), 0xBF); // kicks are in two places
    EXPECT_EQ(bus->read8(0x1FA10100), 0xEF);
    EXPECT_EQ(bus->read32(0x1FB40010), 0xFFFFFFFBU);
    EXPECT_EQ(bus->read32(0x1FB40020), 0xFFFFFFFEU);
}

TEST_F(Zn2BusTest, DevicesOfTheCpuChip) {
    bus->write16(0x1F801C00, 0x1234); // SPU, voice 0
    EXPECT_EQ(bus->read16(0x1F801C00), 0x1234);
    bus->write32(0x1F801C04, 0x56780FED);
    EXPECT_EQ(bus->read16(0x1F801C04), 0x0FED);
    EXPECT_EQ(bus->read16(0x1F801C06), 0x5678);

    bus->write16(0x1F801104, 0);
    bus->advance(100);
    EXPECT_EQ(bus->read16(0x1F801100), 100); // up to date, whatever the time it was used last

    bus->write32(0x1F801074, 0x08);
    EXPECT_EQ(bus->read16(0x1F801074), 0x08);

    // DMA from the main RAM to the video RAM.
    bus->write32(0x1000, 0xA0000000);
    bus->write32(0x1004, 0);
    bus->write32(0x1008, 0x00010002);
    bus->write32(0x100C, 0x7FFF1234);
    bus->write32(0x1F8010F0, 0x00000800);
    bus->write32(0x1F8010F4, 0x00840000);
    bus->write32(0x1F8010A0, 0x1000);
    bus->write32(0x1F8010A4, 0x00010004);
    bus->write32(0x1F8010A8, 0x01000201);
    EXPECT_EQ(bus->gpu().rasterizer().pixel(0, 0), 0x1234);
    EXPECT_EQ(bus->gpu().rasterizer().pixel(1, 0), 0x7FFF);
    EXPECT_EQ(bus->read32(0x1F801070), 0U);
    bus->advance(4);
    EXPECT_EQ(bus->read32(0x1F801070), 0x08U);
    EXPECT_TRUE(bus->interrupts().isActive());
    bus->write32(0x1F801070, 0);
    EXPECT_FALSE(bus->interrupts().isActive());
}

TEST(Zn2Sound, CommandsInterruptTheZ80) {
    Bytes program(0x100);
    const auto put = [&](std::size_t at, std::initializer_list<uint8_t> code) {
        std::ranges::copy(code, program.begin() + static_cast<std::ptrdiff_t>(at));
    };
    put(0x00, {0x31, 0x00, 0xFF, 0x18, 0xFE});                   // ld sp,$FF00; jr *
    put(0x66, {0xDB, 0x00, 0x32, 0x00, 0xF0, 0xED, 0x45});       // in a,(0); ld ($F000),a; retn
    const auto sound = std::make_unique<cps2::SoundBoard>(program);
    sound->setCpuReset(false);
    sound->run(100);
    EXPECT_EQ(sound->ram()[0], 0);
    sound->writeCommand(0x5A);
    sound->run(100);
    EXPECT_EQ(sound->ram()[0], 0x5A);
}

// --- Machine ---

// Assembler for the few instructions of the test program.
constexpr uint32_t kScratch = 9;
constexpr uint32_t kChip = 8; // register that holds $1F801000

struct Program {
    Bytes rom = Bytes(0x1000);
    uint32_t at = 0;

    void emit(uint32_t instruction) {
        setWord(rom, at, instruction);
        at += 4;
    }
    void immediate(uint32_t opcode, uint32_t target, uint32_t source, uint32_t value) {
        emit((opcode << 26) | (source << 21) | (target << 16) | (value & 0xFFFF));
    }
    void load(uint32_t number, uint32_t value) {
        immediate(0x0F, number, 0, value >> 16); // lui
        immediate(0x0D, number, number, value);  // ori
    }
    void storeWord(uint32_t number, uint32_t offset, uint32_t base) {
        immediate(0x2B, number, base, offset);
    }
    void set(uint32_t offset, uint32_t value) { // of a register of the CPU chip
        load(kScratch, value);
        storeWord(kScratch, offset, kChip);
    }
};

RomSet testProgram() {
    Program p;
    p.load(kChip, 0x1F801000);
    p.set(0x60, 0x300);
    for (const uint32_t word : {0x03000000U, 0x08000001U}) { // display on, 320 x 240
        p.set(0x814, word);
    }
    for (const uint32_t word : {0xE1000400U, 0xE3000000U, 0xE4000000U | (239 << 10) | 319,
                                0x600000FFU, 0x00000000U, (240U << 16) | 160}) {
        p.set(0x810, word); // left half in red
    }
    p.set(0x74, 1);                  // vertical blanking only
    p.load(kScratch, 0x00400401);    // interrupts on, vectors in ROM
    p.emit(0x40896000);              // mtc0 status
    p.load(12, 0x1FA00000);
    const uint32_t loop = p.at;
    p.immediate(0x24, 13, 12, 0);    // lbu, player 1
    p.emit(0);
    p.immediate(0x28, 13, 0, 0x100); // sb
    p.emit((2U << 26) | (((0x1FC00000 + loop) >> 2) & 0x03FFFFFF));
    p.emit(0);

    p.at = 0x180; // interrupt: count it
    p.immediate(0x23, 14, 0, 0x104); // lw
    p.emit(0);
    p.immediate(0x09, 14, 14, 1);    // addiu
    p.storeWord(14, 0x104, 0);
    p.storeWord(0, 0x70, kChip);     // acknowledge
    p.emit(0x400F7000);              // mfc0 epc
    p.emit(0);
    p.emit((15U << 21) | 0x08);      // jr
    p.emit(0x42000010);              // rfe
    RomSet roms;
    roms.bios = std::move(p.rom);
    return roms;
}

struct Zn2MachineTest : testing::Test {
    std::unique_ptr<Machine> machine =
        std::make_unique<Machine>(*findGame("sfex2"), testProgram());
};

TEST_F(Zn2MachineTest, RunsAProgram) {
    InputState input;
    input.players[0].press(PlayerButton::Right);
    for (int i = 0; i < 3; ++i) {
        machine->runFrame(input);
    }
    const VideoSpec spec = machine->videoSpec();
    EXPECT_EQ(machine->framebuffer().size(), std::size_t{spec.width} * spec.height);
    EXPECT_NEAR(spec.refreshHz, 59.82, 0.01);
    const auto row = machine->framebuffer().subspan(std::size_t{spec.width} * 100);
    EXPECT_EQ(row[0], packRgba8888(255, 0, 0));
    EXPECT_EQ(row[319], packRgba8888(255, 0, 0));
    EXPECT_EQ(row[320], packRgba8888(0, 0, 0));

    EXPECT_EQ(machine->bus().ram()[0x104], 3); // one interrupt per frame
    EXPECT_EQ(machine->bus().ram()[0x100], 0xF7);
}

TEST_F(Zn2MachineTest, SoundLastsAsLongAsThePicture) {
    std::size_t samples = 0;
    for (int i = 0; i < 60; ++i) {
        machine->runFrame({});
        samples += machine->audioSamples().size() / 2;
    }
    EXPECT_NEAR(static_cast<double>(samples), 60 * 44100 / machine->videoSpec().refreshHz, 4.0);
}

TEST_F(Zn2MachineTest, SameInputsGiveTheSameResult) {
    Machine other(*findGame("sfex2"), testProgram());
    for (int i = 0; i < 5; ++i) {
        other.runFrame({});
    }
    other.reset();
    for (int i = 0; i < 5; ++i) {
        machine->runFrame({});
        other.runFrame({});
    }
    EXPECT_EQ(machine->cpu().registers(), other.cpu().registers());
    EXPECT_TRUE(std::ranges::equal(machine->framebuffer(), other.framebuffer()));
    EXPECT_TRUE(std::ranges::equal(machine->bus().ram(), other.bus().ram()));
}

} // namespace
} // namespace emu::zn2
