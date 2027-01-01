#pragma once

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace emu::frontend {

// Lock-free single-producer / single-consumer queue of interleaved stereo samples.
// Only whole L/R pairs are transferred, so the channels can never swap. Storage is
// allocated once, in the constructor.
class AudioRingBuffer {
public:
    static constexpr std::size_t kChannels = 2;

    // The capacity is rounded up to a power of two.
    explicit AudioRingBuffer(std::size_t minCapacityFrames)
        : samples_(std::bit_ceil(std::max<std::size_t>(minCapacityFrames, 1)) * kChannels),
          mask_(samples_.size() - 1) {}

    AudioRingBuffer(const AudioRingBuffer&) = delete;
    AudioRingBuffer& operator=(const AudioRingBuffer&) = delete;

    std::size_t capacityFrames() const { return samples_.size() / kChannels; }

    // Approximate while the other thread is active.
    std::size_t availableFrames() const {
        const std::size_t read = readPos_.load(std::memory_order_acquire);
        return (writePos_.load(std::memory_order_acquire) - read) / kChannels;
    }

    // Producer only. Returns the samples stored; the excess is dropped when full.
    std::size_t write(std::span<const int16_t> input) {
        const std::size_t write = writePos_.load(std::memory_order_relaxed);
        const std::size_t read = readPos_.load(std::memory_order_acquire);
        const std::size_t count =
            wholeFrames(std::min(input.size(), samples_.size() - (write - read)));
        const std::size_t start = write & mask_;
        const std::size_t first = std::min(count, samples_.size() - start);
        std::copy_n(input.data(), first, samples_.data() + start);
        std::copy_n(input.data() + first, count - first, samples_.data());
        writePos_.store(write + count, std::memory_order_release);
        return count;
    }

    // Consumer only. Returns the samples read; the rest of output is left untouched.
    std::size_t read(std::span<int16_t> output) {
        const std::size_t read = readPos_.load(std::memory_order_relaxed);
        const std::size_t write = writePos_.load(std::memory_order_acquire);
        const std::size_t count = wholeFrames(std::min(output.size(), write - read));
        const std::size_t start = read & mask_;
        const std::size_t first = std::min(count, samples_.size() - start);
        std::copy_n(samples_.data() + start, first, output.data());
        std::copy_n(samples_.data(), count - first, output.data() + first);
        readPos_.store(read + count, std::memory_order_release);
        return count;
    }

private:
    static constexpr std::size_t wholeFrames(std::size_t samples) {
        return samples - samples % kChannels;
    }

    std::vector<int16_t> samples_;
    std::size_t mask_;
    // Free-running counters, masked on access. On separate cache lines so the two
    // threads do not contend.
    alignas(64) std::atomic<std::size_t> writePos_{0};
    alignas(64) std::atomic<std::size_t> readPos_{0};
};

} // namespace emu::frontend
