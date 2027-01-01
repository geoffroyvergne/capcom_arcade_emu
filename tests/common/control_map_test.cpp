#include "common/control_map.hpp"

#include <gtest/gtest.h>

#include <array>

namespace emu {
namespace {

constexpr std::array kWiring{
    ControlBit{0, 0x0001, 0, Control::Up},      ControlBit{0, 0x0100, 1, Control::Up},
    ControlBit{1, 0x8000, 3, Control::Button6}, ControlBit{2, 0x0010, 0, Control::Coin},
    ControlBit{2, 0x0004, 0, Control::Service}, ControlBit{3, 0x0002, 0, Control::Test},
    ControlBit{3, 0x0001, 9, Control::Start}, // no such player
};

TEST(ControlMap, IdlePortsReadOnes) {
    EXPECT_EQ(readPorts(kWiring, {}), (std::array<uint16_t, 4>{0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF}));
}

TEST(ControlMap, EachControlPullsItsBit) {
    InputState input;
    input.players[1].press(PlayerButton::Up);
    input.players[3].press(PlayerButton::Button6);
    input.players[0].press(PlayerButton::Coin);
    input.players[0].press(PlayerButton::Down); // not wired
    EXPECT_EQ(readPorts(kWiring, input),
              (std::array<uint16_t, 4>{0xFEFF, 0x7FFF, 0xFFEF, 0xFFFF}));
    input = {};
    input.service = true;
    EXPECT_EQ(readPorts(kWiring, input),
              (std::array<uint16_t, 4>{0xFFFF, 0xFFFF, 0xFFFB, 0xFFFF}));
    input = {};
    input.test = true;
    EXPECT_EQ(readPorts(kWiring, input),
              (std::array<uint16_t, 4>{0xFFFF, 0xFFFF, 0xFFFF, 0xFFFD}));
}

} // namespace
} // namespace emu
