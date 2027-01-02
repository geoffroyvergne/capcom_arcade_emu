#include "frontend/application.hpp"

#include "frontend/frame_pacer.hpp"
#include "frontend/slowdown_report.hpp"
#include "frontend/thread_priority.hpp"

#include <algorithm>
#include <exception>
#include <string>

namespace emu::frontend {
namespace {

constexpr uint64_t kStartupFrames = 60; // opening the gamepads delays the first frames

} // namespace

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
    using Clock = FramePacer::Clock;
    useRealTimePriority();
    FramePacer pacer(machine_.videoSpec().refreshHz, Clock::now());
    SlowdownReport report(pacer.period());
    uint64_t startupSilence = 0;
    StopReason reason = StopReason::FrameLimit;
    Clock::time_point start = Clock::now();
    for (uint64_t frame = 0; !frameLimit || frame < *frameLimit; ++frame) {
        if (const auto stop = processEvents()) {
            reason = *stop;
            break;
        }
        const InputState inputs = input_.poll();
        const Clock::time_point polled = Clock::now();
        machine_.runFrame(inputs);
        if (audio_) {
            pacer.setSpeed(audio_->machineSpeed()); // before the samples of this frame
            audio_->queue(machine_.audioSamples());
        }
        const Clock::time_point emulated = Clock::now();
        if (pacer.shouldDisplay()) {
            video_.present(machine_.framebuffer());
        } else {
            report.addSkippedPicture();
        }
        if (frame == 0) {
            video_.requestFocus();
        }
        const Clock::time_point presented = Clock::now();
        pacer.waitForNextFrame();
        const Clock::time_point end = Clock::now();
        report.add({polled - start, emulated - polled, presented - emulated, end - presented});
        start = end;
        if (frame == kStartupFrames && audio_) {
            startupSilence = audio_->missingMilliseconds();
        }
    }
    const uint64_t silence = audio_ ? audio_->missingMilliseconds() : 0;
    const std::string text = report.text(silence - std::min(silence, startupSilence));
    if (!text.empty()) {
        SDL_Log("%s Screen: %s. Sound output: %s.", text.c_str(),
                video_.screenDescription().c_str(), AudioOutput::deviceName().c_str());
    }
    return reason;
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
