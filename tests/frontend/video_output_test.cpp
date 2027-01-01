#include "frontend/video_output.hpp"

#include <gtest/gtest.h>

#include <stdexcept>
#include <vector>

namespace emu::frontend {
namespace {

TEST(VideoOutput, RejectsFramebufferOfWrongSize) {
    VideoOutput video("test", {4, 3, 60.0});
    const std::vector<uint32_t> pixels(12);
    EXPECT_NO_THROW(video.present(pixels));
    EXPECT_THROW(video.present(std::span(pixels).first(11)), std::invalid_argument);
}

TEST(VideoOutput, ShowsVerticalScreens) {
    VideoOutput video("test", {4, 3, 60.0, 270});
    EXPECT_NO_THROW(video.present(std::vector<uint32_t>(12)));
}

// RGBA8888 must mean 0xRRGGBBAA to SDL too, not R, G, B, A byte order.
TEST(VideoOutput, PixelPackingMatchesSdlFormat) {
    SDL_PixelFormat* format = SDL_AllocFormat(SDL_PIXELFORMAT_RGBA8888);
    ASSERT_NE(format, nullptr);
    EXPECT_EQ(packRgba8888(0x11, 0x22, 0x33, 0x44), SDL_MapRGBA(format, 0x11, 0x22, 0x33, 0x44));
    SDL_FreeFormat(format);
}

} // namespace
} // namespace emu::frontend
