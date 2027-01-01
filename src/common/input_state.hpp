#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace emu {

inline constexpr std::size_t kMaxPlayers = 4;

// Active-high bit masks. Machines translate them to their own (usually
// active-low) port layout.
enum class PlayerButton : uint16_t {
    Up = 1U << 0,
    Down = 1U << 1,
    Left = 1U << 2,
    Right = 1U << 3,
    Button1 = 1U << 4, // light punch on six-button games
    Button2 = 1U << 5, // medium punch
    Button3 = 1U << 6, // heavy punch
    Button4 = 1U << 7, // light kick
    Button5 = 1U << 8, // medium kick
    Button6 = 1U << 9, // heavy kick
    Start = 1U << 10,
    Coin = 1U << 11,
};

struct PlayerInput {
    uint16_t buttons = 0;

    constexpr void press(PlayerButton button) {
        buttons = static_cast<uint16_t>(buttons | static_cast<uint16_t>(button));
    }
    constexpr bool isPressed(PlayerButton button) const {
        return (buttons & static_cast<uint16_t>(button)) != 0;
    }
    bool operator==(const PlayerInput&) const = default;
};

// Snapshot of every control, sampled once per frame.
struct InputState {
    std::array<PlayerInput, kMaxPlayers> players{};
    bool service = false;
    bool test = false;

    bool operator==(const InputState&) const = default;
};

} // namespace emu
