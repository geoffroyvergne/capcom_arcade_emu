#include "common/trace.hpp"
#include "machines/cps1/cps1_bus.hpp"
#include "machines/cps1/cps1_game.hpp"
#include "machines/cps1/cps1_machine.hpp"
#include "machines/cps1/cps1_tracer.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <initializer_list>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace emu::cps1 {
namespace {

const Game& gameNamed(std::string_view name) {
    const Game* game = findGame(name);
    if (game == nullptr) {
        throw std::runtime_error("missing game");
    }
    return *game;
}

std::unique_ptr<Bus> makeBus(const Game& game, std::vector<uint8_t> program = {}) {
    auto bus = std::make_unique<Bus>(game, std::move(program));
    bus->reset();
    return bus;
}

// --- Game list ---

TEST(Cps1Game, EveryGameIsFullyDescribed) {
    EXPECT_EQ(games().size(), 178U);
    for (const Game& game : games()) {
        EXPECT_LE(game.program.size, 0x400000U) << game.name;
        EXPECT_NE(game.cpsB.layerControl, CpsBLayout::kNone) << game.name;
        EXPECT_NE(game.cpsB.paletteControl, CpsBLayout::kNone) << game.name;
        EXPECT_EQ(game.soundKey != 0, game.board == Board::QSound) << game.name;
        EXPECT_FALSE(game.controls.empty()) << game.name;
        for (const ControlBit& bit : game.controls) {
            EXPECT_LT(bit.port, kMaxInputPorts) << game.name;
        }
    }
    EXPECT_EQ(findGame("unknown"), nullptr);
}

// --- Memory map ---

TEST(Cps1Bus, ProgramRomIsBigEndianAndReadOnly) {
    const auto bus = makeBus(gameNamed("ffight"), {0x12, 0x34, 0x56, 0x78});
    EXPECT_EQ(bus->read8(1), 0x34);
    EXPECT_EQ(bus->read16(0), 0x1234);
    EXPECT_EQ(bus->read32(0), 0x12345678U);
    bus->write16(0, 0xFFFF);
    EXPECT_EQ(bus->read16(0), 0x1234);
    EXPECT_EQ(bus->read16(4), 0xFFFF); // past the end of the ROM
}

TEST(Cps1Bus, RamAreasCoverTheirWholeRange) {
    const auto bus = makeBus(gameNamed("ffight"));
    for (const uint32_t address : {0x900000U, 0x92FFFEU, 0xFF0000U, 0xFFFFFEU}) {
        bus->write16(address, 0xA55A);
        EXPECT_EQ(bus->read16(address), 0xA55A) << std::hex << address;
        EXPECT_EQ(bus->read8(address), 0xA5);
        bus->write8(address + 1, 0x11);
        EXPECT_EQ(bus->read16(address), 0xA511);
        EXPECT_EQ(bus->peek16(address), 0xA511);
    }
    EXPECT_EQ(bus->video().gfxRam().back(), 0x11);
    EXPECT_EQ(bus->workRam().back(), 0x11);
    for (const uint32_t address : {0x8FFFFEU, 0x930000U, 0xFEFFFEU}) {
        bus->write16(address, 0);
        EXPECT_EQ(bus->read16(address), 0xFFFF) << std::hex << address;
        EXPECT_FALSE(bus->peek16(address).has_value());
    }
}

TEST(Cps1Bus, CpsARegistersMergeBytesAndAreWriteOnly) {
    const auto bus = makeBus(gameNamed("ffight"));
    bus->write16(0x80010A, 0x9000);
    EXPECT_EQ(bus->video().cpsA(CpsA::PaletteBase), 0x9000);
    bus->write8(0x80010B, 0x40);
    EXPECT_EQ(bus->video().cpsA(CpsA::PaletteBase), 0x9040);
    bus->write8(0x80010A, 0x91);
    EXPECT_EQ(bus->video().cpsA(CpsA::PaletteBase), 0x9140);
    EXPECT_EQ(bus->read16(0x80010A), 0xFFFF);
}

TEST(Cps1Bus, CpsBIdDependsOnGame) {
    const auto ffight = makeBus(gameNamed("ffight"));
    EXPECT_EQ(ffight->read16(0x800160), 0x0004);
    EXPECT_EQ(ffight->read16(0x800172), 0xFFFF);
    const auto sf2 = makeBus(gameNamed("sf2"));
    EXPECT_EQ(sf2->read16(0x800172), 0x0401);
    EXPECT_EQ(sf2->read8(0x800173), 0x01);
}

TEST(Cps1Bus, CpsBMultiplierGives32BitProduct) {
    Game game = gameNamed("ffight");
    game.cpsB.factor1 = 0x00;
    game.cpsB.factor2 = 0x02;
    game.cpsB.productLow = 0x04;
    game.cpsB.productHigh = 0x06;
    const auto bus = makeBus(game);
    bus->write16(0x800140, 0xFFFF);
    bus->write16(0x800142, 0xFFFF);
    EXPECT_EQ(bus->read16(0x800144), 0x0001);
    EXPECT_EQ(bus->read16(0x800146), 0xFFFE);
}

TEST(Cps1Bus, SoundLatchesAndCoinControl) {
    const auto bus = makeBus(gameNamed("ffight"));
    bus->write8(0x800181, 0x55);
    EXPECT_EQ(bus->soundCommand(), 0x55);
    bus->write8(0x800180, 0x66); // either byte reaches the command latch
    EXPECT_EQ(bus->soundCommand(), 0x66);
    bus->write16(0x800188, 0x1234);
    EXPECT_EQ(bus->soundFade(), 0x34);
    bus->write16(0x800030, 0x0C00);
    EXPECT_EQ(bus->coinControl(), 0x0C);
}

TEST(Cps1Bus, ResetClearsState) {
    const auto bus = makeBus(gameNamed("ffight"));
    bus->write16(0xFF0000, 1);
    bus->write16(0x900000, 1);
    bus->write16(0x80010A, 1);
    bus->write16(0x800180, 1);
    bus->reset();
    EXPECT_EQ(bus->read16(0xFF0000), 0);
    EXPECT_EQ(bus->read16(0x900000), 0);
    EXPECT_EQ(bus->video().cpsA(CpsA::PaletteBase), 0);
    EXPECT_EQ(bus->soundCommand(), 0);
}

// --- Inputs ---

struct InputCase {
    PlayerButton button;
    uint32_t address; // for player 1, on SF2
    uint16_t mask;
    uint32_t player2Shift;
};

TEST(Cps1Bus, EveryButtonClearsItsOwnBit) {
    const auto bus = makeBus(gameNamed("sf2"));
    const InputCase cases[] = {
        {PlayerButton::Right, 0x800000, 0x0001, 8},   {PlayerButton::Left, 0x800000, 0x0002, 8},
        {PlayerButton::Down, 0x800000, 0x0004, 8},    {PlayerButton::Up, 0x800000, 0x0008, 8},
        {PlayerButton::Button1, 0x800000, 0x0010, 8}, {PlayerButton::Button2, 0x800000, 0x0020, 8},
        {PlayerButton::Button3, 0x800000, 0x0040, 8}, {PlayerButton::Button4, 0x800176, 0x0001, 4},
        {PlayerButton::Button5, 0x800176, 0x0002, 4}, {PlayerButton::Button6, 0x800176, 0x0004, 4},
        {PlayerButton::Coin, 0x800018, 0x0100, 1},    {PlayerButton::Start, 0x800018, 0x1000, 1},
    };
    const uint32_t ports[] = {0x800000, 0x800018, 0x800176};
    bus->setInputs({});
    const uint16_t idle[] = {bus->read16(ports[0]), bus->read16(ports[1]), bus->read16(ports[2])};
    EXPECT_EQ(idle[0], 0xFFFF);
    EXPECT_EQ(idle[1], 0xFFFF);
    EXPECT_EQ(idle[2] & 0xFF, 0xFF);

    for (const InputCase& test : cases) {
        for (std::size_t player = 0; player < 2; ++player) {
            InputState input;
            input.players[player].press(test.button);
            bus->setInputs(input);
            for (std::size_t i = 0; i < 3; ++i) {
                const uint32_t expected =
                    ports[i] == test.address
                        ? idle[i] & ~(uint32_t{test.mask} << (player * test.player2Shift))
                        : idle[i];
                EXPECT_EQ(bus->read16(ports[i]), expected)
                    << "button " << static_cast<int>(test.button) << " player " << player + 1;
            }
        }
    }
}

TEST(Cps1Bus, SystemPortAndDipSwitches) {
    const auto bus = makeBus(gameNamed("ffight"));
    InputState input;
    input.service = true;
    input.test = true;
    bus->setInputs(input);
    EXPECT_EQ(bus->read8(0x800018), 0xBB);
    EXPECT_EQ(bus->read8(0x80001A), 0xFF);
    EXPECT_EQ(bus->read8(0x80001C), 0xF4);
    EXPECT_EQ(bus->read16(0x80001E), 0x9FFF);
}

TEST(Cps1Bus, ThirdPlayerIsOnTheExtraPort) {
    const Game& game = gameNamed("captcomm");
    const auto bus = makeBus(game);
    InputState input;
    input.players[2].press(PlayerButton::Right);
    bus->setInputs(input);
    EXPECT_EQ(bus->read16(0x800000), 0xFFFF);
    EXPECT_EQ(bus->read16(game.cpsBAddress + game.extraPorts[0]) & 0xFF, 0xFE);
}

TEST(Cps1Bus, DialsCountFromTheLastReset) {
    const auto bus = makeBus(gameNamed("forgottn"));
    const auto dial = [&](uint32_t address) {
        return (bus->read16(address + 2) & 0xFFU) << 8 | (bus->read16(address) & 0xFFU);
    };
    InputState input;
    input.players[0].press(PlayerButton::Button3);
    input.players[1].press(PlayerButton::Button2);
    for (int frame = 0; frame < 20; ++frame) {
        bus->setInputs(input);
    }
    EXPECT_EQ(dial(0x800052), 400U);
    EXPECT_EQ(dial(0x80005A), 0x1000U - 400U);
    bus->write16(0x800040, 0);
    EXPECT_EQ(dial(0x800052), 0U);
    EXPECT_EQ(dial(0x80005A), 0x1000U - 400U);
    bus->write16(0x800048, 0);
    EXPECT_EQ(dial(0x80005A), 0U);
    EXPECT_EQ(makeBus(gameNamed("sf2"))->read16(0x800052), 0xFFFF); // no dial
}

TEST(Cps1Bus, ModifiedBoards) {
    Game game = gameNamed("sf2");
    game.mirrorsSystemPort = true;
    game.cpsBAddress = 0x8001C0;
    const auto bus = makeBus(game);
    InputState input;
    input.players[0].press(PlayerButton::Coin);
    bus->setInputs(input);
    EXPECT_EQ(bus->read16(0x800018), 0xFEFE);
    EXPECT_EQ(bus->read16(0x8001C0U + game.cpsB.id), game.cpsB.idValue);
    EXPECT_EQ(bus->read16(0x800140U + game.cpsB.id), 0xFFFF);
}

// --- Machine ---

// Boot program using the same steps as a real game: clear RAM, check the CPS-B chip, set
// up video and sound, then count vertical blanks.
class Cps1MachineTest : public ::testing::Test {
protected:
    static constexpr uint32_t kMainLoop = 0x438;
    static constexpr uint32_t kInterruptHandler = 0x600;

