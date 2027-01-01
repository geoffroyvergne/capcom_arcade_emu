#include "frontend/audio_ring_buffer.hpp"

#include <gtest/gtest.h>

#include <array>
#include <thread>

namespace emu::frontend {
namespace {

TEST(AudioRingBuffer, RoundsCapacityUpToPowerOfTwo) {
    EXPECT_EQ(AudioRingBuffer(5).capacityFrames(), 8U);
    EXPECT_EQ(AudioRingBuffer(8).capacityFrames(), 8U);
}

TEST(AudioRingBuffer, PreservesOrderAcrossWrapAround) {
    AudioRingBuffer ring(4);
    int16_t next = 0;
    for (int round = 0; round < 10; ++round) {
        std::array<int16_t, 6> input{};
        for (int16_t& sample : input) {
            sample = next++;
        }
        std::array<int16_t, 6> output{};
        ASSERT_EQ(ring.write(input), input.size());
        ASSERT_EQ(ring.read(output), output.size());
        ASSERT_EQ(input, output);
    }
}

TEST(AudioRingBuffer, DropsExcessWhenFull) {
    AudioRingBuffer ring(2);
    const std::array<int16_t, 6> input{1, 2, 3, 4, 5, 6};
    EXPECT_EQ(ring.write(input), 4U);
    EXPECT_EQ(ring.write(input), 0U);
    EXPECT_EQ(ring.availableFrames(), 2U);
}

TEST(AudioRingBuffer, UnderrunLeavesRestOfOutputUntouched) {
    AudioRingBuffer ring(4);
    ring.write(std::array<int16_t, 2>{1, 2});
    std::array<int16_t, 4> output{9, 9, 9, 9};
    EXPECT_EQ(ring.read(output), 2U);
    EXPECT_EQ(output, (std::array<int16_t, 4>{1, 2, 9, 9}));
}

TEST(AudioRingBuffer, TransfersOnlyWholeStereoFrames) {
    AudioRingBuffer ring(4);
    EXPECT_EQ(ring.write(std::array<int16_t, 3>{1, 2, 3}), 2U);
    std::array<int16_t, 1> output{};
    EXPECT_EQ(ring.read(output), 0U);
}

TEST(AudioRingBuffer, TransfersIntactBetweenThreads) {
    constexpr uint32_t kFrames = 200000;
    AudioRingBuffer ring(64);
    std::thread producer([&ring] {
        for (uint32_t i = 0; i < kFrames;) {
            const auto value = static_cast<int16_t>(i & 0x7FFF);
            const std::array<int16_t, 2> frame{value, static_cast<int16_t>(-value)};
            if (ring.write(frame) == frame.size()) {
                ++i;
            } else {
                std::this_thread::yield();
            }
        }
    });

    uint32_t mismatches = 0;
    for (uint32_t i = 0; i < kFrames;) {
        std::array<int16_t, 2> frame{};
        if (ring.read(frame) != frame.size()) {
            std::this_thread::yield();
            continue;
        }
        const auto expected = static_cast<int16_t>(i & 0x7FFF);
        if (frame[0] != expected || frame[1] != -expected) {
            ++mismatches;
        }
        ++i;
    }
    producer.join();
    EXPECT_EQ(mismatches, 0U);
}

} // namespace
} // namespace emu::frontend
