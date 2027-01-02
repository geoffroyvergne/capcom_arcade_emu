#include "frontend/input_manager.hpp"

#include "frontend/sdl_support.hpp"

#include <gtest/gtest.h>

#include <array>
#include <utility>

namespace emu::frontend {
namespace {

using Keys = std::array<uint8_t, SDL_NUM_SCANCODES>;

TEST(Keyboard, NoKeysGivesNeutralState) {
    InputState state;
    applyKeyboard(Keys{}, state);
    EXPECT_EQ(state, InputState{});
}

TEST(Keyboard, MapsKeysToTheRightPlayer) {
    Keys keys{};
    keys[SDL_SCANCODE_LEFT] = 1;
    keys[SDL_SCANCODE_A] = 1;
    keys[SDL_SCANCODE_2] = 1;
    keys[SDL_SCANCODE_F2] = 1;

    InputState expected;
    expected.players[0].press(PlayerButton::Left);
    expected.players[0].press(PlayerButton::Button1);
    expected.players[1].press(PlayerButton::Start);
    expected.test = true;

    InputState state;
    applyKeyboard(keys, state);
    EXPECT_EQ(state, expected);
}

// Otherwise the gamepad is dead when the terminal keeps the keyboard.
TEST(InputManager, GamepadWorksWithoutTheKeyboard) {
    const SdlSubsystem subsystem(SDL_INIT_VIDEO);
    const SdlPtr<SDL_Window> window(SDL_CreateWindow("test", 0, 0, 4, 3, SDL_WINDOW_HIDDEN));
    ASSERT_NE(window, nullptr) << SDL_GetError();
    InputManager input;
    const int device = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,
                                                 SDL_CONTROLLER_AXIS_MAX,
                                                 SDL_CONTROLLER_BUTTON_MAX, 0);
    ASSERT_GE(device, 0) << SDL_GetError();
    const SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(device);
    const auto pump = [&input] {
        SDL_Event event;
        while (SDL_PollEvent(&event) != 0) {
            input.handleEvent(event);
        }
    };
    pump();
    ASSERT_EQ(SDL_GetKeyboardFocus(), nullptr);
    SDL_JoystickSetVirtualButton(SDL_JoystickFromInstanceID(id), SDL_CONTROLLER_BUTTON_BACK, 1);
    pump();
    EXPECT_TRUE(input.poll().players[0].isPressed(PlayerButton::Coin));
    SDL_JoystickDetachVirtual(device);
}

TEST(InputManager, MapsGamepadButtons) {
    InputManager input;
    const auto pump = [&input] {
        SDL_Event event;
        while (SDL_PollEvent(&event) != 0) {
            input.handleEvent(event);
        }
    };
    const int device = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,
                                                 SDL_CONTROLLER_AXIS_MAX,
                                                 SDL_CONTROLLER_BUTTON_MAX, 0);
    ASSERT_GE(device, 0) << SDL_GetError();
    const SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(device);
    pump();
    SDL_Joystick* joystick = SDL_JoystickFromInstanceID(id);
    ASSERT_NE(joystick, nullptr);

    constexpr std::array<std::pair<SDL_GameControllerButton, PlayerButton>, 5> kExpected{{
        {SDL_CONTROLLER_BUTTON_Y, PlayerButton::Button1}, // shoot
        {SDL_CONTROLLER_BUTTON_B, PlayerButton::Button2}, // jump
        {SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, PlayerButton::Button3},
        {SDL_CONTROLLER_BUTTON_X, PlayerButton::Button4},
        {SDL_CONTROLLER_BUTTON_A, PlayerButton::Button5},
    }};
    for (const auto& [source, button] : kExpected) {
        SDL_JoystickSetVirtualButton(joystick, source, 1);
        pump();
        InputState expected;
        expected.players[0].press(button);
        EXPECT_EQ(input.poll(), expected) << "gamepad button " << source;
        SDL_JoystickSetVirtualButton(joystick, source, 0);
    }
    SDL_JoystickDetachVirtual(device);
}

// Drives a virtual SDL gamepad through connect, poll and disconnect.
TEST(InputManager, ReadsHotPluggedGamepad) {
    InputManager input;
    const auto pump = [&input] {
        SDL_Event event;
        while (SDL_PollEvent(&event) != 0) {
            input.handleEvent(event);
        }
    };

    const int device = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,
                                                 SDL_CONTROLLER_AXIS_MAX,
                                                 SDL_CONTROLLER_BUTTON_MAX, 0);
    ASSERT_GE(device, 0) << SDL_GetError();
    const SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(device);
    pump();

    SDL_Joystick* joystick = SDL_JoystickFromInstanceID(id);
    ASSERT_NE(joystick, nullptr) << "InputManager did not open the gamepad";
    // Real gamepads on the host may occupy earlier slots.
    const int slotCount = static_cast<int>(kMaxPlayers);
    SDL_JoystickSetVirtualButton(joystick, SDL_CONTROLLER_BUTTON_Y, 1);
    SDL_JoystickSetVirtualAxis(joystick, SDL_CONTROLLER_AXIS_LEFTX, -32768);
    pump();

    const InputState pressed = input.poll();
    int matches = 0;
    for (int i = 0; i < slotCount; ++i) {
        const PlayerInput& player = pressed.players[static_cast<std::size_t>(i)];
        if (player.isPressed(PlayerButton::Button1) && player.isPressed(PlayerButton::Left)) {
            ++matches;
        }
    }
    EXPECT_EQ(matches, 1);

    int index = -1;
    for (int i = 0; i < SDL_NumJoysticks(); ++i) {
        if (SDL_JoystickGetDeviceInstanceID(i) == id) {
            index = i;
        }
    }
    ASSERT_EQ(SDL_JoystickDetachVirtual(index), 0) << SDL_GetError();
    pump();
    EXPECT_EQ(SDL_JoystickFromInstanceID(id), nullptr);
}

} // namespace
} // namespace emu::frontend
