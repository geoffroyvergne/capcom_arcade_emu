#pragma once

#include "frontend/audio_ring_buffer.hpp"
#include "frontend/sdl_support.hpp"
#include "frontend/sound_reserve.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace emu::frontend {

// Plays stereo 16-bit samples: queue() fills the ring buffer from the main thread
// and SDL's audio thread drains it. When it runs dry, silence is played until it is filled up
// to its target again: one gap, and not a crackle for as long as the buffer is nearly empty.
class AudioOutput {
public:
    explicit AudioOutput(uint32_t sampleRate);
    ~AudioOutput();

    AudioOutput(const AudioOutput&) = delete;
    AudioOutput& operator=(const AudioOutput&) = delete;

    void queue(std::span<const int16_t> samples) { ring_.write(samples); }

    // The speed at which the machine must run to keep the sound waiting in the buffer at its
    // target: the clocks of the machine, the computer and the sound device never agree exactly.
    double machineSpeed() const { return speedFor(ring_.availableFrames(), targetFrames()); }
    std::size_t targetFrames() const { return targetFrames_.load(std::memory_order_relaxed); }
    static double speedFor(std::size_t waitingFrames, std::size_t targetFrames);

    // The current default output of the system.
    static std::string deviceName();

    // Silence played because the samples came too late.
    uint64_t missingFrames() const { return missingFrames_.load(std::memory_order_relaxed); }
    uint64_t missingMilliseconds() const { return missingFrames() * 1000 / sampleRate_; }

private:
    void play(std::span<int16_t> output);
    static void SDLCALL callback(void* userdata, Uint8* stream, int length);

    SdlSubsystem subsystem_{SDL_INIT_AUDIO};
    AudioRingBuffer ring_;
    uint32_t sampleRate_;
    SoundReserve reserve_;                  // only for the audio thread
    std::atomic<std::size_t> targetFrames_; // copy for the main thread
    std::atomic<uint64_t> missingFrames_{0};
    bool isRefilling_ = false; // only for the audio thread
    SDL_AudioDeviceID device_ = 0;
};

} // namespace emu::frontend
