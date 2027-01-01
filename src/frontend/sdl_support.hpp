#pragma once

#include <SDL.h>

#include <memory>
#include <stdexcept>
#include <string>

namespace emu::frontend {

[[noreturn]] inline void throwSdlError(const std::string& what) {
    throw std::runtime_error(what + ": " + SDL_GetError());
}

struct SdlDeleter {
    void operator()(SDL_Window* p) const { SDL_DestroyWindow(p); }
    void operator()(SDL_Renderer* p) const { SDL_DestroyRenderer(p); }
    void operator()(SDL_Texture* p) const { SDL_DestroyTexture(p); }
    void operator()(SDL_GameController* p) const { SDL_GameControllerClose(p); }
};

template <typename T>
using SdlPtr = std::unique_ptr<T, SdlDeleter>;

// Holds one reference on an SDL subsystem for its lifetime.
class SdlSubsystem {
public:
    explicit SdlSubsystem(Uint32 flags) : flags_(flags) {
        if (SDL_InitSubSystem(flags) != 0) {
            throwSdlError("SDL initialization failed");
        }
    }
    ~SdlSubsystem() { SDL_QuitSubSystem(flags_); }

    SdlSubsystem(const SdlSubsystem&) = delete;
    SdlSubsystem& operator=(const SdlSubsystem&) = delete;

private:
    Uint32 flags_;
};

} // namespace emu::frontend
