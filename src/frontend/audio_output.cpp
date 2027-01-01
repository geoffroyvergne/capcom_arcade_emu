#include "frontend/audio_output.hpp"

#include <algorithm>
#include <array>
#include <cstddef>

namespace emu::frontend {
namespace {

constexpr Uint16 kDeviceBufferFrames = 512;
constexpr uint32_t kRingDurationMs = 100;   // upper bound on latency
constexpr uint32_t kTargetDurationMs = 45;  // cushion against frame-time jitter
constexpr double kMaxSpeedChange = 0.01;

std::size_t framesFor(uint32_t sampleRate, uint32_t milliseconds) {
    return std::size_t{sampleRate} * milliseconds / 1000;
}

} // namespace

AudioOutput::AudioOutput(uint32_t sampleRate) 
    : ring_(framesFor(sampleRate, kRingDurationMs)),
      targetFrames_(framesFor(sampleRate, kTargetDurationMs)) {
    constexpr std::array<int16_t, AudioRingBuffer::kChannels> kSilence{};
    for (std::size_t i = 0; i < targetFrames_; ++i) {
        ring_.write(kSilence);
    }

    SDL_AudioSpec desired{};
    desired.freq = static_cast<int>(sampleRate);
    desired.format = AUDIO_S16SYS;
    desired.channels = static_cast<Uint8>(AudioRingBuffer::kChannels);
    desired.samples = kDeviceBufferFrames;
    desired.callback = &AudioOutput::callback;
    desired.userdata = this;

    // No allowed changes: SDL converts if the device uses another format.
    device_ = SDL_OpenAudioDevice(nullptr, 0, &desired, nullptr, 0);
    if (device_ == 0) {
        throwSdlError("Cannot open audio device");
    }
    SDL_PauseAudioDevice(device_, 0);
}

AudioOutput::~AudioOutput() {
    SDL_CloseAudioDevice(device_); // waits for a running callback to return
}

double AudioOutput::speedFor(std::size_t waitingFrames, std::size_t targetFrames) {
    const double target = static_cast<double>(targetFrames);
    const double missing = (target - static_cast<double>(waitingFrames)) / target;
    return 1.0 + kMaxSpeedChange * std::clamp(missing, -1.0, 1.0);
}

void SDLCALL AudioOutput::callback(void* userdata, Uint8* stream, int length) {
    auto& self = *static_cast<AudioOutput*>(userdata);
    const std::span<int16_t> output(reinterpret_cast<int16_t*>(stream),
                                    static_cast<std::size_t>(length) / sizeof(int16_t));
    const std::size_t count = self.ring_.read(output);
    std::ranges::fill(output.subspan(count), int16_t{0});
    self.missingFrames_.fetch_add((output.size() - count) / AudioRingBuffer::kChannels,
                                  std::memory_order_relaxed);
}

} // namespace emu::frontend
