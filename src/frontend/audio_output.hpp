#pragma once

#include "frontend/audio_ring_buffer.hpp"
#include "frontend/sdl_support.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

namespace emu::frontend {

// Plays stereo 16-bit samples: queue() fills the ring buffer from the main thread
// and SDL's audio thread drains it, playing silence when it runs dry.
class AudioOutput {
public:
    explicit AudioOutput(uint32_t sampleRate);
    ~AudioOutput();

    AudioOutput(const AudioOutput&) = delete;
    AudioOutput& operator=(const AudioOutput&) = delete;

    void queue(std::span<const int16_t> samples) { ring_.write(samples); }

    // The speed at which the machine must run to keep the sound waiting in the buffer at its
    // target: the clocks of the machine, the computer and the sound device never agree exactly.
    double machineSpeed() const { return speedFor(ring_.availableFrames(), targetFrames_); }
    static double speedFor(std::size_t waitingFrames, std::size_t targetFrames);

    // Silence played because the samples came too late.
    uint64_t missingFrames() const { return missingFrames_.load(std::memory_order_relaxed); }

private:
    static void SDLCALL callback(void* userdata, Uint8* stream, int length);

    SdlSubsystem subsystem_{SDL_INIT_AUDIO};
    AudioRingBuffer ring_;
    std::size_t targetFrames_;
    std::atomic<uint64_t> missingFrames_{0};
    SDL_AudioDeviceID device_ = 0;
};

} // namespace emu::frontend
