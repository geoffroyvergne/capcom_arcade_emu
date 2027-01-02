#include "frontend/video_output.hpp"

#include <algorithm>
#include <cstddef>
#include <stdexcept>

namespace emu::frontend {
namespace {

constexpr int kAspectWidth = 4;
constexpr int kAspectHeight = 3;
constexpr int kInitialWidth = 960;
constexpr int kInitialHeight = kInitialWidth * kAspectHeight / kAspectWidth;

} // namespace

VideoOutput::VideoOutput(const std::string& title, const VideoSpec& spec) {
    window_.reset(SDL_CreateWindow(title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                   kInitialWidth, kInitialHeight,
                                   SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI));
    if (!window_) {
        throwSdlError("Cannot create window");
    }
    createRenderer(spec.prefersOpenGl);
    setSource(title, spec);
}

// No vsync: FramePacer sets the speed, since the display may run at 120 Hz while the board
// runs at 59.63 Hz.
void VideoOutput::createRenderer(bool prefersOpenGl) {
    texture_.reset(); // belongs to the renderer
    renderer_.reset();
    prefersOpenGl_ = prefersOpenGl;
    if (prefersOpenGl) {
        SDL_SetHint(SDL_HINT_RENDER_DRIVER, "opengl");
        renderer_.reset(SDL_CreateRenderer(window_.get(), -1, 0));
        SDL_ResetHint(SDL_HINT_RENDER_DRIVER);
    }
    if (!renderer_) {
        renderer_.reset(SDL_CreateRenderer(window_.get(), -1, 0));
    }
    if (!renderer_) {
        throwSdlError("Cannot create renderer");
    }
}

void VideoOutput::setSource(const std::string& title, const VideoSpec& spec) {
    SDL_SetWindowTitle(window_.get(), title.c_str());
    width_ = spec.width;
    height_ = spec.height;
    rotation_ = spec.rotation;
    if (spec.prefersOpenGl != prefersOpenGl_) {
        createRenderer(spec.prefersOpenGl);
    }
    texture_.reset(SDL_CreateTexture(renderer_.get(), SDL_PIXELFORMAT_RGBA8888,
                                     SDL_TEXTUREACCESS_STREAMING, static_cast<int>(width_),
                                     static_cast<int>(height_)));
    if (!texture_) {
        throwSdlError("Cannot create framebuffer texture");
    }
    // The framebuffer is the whole picture; ignore its alpha channel.
    SDL_SetTextureBlendMode(texture_.get(), SDL_BLENDMODE_NONE);
}

void VideoOutput::present(std::span<const uint32_t> pixels) {
    if (pixels.size() != std::size_t{width_} * height_) {
        throw std::invalid_argument("Framebuffer size does not match the video spec");
    }
    const int pitch = static_cast<int>(width_ * sizeof(uint32_t));
    if (SDL_UpdateTexture(texture_.get(), nullptr, pixels.data(), pitch) != 0) {
        throwSdlError("Cannot upload framebuffer");
    }

    const SDL_Rect target = destination();
    SDL_SetRenderDrawColor(renderer_.get(), 0, 0, 0, SDL_ALPHA_OPAQUE);
    SDL_RenderClear(renderer_.get());
    if (SDL_RenderCopyEx(renderer_.get(), texture_.get(), nullptr, &target, rotation_, nullptr,
                         SDL_FLIP_NONE) != 0) {
        throwSdlError("Cannot draw framebuffer");
    }
    SDL_RenderPresent(renderer_.get());
}

std::string VideoOutput::screenDescription() const {
    SDL_DisplayMode mode{};
    if (SDL_GetCurrentDisplayMode(SDL_GetWindowDisplayIndex(window_.get()), &mode) != 0) {
        return "unknown";
    }
    return std::to_string(mode.w) + "x" + std::to_string(mode.h) + " at " +
           std::to_string(mode.refresh_rate) + " Hz";
}

void VideoOutput::toggleFullscreen() {
    const bool fullscreen =
        (SDL_GetWindowFlags(window_.get()) & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0;
    if (SDL_SetWindowFullscreen(window_.get(), fullscreen ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP) !=
        0) {
        SDL_Log("Cannot toggle fullscreen: %s", SDL_GetError());
    }
}

void VideoOutput::requestFocus() {
    if (SDL_GetKeyboardFocus() != window_.get()) {
        SDL_RaiseWindow(window_.get());
    }
}

SDL_Rect VideoOutput::destination() const {
    int outputWidth = 0;
    int outputHeight = 0;
    if (SDL_GetRendererOutputSize(renderer_.get(), &outputWidth, &outputHeight) != 0) {
        throwSdlError("Cannot query renderer size");
    }
    // SDL turns the rectangle around its center, so it is given before the rotation.
    const bool isVertical = rotation_ % 180 != 0;
    const int availableWidth = isVertical ? outputHeight : outputWidth;
    const int availableHeight = isVertical ? outputWidth : outputHeight;
    SDL_Rect rect{};
    rect.w = std::min(availableWidth, availableHeight * kAspectWidth / kAspectHeight);
    rect.h = std::min(availableHeight, availableWidth * kAspectHeight / kAspectWidth);
    rect.x = (outputWidth - rect.w) / 2;
    rect.y = (outputHeight - rect.h) / 2;
    return rect;
}

} // namespace emu::frontend
