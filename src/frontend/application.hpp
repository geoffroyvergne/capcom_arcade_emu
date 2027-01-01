#pragma once

#include "common/imachine.hpp"
#include "frontend/audio_output.hpp"
#include "frontend/input_manager.hpp"
#include "frontend/video_output.hpp"

#include <cstdint>
#include <optional>

namespace emu::frontend {

enum class StopReason : uint8_t { Escape, WindowClosed, FrameLimit };

// Connects a machine to the SDL video, audio and input devices.
class Application {
public:
    // The arguments must outlive the application. Missing audio is not fatal.
    Application(IMachine& machine, VideoOutput& video, InputManager& input);

    // Runs until the user quits or, if frameLimit is set, for that many frames.
    StopReason run(std::optional<uint64_t> frameLimit = std::nullopt);

private:
    // Returns a value when the user asked to quit.
    std::optional<StopReason> processEvents();

    IMachine& machine_;
    VideoOutput& video_;
    InputManager& input_;
    std::optional<AudioOutput> audio_;
};

} // namespace emu::frontend