    Cps1MachineTest() {
        put(0x000, {0x00FF, 0xF000, 0x0000, 0x0400}); // initial SP and PC
        put(0x010, {0x0000, 0x0700});                 // illegal instruction
        put(0x068, {0x0000, kInterruptHandler});      // autovector 2
        put(0x400, {
                       0x46FC, 0x2700,                 // move   #$2700,sr
                       0x41F9, 0x00FF, 0x0000,         // lea    $ff0000,a0
                       0x303C, 0x00FF,                 // move.w #$ff,d0
                       0x4298,                         // clr.l  (a0)+
                       0x51C8, 0xFFFC,                 // dbra   d0,$40e
                       0x0C79, 0x0004, 0x0080, 0x0160, // cmpi.w #4,$800160
                       0x6618,                         // bne.s  $436
                       0x33FC, 0x9000, 0x0080, 0x010A, // move.w #$9000,$80010a
                       0x13FC, 0x0055, 0x0080, 0x0181, // move.b #$55,$800181
                       0x46FC, 0x2000,                 // move   #$2000,sr
                       0x6004,                         // bra.s  $438
                       0x4E71,                         // nop
                       0x4AFC,                         // illegal
                       0x60FE,                         // bra.s  $438
                   });
        put(kInterruptHandler, {
                                   0x5279, 0x00FF, 0x0020,                 // addq.w #1,$ff0020
                                   0x33F9, 0x0080, 0x0000, 0x00FF, 0x0022, // input to $ff0022
                                   0x4E73,                                 // rte
                               });
        put(0x700, {0x60FE}); // bra.s *
    }

