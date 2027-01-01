#pragma once

#include "common/input_state.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace emu {

enum class Control : uint8_t {
    Up,
    Down,
    Left,
    Right,
    Button1,
    Button2,
    Button3,
    Button4,
    Button5,
    Button6,
    Start,
    Coin,
    Service,
    Test,
};

// Wiring of one control: the bit it pulls to 0 in an input port.
struct ControlBit {
    uint8_t port = 0;
    uint16_t mask = 0;
    uint8_t player = 0;
    Control control = Control::Up;
};

inline constexpr std::size_t kMaxInputPorts = 4;

// Values of the ports, active low. Bits without a control read 1.
std::array<uint16_t, kMaxInputPorts> readPorts(std::span<const ControlBit> wiring,
                                               const InputState& input);

} // namespace emu
