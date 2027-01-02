#include "frontend/input_manager.hpp"

#include <cstddef>

namespace emu::frontend {
namespace {

struct KeyBinding {
    SDL_Scancode key;
    std::size_t player;
    PlayerButton button;
};

// Avoids Ctrl and Alt: macOS uses Ctrl + arrows to switch desktops.
constexpr KeyBinding kKeyBindings[] = {
    {SDL_SCANCODE_UP, 0, PlayerButton::Up},
    {SDL_SCANCODE_DOWN, 0, PlayerButton::Down},
    {SDL_SCANCODE_LEFT, 0, PlayerButton::Left},
    {SDL_SCANCODE_RIGHT, 0, PlayerButton::Right},
    {SDL_SCANCODE_A, 0, PlayerButton::Button1},
    {SDL_SCANCODE_S, 0, PlayerButton::Button2},
    {SDL_SCANCODE_D, 0, PlayerButton::Button3},
    {SDL_SCANCODE_Z, 0, PlayerButton::Button4},
    {SDL_SCANCODE_X, 0, PlayerButton::Button5},
    {SDL_SCANCODE_C, 0, PlayerButton::Button6},
    {SDL_SCANCODE_1, 0, PlayerButton::Start},
    {SDL_SCANCODE_5, 0, PlayerButton::Coin},

    {SDL_SCANCODE_I, 1, PlayerButton::Up},
    {SDL_SCANCODE_K, 1, PlayerButton::Down},
    {SDL_SCANCODE_J, 1, PlayerButton::Left},
    {SDL_SCANCODE_L, 1, PlayerButton::Right},
    {SDL_SCANCODE_KP_4, 1, PlayerButton::Button1},
    {SDL_SCANCODE_KP_5, 1, PlayerButton::Button2},
    {SDL_SCANCODE_KP_6, 1, PlayerButton::Button3},
    {SDL_SCANCODE_KP_1, 1, PlayerButton::Button4},
    {SDL_SCANCODE_KP_2, 1, PlayerButton::Button5},
    {SDL_SCANCODE_KP_3, 1, PlayerButton::Button6},
    {SDL_SCANCODE_2, 1, PlayerButton::Start},
    {SDL_SCANCODE_6, 1, PlayerButton::Coin},
};
constexpr SDL_Scancode kServiceKey = SDL_SCANCODE_9;
constexpr SDL_Scancode kTestKey = SDL_SCANCODE_F2;

struct PadBinding {
    SDL_GameControllerButton source;
    PlayerButton button;
};

// By the label of the buttons. Most games shoot with button 1 (Y) and jump with button 2 (B).
// In fighting games, punches are Y, B, R1 and kicks are X, A, R2.
constexpr PadBinding kPadBindings[] = {
    {SDL_CONTROLLER_BUTTON_DPAD_UP, PlayerButton::Up},
    {SDL_CONTROLLER_BUTTON_DPAD_DOWN, PlayerButton::Down},
    {SDL_CONTROLLER_BUTTON_DPAD_LEFT, PlayerButton::Left},
    {SDL_CONTROLLER_BUTTON_DPAD_RIGHT, PlayerButton::Right},
    {SDL_CONTROLLER_BUTTON_Y, PlayerButton::Button1},
    {SDL_CONTROLLER_BUTTON_B, PlayerButton::Button2},
    {SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, PlayerButton::Button3},
    {SDL_CONTROLLER_BUTTON_X, PlayerButton::Button4},
    {SDL_CONTROLLER_BUTTON_A, PlayerButton::Button5},
    {SDL_CONTROLLER_BUTTON_START, PlayerButton::Start},
    {SDL_CONTROLLER_BUTTON_BACK, PlayerButton::Coin},
};
constexpr Sint16 kAxisThreshold = 16000; // about half of full travel

void applyGamepad(SDL_GameController* pad, PlayerInput& player) {
    for (const PadBinding& binding : kPadBindings) {
        if (SDL_GameControllerGetButton(pad, binding.source) != 0) {
            player.press(binding.button);
        }
    }
    const Sint16 x = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX);
    const Sint16 y = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY);
    if (x < -kAxisThreshold) {
        player.press(PlayerButton::Left);
    } else if (x > kAxisThreshold) {
        player.press(PlayerButton::Right);
    }
    if (y < -kAxisThreshold) {
        player.press(PlayerButton::Up);
    } else if (y > kAxisThreshold) {
        player.press(PlayerButton::Down);
    }
    if (SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > kAxisThreshold) {
        player.press(PlayerButton::Button6);
    }
}

// By default SDL ignores gamepads while the window does not have the keyboard.
Uint32 prepareGamepads() {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    return SDL_INIT_GAMECONTROLLER;
}

SDL_JoystickID instanceId(SDL_GameController* pad) {
    return SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad));
}

} // namespace

void applyKeyboard(std::span<const uint8_t> keys, InputState& state) {
    const auto isDown = [keys](SDL_Scancode key) {
        const auto index = static_cast<std::size_t>(key);
        return index < keys.size() && keys[index] != 0;
    };
    for (const KeyBinding& binding : kKeyBindings) {
        if (isDown(binding.key)) {
            state.players[binding.player].press(binding.button);
        }
    }
    state.service = state.service || isDown(kServiceKey);
    state.test = state.test || isDown(kTestKey);
}

InputManager::InputManager() : subsystem_(prepareGamepads()) {}

void InputManager::handleEvent(const SDL_Event& event) {
    // SDL also sends ADDED for gamepads already present at startup.
    if (event.type == SDL_CONTROLLERDEVICEADDED) {
        connect(event.cdevice.which); // device index
    } else if (event.type == SDL_CONTROLLERDEVICEREMOVED) {
        disconnect(event.cdevice.which); // instance id
    }
}

InputState InputManager::poll() const {
    InputState state;
    int keyCount = 0;
    const Uint8* keys = SDL_GetKeyboardState(&keyCount);
    applyKeyboard({keys, static_cast<std::size_t>(keyCount)}, state);
    for (std::size_t i = 0; i < gamepads_.size(); ++i) {
        if (gamepads_[i]) {
            applyGamepad(gamepads_[i].get(), state.players[i]);
        }
    }
    return state;
}

void InputManager::connect(int deviceIndex) {
    const SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(deviceIndex);
    SdlPtr<SDL_GameController>* freeSlot = nullptr;
    for (auto& slot : gamepads_) {
        if (slot && instanceId(slot.get()) == id) {
            return; // already open
        }
        if (!slot && freeSlot == nullptr) {
            freeSlot = &slot;
        }
    }
    if (freeSlot == nullptr) {
        return;
    }
    freeSlot->reset(SDL_GameControllerOpen(deviceIndex));
    if (!*freeSlot) {
        SDL_Log("Cannot open gamepad: %s", SDL_GetError());
    }
}

void InputManager::disconnect(SDL_JoystickID id) {
    for (auto& slot : gamepads_) {
        if (slot && instanceId(slot.get()) == id) {
            slot.reset();
        }
    }
}

} // namespace emu::frontend
