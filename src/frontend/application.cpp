#include "frontend/application.hpp"

#include "frontend/frame_pacer.hpp"

#include <exception>
#include <string>

namespace emu::frontend {

Application::Application(IMachine& machine, VideoOutput& video, InputManager& input)
    : machine_(machine), video_(video), input_(input) {
    video_.setSource(std::string(machine.name()), machine.videoSpec());
    try {
        audio_.emplace(machine.audioSampleRate());
    } catch (const std::exception& error) {
        SDL_Log("Continuing without sound. %s", error.what());
    }
}

StopReason Application::run(std::optional<uint64_t> frameLimit) {
    FramePacer pacer(machine_.videoSpec().refreshHz, FramePacer::Clock::now());
    for (uint64_t frame = 0; !frameLimit || frame < *frameLimit; ++frame) {
        if (const auto reason = processEvents()) {
            return *reason;
        }
        machine_.runFrame(input_.poll());
        if (audio_) {
            pacer.setSpeed(audio_->machineSpeed()); // before the samples of this frame
            audio_->queue(machine_.audioSamples());
        }
        video_.present(machine_.framebuffer());
        if (frame == 0) {
            video_.requestFocus();
        }
        pacer.waitForNextFrame();
    }
    return StopReason::FrameLimit;
}

std::optional<StopReason> Application::processEvents() {
    SDL_Event event;
    while (SDL_PollEvent(&event) != 0) {
        if (event.type == SDL_QUIT) {
            return StopReason::WindowClosed;
        }
        if (event.type == SDL_KEYDOWN && event.key.repeat == 0) {
            switch (event.key.keysym.scancode) {
            case SDL_SCANCODE_ESCAPE:
                return StopReason::Escape;
            case SDL_SCANCODE_F3:
                machine_.reset();
                break;
            case SDL_SCANCODE_F11:
                video_.toggleFullscreen();
                break;
            default:
                break;
            }
        }
        input_.handleEvent(event);
    }
    return std::nullopt;
}

} // namespace emu::frontend
