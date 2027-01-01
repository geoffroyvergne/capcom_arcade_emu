#pragma once

#include "common/input_state.hpp"
#include "frontend/sdl_support.hpp"

#include <array>
#include <cstdint>
#include <span>

namespace emu::frontend {

// Applies the default key bindings to a snapshot indexed by SDL_Scancode.
// Scancodes are physical positions, so the layout is the same on AZERTY keyboards.
void applyKeyboard(std::span<const uint8_t> keys, InputState& state);

// Merges the keyboard with up to kMaxPlayers hot-pluggable gamepads. A gamepad
// takes the first free player slot; player 1 and 2 can use the keyboard as well.
class InputManager {
public:
    InputManager();

    // Handles gamepad connection events; ignores all others.
    void handleEvent(const SDL_Event& event);

    // Samples every device. Call after the SDL event queue has been drained.
    InputState poll() const;

private:
    void connect(int deviceIndex);
    void disconnect(SDL_JoystickID id);

    SdlSubsystem subsystem_;
    std::array<SdlPtr<SDL_GameController>, kMaxPlayers> gamepads_{};
};

} // namespace emu::frontend
