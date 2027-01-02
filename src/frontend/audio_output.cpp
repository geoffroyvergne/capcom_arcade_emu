#include "frontend/audio_output.hpp"

#include <algorithm>
#include <array>
#include <cstddef>

namespace emu::frontend {
namespace {

constexpr Uint16 kDeviceBufferFrames = 512;
constexpr uint32_t kRingDurationMs = 150;   // upper bound on latency
constexpr uint32_t kTargetDurationMs = 45;  // cushion against frame-time jitter
constexpr uint32_t kTargetStepMs = 15;
constexpr uint32_t kMaxTargetMs = 120;
constexpr uint32_t kGapMemoryMs = 10'000;
constexpr double kMaxSpeedChange = 0.01;

std::size_t framesFor(uint32_t sampleRate, uint32_t milliseconds) {
    return std::size_t{sampleRate} * milliseconds / 1000;
}

} // namespace

AudioOutput::AudioOutput(uint32_t sampleRate) 
    : ring_(framesFor(sampleRate, kRingDurationMs)), sampleRate_(sampleRate),
      reserve_(framesFor(sampleRate, kTargetDurationMs), framesFor(sampleRate, kTargetStepMs),
               framesFor(sampleRate, kMaxTargetMs), framesFor(sampleRate, kGapMemoryMs)),
      targetFrames_(reserve_.target()) {
    constexpr std::array<int16_t, AudioRingBuffer::kChannels> kSilence{};
    for (std::size_t i = 0; i < reserve_.target(); ++i) {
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

std::string AudioOutput::deviceName() {
    char* name = nullptr;
    SDL_AudioSpec spec{};
    if (SDL_GetDefaultAudioInfo(&name, &spec, 0) != 0 || name == nullptr) {
        return "unknown";
    }
    const std::string result = std::string(name) + ", " + std::to_string(spec.freq) + " Hz";
    SDL_free(name);
    return result;
}

void AudioOutput::play(std::span<int16_t> output) {
    if (isRefilling_ && ring_.availableFrames() >= reserve_.target()) {
        isRefilling_ = false;
    }
    const std::size_t count = isRefilling_ ? 0 : ring_.read(output);
    reserve_.played(count / AudioRingBuffer::kChannels);
    if (count < output.size()) {
        if (!isRefilling_) {
            reserve_.gapStarted();
            targetFrames_.store(reserve_.target(), std::memory_order_relaxed);
        }
        std::ranges::fill(output.subspan(count), int16_t{0});
        isRefilling_ = true;
        missingFrames_.fetch_add((output.size() - count) / AudioRingBuffer::kChannels,
                                 std::memory_order_relaxed);
    }
}

void SDLCALL AudioOutput::callback(void* userdata, Uint8* stream, int length) {
    static_cast<AudioOutput*>(userdata)->play(
        {reinterpret_cast<int16_t*>(stream), static_cast<std::size_t>(length) / sizeof(int16_t)});
}

} // namespace emu::frontend
