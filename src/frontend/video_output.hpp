#pragma once

#include "common/imachine.hpp"
#include "frontend/sdl_support.hpp"

#include <cstdint>
#include <span>
#include <string>

namespace emu::frontend {

// Window showing an RGBA8888 framebuffer, scaled to fit with a 4:3 aspect ratio
// (the shape of the arcade monitor, whatever the pixel resolution), or 3:4 for games made
// for a vertical monitor.
class VideoOutput {
public:
    VideoOutput(const std::string& title, const VideoSpec& spec);

    // Changes what the window shows. It keeps its size and its place.
    void setSource(const std::string& title, const VideoSpec& spec);

    // pixels must hold exactly width * height packed 0xRRGGBBAA values.
    void present(std::span<const uint32_t> pixels);
    // Size and refresh rate of the screen that shows the window.
    std::string screenDescription() const;

    void toggleFullscreen();

    // Asks for the keyboard, if another window has it. macOS often leaves it to the terminal
    // that started the program. Call once the window is shown.
    void requestFocus();

private:
    void createRenderer(bool prefersOpenGl);
    SDL_Rect destination() const;

    SdlSubsystem subsystem_{SDL_INIT_VIDEO};
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    uint32_t rotation_ = 0;
    bool prefersOpenGl_ = false;
    SdlPtr<SDL_Window> window_;
    SdlPtr<SDL_Renderer> renderer_;
    SdlPtr<SDL_Texture> texture_;
};

} // namespace emu::frontend
