#include "frontend/menu_screen.hpp"

#include "frontend/frame_pacer.hpp"

namespace emu::frontend {
namespace {

MenuInput readInput(const InputManager& devices) {
    const InputState state = devices.poll();
    const auto isHeld = [&state](PlayerButton button) {
        return state.players[0].isPressed(button) || state.players[1].isPressed(button);
    };
    const Uint8* keys = SDL_GetKeyboardState(nullptr);
    return {.up = isHeld(PlayerButton::Up),
            .down = isHeld(PlayerButton::Down),
            .previousGroup = isHeld(PlayerButton::Left),
            .nextGroup = isHeld(PlayerButton::Right),
            .confirm = isHeld(PlayerButton::Start) || isHeld(PlayerButton::Button1) ||
                       isHeld(PlayerButton::Button4) || keys[SDL_SCANCODE_RETURN] != 0 ||
                       keys[SDL_SCANCODE_KP_ENTER] != 0 || keys[SDL_SCANCODE_SPACE] != 0};
}

} // namespace

std::optional<std::size_t> runMenu(Menu& menu, VideoOutput& video, InputManager& input,
                                   std::optional<uint64_t> frameLimit) {
    const VideoSpec spec = Menu::videoSpec();
    video.setSource("Capcom Arcade Emulator", spec);
    menu.ignoreHeldInput();
    FramePacer pacer(spec.refreshHz, FramePacer::Clock::now());
    for (uint64_t frame = 0; !frameLimit || frame < *frameLimit; ++frame) {
        SDL_Event event;
        while (SDL_PollEvent(&event) != 0) {
            if (event.type == SDL_QUIT) {
                return std::nullopt;
            }
            if (event.type == SDL_KEYDOWN && event.key.repeat == 0) {
                if (event.key.keysym.scancode == SDL_SCANCODE_ESCAPE) {
                    return std::nullopt;
                }
                if (event.key.keysym.scancode == SDL_SCANCODE_F11) {
                    video.toggleFullscreen();
                }
            }
            input.handleEvent(event);
        }
        if (menu.update(readInput(input))) {
            return menu.selected();
        }
        video.present(menu.draw());
        if (frame == 0) {
            video.requestFocus();
        }
        pacer.waitForNextFrame();
    }
    return std::nullopt;
}

} // namespace emu::frontend