    void put(uint32_t address, std::initializer_list<uint32_t> words) {
        for (const uint32_t word : words) {
            rom[address++] = static_cast<uint8_t>(word >> 8);
            rom[address++] = static_cast<uint8_t>(word);
        }
    }

    std::vector<uint8_t> rom = std::vector<uint8_t>(0x1000);
};

TEST_F(Cps1MachineTest, BootsAndServicesVerticalBlank) {
    const auto machine = std::make_unique<Machine>(gameNamed("ffight"), RomSet{rom});
    InputState input;
    input.players[0].press(PlayerButton::Button1);
    for (int i = 0; i < 10; ++i) {
        machine->runFrame(input);
    }
    EXPECT_FALSE(machine->cpu().isHalted());
    EXPECT_EQ(machine->cpu().programCounter(), kMainLoop);
    EXPECT_EQ(machine->bus().video().cpsA(CpsA::PaletteBase), 0x9000);
    EXPECT_EQ(machine->bus().soundCommand(), 0x55);
    EXPECT_EQ(machine->bus().peek16(0xFF0020), 10); // exactly one interrupt per frame
    EXPECT_EQ(machine->bus().peek16(0xFF0022), 0xFFEF);
}

TEST_F(Cps1MachineTest, WrongCpsBChipFailsBootCheck) {
    const auto machine = std::make_unique<Machine>(gameNamed("sf2"), RomSet{rom});
    machine->runFrame({});
    EXPECT_EQ(machine->cpu().programCounter(), 0x700U);
}

TEST_F(Cps1MachineTest, TimingMatchesHardware) {
    const auto machine = std::make_unique<Machine>(gameNamed("ffight"), RomSet{rom});
    EXPECT_NEAR(machine->videoSpec().refreshHz, 59.637, 0.001);
    std::size_t samples = 0;
    for (int i = 0; i < 1000; ++i) {
        machine->runFrame({});
        samples += machine->audioSamples().size() / 2;
    }
    // 1000 frames of 512 x 262 pixels at 8 MHz, at 44.1 kHz.
    EXPECT_NEAR(static_cast<double>(samples), 739468.8, 1.0);
}

TEST_F(Cps1MachineTest, ResetRestartsDeterministically) {
    const auto used = std::make_unique<Machine>(gameNamed("ffight"), RomSet{rom});
    InputState input;
    input.players[1].press(PlayerButton::Up);
    for (int i = 0; i < 7; ++i) {
        used->runFrame(input);
    }
    used->reset();
    const auto fresh = std::make_unique<Machine>(gameNamed("ffight"), RomSet{rom});
    for (int i = 0; i < 3; ++i) {
        used->runFrame({});
        fresh->runFrame({});
    }
    EXPECT_EQ(used->cpu().registers().pc, fresh->cpu().registers().pc);
    EXPECT_EQ(used->cpu().registers().sr, fresh->cpu().registers().sr);
    EXPECT_TRUE(std::ranges::equal(used->bus().workRam(), fresh->bus().workRam()));
}

// --- Tracer ---

std::size_t count(const std::string& text, const std::string& pattern) {
    std::size_t result = 0;
    for (std::size_t at = text.find(pattern); at != std::string::npos;
         at = text.find(pattern, at + 1)) {
        ++result;
    }
    return result;
}

TEST_F(Cps1MachineTest, TraceShowsBootSequenceOnce) {
    if (!kTraceEnabled) {
        GTEST_SKIP() << "tracing is compiled out";
    }
    const auto machine = std::make_unique<Machine>(gameNamed("ffight"), RomSet{rom});
    std::ostringstream output;
    Tracer tracer(output, Tracer::Mode::NewCode, machine->bus());
    machine->setTracer(&tracer);
    for (int i = 0; i < 5; ++i) {
        machine->runFrame({});
    }
    const std::string text = output.str();
    EXPECT_EQ(count(text, "clr.l   (a0)+"), 1U) << text; // loops collapse
    EXPECT_EQ(count(text, "bra.s   $000438"), 2U) << text; // two different instructions
    EXPECT_NE(text.find("a0=00ff0000"), std::string::npos) << text;
    EXPECT_NE(text.find("> read  800160 CPS-B ID = 0004"), std::string::npos) << text;
    EXPECT_NE(text.find("> write 80010a CPS-A palette base = 9000"), std::string::npos) << text;
    EXPECT_NE(text.find("> write 800181 sound command = 55"), std::string::npos) << text;
    EXPECT_EQ(count(text, "exception 26 (interrupt)"), 1U) << text;
    EXPECT_EQ(count(text, "rte"), 1U) << text;
}

TEST_F(Cps1MachineTest, FullTraceShowsEveryIteration) {
    if (!kTraceEnabled) {
        GTEST_SKIP() << "tracing is compiled out";
    }
    const auto machine = std::make_unique<Machine>(gameNamed("ffight"), RomSet{rom});
    std::ostringstream output;
    Tracer tracer(output, Tracer::Mode::All, machine->bus());
    machine->setTracer(&tracer);
    machine->runFrame({});
    machine->setTracer(nullptr);
    const std::string text = output.str();
    EXPECT_EQ(count(text, "clr.l   (a0)+"), 256U);
    machine->runFrame({});
    EXPECT_EQ(output.str().size(), text.size());
}

TEST_F(Cps1MachineTest, TracingDoesNotChangeExecution) {
    const auto plain = std::make_unique<Machine>(gameNamed("ffight"), RomSet{rom});
    const auto traced = std::make_unique<Machine>(gameNamed("ffight"), RomSet{rom});
    std::ostringstream output;
    Tracer tracer(output, Tracer::Mode::All, traced->bus());
    traced->setTracer(&tracer);
    for (int i = 0; i < 3; ++i) {
        plain->runFrame({});
        traced->runFrame({});
    }
    EXPECT_EQ(plain->cpu().registers(), traced->cpu().registers());
    EXPECT_TRUE(std::ranges::equal(plain->bus().workRam(), traced->bus().workRam()));
}

} // namespace
} // namespace emu::cps1
