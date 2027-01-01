#include "machines/test_pattern/test_pattern_machine.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>

namespace emu {
namespace {

TEST(TestPatternMachine, BuffersMatchDeclaredSpec) {
    const auto machine = std::make_unique<TestPatternMachine>();
    machine->runFrame({});
    const VideoSpec spec = machine->videoSpec();
    EXPECT_EQ(machine->framebuffer().size(), std::size_t{spec.width} * spec.height);
    EXPECT_EQ(machine->audioSamples().size(), 1600U); // 48000 / 60 stereo frames
}

TEST(TestPatternMachine, IsDeterministicAfterReset) {
    InputState input;
    input.players[0].press(PlayerButton::Right);
    input.players[0].press(PlayerButton::Button1);

    const auto used = std::make_unique<TestPatternMachine>();
    for (int i = 0; i < 50; ++i) {
        used->runFrame(input);
    }
    used->reset();
    const auto fresh = std::make_unique<TestPatternMachine>();
    for (int i = 0; i < 10; ++i) {
        used->runFrame(input);
        fresh->runFrame(input);
    }
    EXPECT_TRUE(std::ranges::equal(used->framebuffer(), fresh->framebuffer()));
    EXPECT_TRUE(std::ranges::equal(used->audioSamples(), fresh->audioSamples()));
}

TEST(TestPatternMachine, CursorStaysOnScreen) {
    for (const auto& [horizontal, vertical] :
         {std::pair{PlayerButton::Left, PlayerButton::Up},
          std::pair{PlayerButton::Right, PlayerButton::Down}}) {
        const auto machine = std::make_unique<TestPatternMachine>();
        InputState input;
        input.players[0].press(horizontal);
        input.players[0].press(vertical);
        for (int i = 0; i < 300; ++i) {
            machine->runFrame(input);
        }
        const bool topLeft = horizontal == PlayerButton::Left;
        const auto corner = topLeft ? machine->framebuffer().front() : machine->framebuffer().back();
        EXPECT_EQ(corner, packRgba8888(255, 255, 255));
    }
}

TEST(TestPatternMachine, ButtonPlaysTone) {
    const auto machine = std::make_unique<TestPatternMachine>();
    const auto isSilent = [&machine] {
        return std::ranges::all_of(machine->audioSamples(), [](int16_t s) { return s == 0; });
    };
    machine->runFrame({});
    EXPECT_TRUE(isSilent());
    InputState input;
    input.players[0].press(PlayerButton::Button6);
    machine->runFrame(input);
    EXPECT_FALSE(isSilent());
}

} // namespace
} // namespace emu
