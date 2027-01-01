#include "common/control_map.hpp"

namespace emu {
namespace {

bool isPressed(const ControlBit& bit, const InputState& input) {
    switch (bit.control) {
    case Control::Service: return input.service;
    case Control::Test: return input.test;
    default: break;
    }
    constexpr std::array kButtons{
        PlayerButton::Up,      PlayerButton::Down,    PlayerButton::Left,    PlayerButton::Right,
        PlayerButton::Button1, PlayerButton::Button2, PlayerButton::Button3, PlayerButton::Button4,
        PlayerButton::Button5, PlayerButton::Button6, PlayerButton::Start,   PlayerButton::Coin,
    };
    return bit.player < input.players.size() &&
           input.players[bit.player].isPressed(kButtons[static_cast<std::size_t>(bit.control)]);
}

} // namespace

std::array<uint16_t, kMaxInputPorts> readPorts(std::span<const ControlBit> wiring,
                                               const InputState& input) {
    std::array<uint16_t, kMaxInputPorts> ports{};
    ports.fill(0xFFFF);
    for (const ControlBit& bit : wiring) {
        if (isPressed(bit, input)) {
            ports[bit.port] = static_cast<uint16_t>(ports[bit.port] & ~bit.mask);
        }
    }
    return ports;
}

} // namespace emu
