#include "machines/zn2/zn2_rasterizer.hpp"

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace emu::zn2 {
namespace {

constexpr uint16_t kMaskBit = 0x8000;
constexpr int32_t kMaxWidth = 1024; // of a triangle or a line; larger ones are not drawn
constexpr int32_t kMaxHeight = 512;
constexpr uint32_t kFractionBits = 24;

int32_t signExtend11(int32_t value) {
    return static_cast<int32_t>(static_cast<uint32_t>(value) << 21) >> 21;
}

constexpr std::array<std::array<int8_t, 4>, 4> kDither{{
    {-4, 0, -3, 1},
    {2, -2, 3, -1},
    {-3, 1, -4, 0},
    {3, -1, 2, -2},
}};

int32_t ditherAt(bool isDithered, int32_t x, int32_t y) {
    return isDithered ? kDither[static_cast<std::size_t>(y & 3)][static_cast<std::size_t>(x & 3)]
                      : 0;
}

uint16_t pack(int32_t r, int32_t g, int32_t b) {
    return static_cast<uint16_t>(r | (g << 5) | (b << 10));
}

// From 8 bits per component, or 9 after a multiplication, to 5.
int32_t reduce(int32_t value, int32_t dither) { return std::clamp(value + dither, 0, 255) >> 3; }

uint16_t reduceColor(int32_t r, int32_t g, int32_t b, int32_t dither) {
    return pack(reduce(r, dither), reduce(g, dither), reduce(b, dither));
}

// A color of $80 leaves the texel unchanged.
uint16_t modulate(uint16_t texel, int32_t r, int32_t g, int32_t b, int32_t dither) {
    const auto scale = [&](uint32_t shift, int32_t factor) {
        return reduce((((texel >> shift) & 0x1F) * factor) >> 4, dither);
    };
    return static_cast<uint16_t>(pack(scale(0, r), scale(5, g), scale(10, b)) |
                                 (texel & kMaskBit));
}

uint16_t mix(uint16_t back, uint16_t front, Rasterizer::Blend blend) {
    const auto component = [&](uint32_t shift) {
        const int32_t b = (back >> shift) & 0x1F;
        const int32_t f = (front >> shift) & 0x1F;
        switch (blend) {
        case Rasterizer::Blend::Average: return (b + f) / 2;
        case Rasterizer::Blend::Add: return std::min(b + f, 31);
        case Rasterizer::Blend::Subtract: return std::max(b - f, 0);
        case Rasterizer::Blend::AddQuarter: break;
        }
        return std::min(b + f / 4, 31);
    };
    return static_cast<uint16_t>(pack(component(0), component(5), component(10)) |
                                 (front & kMaskBit));
}

// Edges of a triangle: X with 32 fraction bits.
int64_t edgeStart(int32_t x) {
    return (int64_t{x} * (int64_t{1} << 32)) + (int64_t{1} << 32) - (int64_t{1} << 11);
}

// Rounded away from zero.
int64_t slope(int64_t delta, int64_t count) {
    int64_t wide = delta * (int64_t{1} << 32);
    if (wide < 0) {
        wide -= count - 1;
    } else if (wide > 0) {
        wide += count - 1;
    }
    return wide / count;
}

int32_t toPixel(int64_t position) { return static_cast<int32_t>(position >> 32); }

} // namespace

Rasterizer::Rasterizer() : memory_(std::size_t{kWidth} * kHeight) {}

void Rasterizer::reset() {
    std::ranges::fill(memory_, uint16_t{0});
    env_ = {};
    palette_.fill(0);
    paletteSize_ = 0;
}

void Rasterizer::Gradient::add(const Gradient& step, int32_t count) {
    const auto n = static_cast<uint32_t>(count);
    r += step.r * n;
    g += step.g * n;
    b += step.b * n;
    u += step.u * n;
    v += step.v * n;
}

// How much each value changes from one pixel to the next. False if the points are in line.
bool Rasterizer::findSlopes(const std::array<Vertex, 3>& vertices, Slopes& slopes) {
    const auto& [a, b, c] = vertices;
    const auto cross = [](int32_t p1, int32_t q1, int32_t p2, int32_t q2) {
        return int64_t{p1} * q2 - int64_t{p2} * q1;
    };
    const int64_t area = cross(b.x - a.x, b.y - a.y, c.x - b.x, c.y - b.y);
    if (area == 0) {
        return false;
    }
    const auto set = [&](uint32_t Gradient::*field, int32_t va, int32_t vb, int32_t vc) {
        // 12 fraction bits are computed, and the 12 others are 0.
        const auto toFixed = [&](int64_t value) {
            return static_cast<uint32_t>(value * 4096 / area) << 12;
        };
        slopes.perX.*field = toFixed(cross(vb - va, b.y - a.y, vc - vb, c.y - b.y));
        slopes.perY.*field = toFixed(cross(b.x - a.x, vb - va, c.x - b.x, vc - vb));
    };
    set(&Gradient::r, a.color.r, b.color.r, c.color.r);
    set(&Gradient::g, a.color.g, b.color.g, c.color.g);
    set(&Gradient::b, a.color.b, b.color.b, c.color.b);
    set(&Gradient::u, a.u, b.u, c.u);
    set(&Gradient::v, a.v, b.v, c.v);
    return true;
}

void Rasterizer::drawTriangle(const std::array<Vertex, 3>& vertices, const Style& style) {
    // The leftmost point is the origin of the gradients. Edges are followed away from its
    // height, which changes how they are rounded.
    std::size_t origin = 0;
    if (vertices[1].x <= vertices[0].x) {
        origin = vertices[2].x <= vertices[1].x ? 2 : 1;
    } else if (vertices[2].x < vertices[0].x) {
        origin = 2;
    }
    const Vertex& core = vertices[origin];

    std::array<std::size_t, 3> order{0, 1, 2};
    const auto sortPair = [&](std::size_t i, std::size_t j) {
        if (vertices[order[j]].y < vertices[order[i]].y) {
            std::swap(order[i], order[j]);
        }
    };
    sortPair(1, 2);
    sortPair(0, 1);
    sortPair(1, 2);
    const std::array<Vertex, 3> sorted{vertices[order[0]], vertices[order[1]],
                                       vertices[order[2]]};
    const auto& [top, middle, bottom] = sorted;

    if (top.y == bottom.y || bottom.y - top.y >= kMaxHeight ||
        std::abs(bottom.x - top.x) >= kMaxWidth || std::abs(bottom.x - middle.x) >= kMaxWidth ||
        std::abs(middle.x - top.x) >= kMaxWidth) {
        return;
    }
    Slopes slopes;
    if (!findSlopes(sorted, slopes)) {
        return;
    }
    if (style.isTextured) {
        loadPalette(style.palette);
    }

    constexpr uint32_t kHalf = 1U << (kFractionBits - 1);
    const auto toFixed = [](uint8_t value) { return (uint32_t{value} << kFractionBits) + kHalf; };
    Gradient start{toFixed(core.color.r), toFixed(core.color.g), toFixed(core.color.b),
                   toFixed(core.u), toFixed(core.v)};
    start.add(slopes.perX, -core.x);
    start.add(slopes.perY, -core.y);

    // One long edge from top to bottom faces the two short ones.
    const int64_t longStep = slope(bottom.x - top.x, bottom.y - top.y);
    const int64_t upperStep =
        middle.y == top.y ? 0 : slope(middle.x - top.x, middle.y - top.y);
    const int64_t lowerStep =
        bottom.y == middle.y ? 0 : slope(bottom.x - middle.x, bottom.y - middle.y);
    const bool isLongLeft = middle.y == top.y ? middle.x > top.x : upperStep > longStep;
    const auto longEdgeAt = [&](int32_t y) { return edgeStart(top.x) + (y - top.y) * longStep; };

    const bool isShaded = style.isShaded && !(style.isTextured && style.isRaw);
    const bool isDithered =
        env_.isDithered && (isShaded || (style.isTextured && !style.isRaw));
    const auto draw = [&](int32_t line, int64_t longX, int64_t shortX) {
        const int32_t y = signExtend11(line);
        if (y < env_.top || y > env_.bottom || isSkipped(y)) {
            return;
        }
        const int32_t left = toPixel(isLongLeft ? longX : shortX);
        const int32_t right = toPixel(isLongLeft ? shortX : longX);
        if (style.isTextured) {
            isShaded ? drawSpan<true, true>(y, left, right, start, slopes, style, isDithered)
                     : drawSpan<true, false>(y, left, right, start, slopes, style, isDithered);
        } else {
            isShaded ? drawSpan<false, true>(y, left, right, start, slopes, style, isDithered)
                     : drawSpan<false, false>(y, left, right, start, slopes, style, isDithered);
        }
    };
    const auto goDown = [&](const Vertex& from, int32_t end, int64_t step) {
        int64_t longX = longEdgeAt(from.y);
        int64_t shortX = edgeStart(from.x);
        for (int32_t y = from.y; y < end; ++y) {
            draw(y, longX, shortX);
            longX += longStep;
            shortX += step;
        }
    };
    const auto goUp = [&](const Vertex& from, int32_t end, int64_t step) {
        int64_t longX = longEdgeAt(from.y);
        int64_t shortX = edgeStart(from.x);
        for (int32_t y = from.y; y > end;) {
            --y;
            longX -= longStep;
            shortX -= step;
            draw(y, longX, shortX);
        }
    };
    const std::size_t rank = static_cast<std::size_t>(std::ranges::find(order, origin) -
                                                      order.begin());
    if (rank == 0) {
        goDown(top, middle.y, upperStep);
        goDown(middle, bottom.y, lowerStep);
    } else if (rank == 1) {
        goDown(middle, bottom.y, lowerStep);
        goUp(middle, top.y, upperStep);
    } else {
        goUp(bottom, middle.y, lowerStep);
        goUp(middle, top.y, upperStep);
    }
}

// `end` is excluded.
template <bool IsTextured, bool IsShaded>
void Rasterizer::drawSpan(int32_t y, int32_t start, int32_t end, Gradient value,
                          const Slopes& slopes, const Style& style, bool isDithered) {
    int32_t x = signExtend11(start);
    int32_t count = end - start;
    if (x < env_.left) {
        const int32_t hidden = env_.left - x;
        start += hidden;
        x += hidden;
        count -= hidden;
    }
    count = std::min(count, env_.right + 1 - x);
    if (count <= 0) {
        return;
    }
    if constexpr (IsTextured || IsShaded) {
        value.add(slopes.perX, start);
        value.add(slopes.perY, y);
    }
    const auto whole = [](uint32_t fixed) {
        return static_cast<int32_t>(fixed >> kFractionBits);
    };
    const uint16_t flat = reduceColor(whole(value.r), whole(value.g), whole(value.b), 0);
    uint16_t* target = &at(static_cast<uint32_t>(x), static_cast<uint32_t>(y));
    for (; count > 0; --count, ++x, ++target) {
        const int32_t dither = ditherAt(isDithered, x, y);
        if constexpr (IsTextured) {
            uint16_t color = texel(value.u >> kFractionBits, value.v >> kFractionBits);
            if (color != 0) { // 0 is always transparent
                if (!style.isRaw) {
                    color = modulate(color, whole(value.r), whole(value.g), whole(value.b),
                                     dither);
                }
                plot(*target, color, style.isTransparent && (color & kMaskBit) != 0, true);
            }
        } else if constexpr (IsShaded) {
            plot(*target,
                 reduceColor(whole(value.r), whole(value.g), whole(value.b), dither),
                 style.isTransparent, false);
        } else {
            plot(*target, flat, style.isTransparent, false);
        }
        if constexpr (IsShaded) {
            value.r += slopes.perX.r;
            value.g += slopes.perX.g;
            value.b += slopes.perX.b;
        }
        if constexpr (IsTextured) {
            value.u += slopes.perX.u;
            value.v += slopes.perX.v;
        }
    }
}

void Rasterizer::drawLine(Vertex from, Vertex to, const Style& style) {
    const int32_t width = std::abs(to.x - from.x);
    const int32_t height = std::abs(to.y - from.y);
    if (width >= kMaxWidth || height >= kMaxHeight) {
        return;
    }
    const int32_t count = std::max(width, height);
    if (from.x >= to.x && count != 0) {
        std::swap(from, to);
    }
    const auto step = [&](int32_t delta) { return count == 0 ? 0 : slope(delta, count); };
    const int64_t stepX = step(to.x - from.x);
    const int64_t stepY = step(to.y - from.y);
    constexpr int64_t kHalf = int64_t{1} << 31;
    int64_t x = int64_t{from.x} * (int64_t{1} << 32) + kHalf - 1024;
    int64_t y = int64_t{from.y} * (int64_t{1} << 32) + kHalf - (stepY < 0 ? 1024 : 0);

    // Colors have 12 fraction bits.
    const auto colorStep = [&](uint8_t a, uint8_t b) {
        return count == 0 ? 0 : (int32_t{b} - int32_t{a}) * 4096 / count;
    };
    const auto colorStart = [](uint8_t value) { return int32_t{value} * 4096 + 2048; };
    const Color last = style.isShaded ? to.color : from.color;
    std::array<int32_t, 3> color{colorStart(from.color.r), colorStart(from.color.g),
                                 colorStart(from.color.b)};
    const std::array<int32_t, 3> change{colorStep(from.color.r, last.r),
                                        colorStep(from.color.g, last.g),
                                        colorStep(from.color.b, last.b)};
    for (int32_t i = 0; i <= count; ++i) {
        const int32_t px = signExtend11(toPixel(x));
        const int32_t py = signExtend11(toPixel(y));
        if (px >= env_.left && px <= env_.right && py >= env_.top && py <= env_.bottom &&
            !isSkipped(py)) {
            plot(at(static_cast<uint32_t>(px), static_cast<uint32_t>(py)),
                 reduceColor(color[0] >> 12, color[1] >> 12, color[2] >> 12,
                             ditherAt(env_.isDithered, px, py)),
                 style.isTransparent, false);
        }
        x += stepX;
        y += stepY;
        for (std::size_t c = 0; c < color.size(); ++c) {
            color[c] += change[c];
        }
    }
}

void Rasterizer::drawRectangle(const Vertex& corner, int32_t width, int32_t height,
                               const Style& style, bool flipsU, bool flipsV) {
    if (style.isTextured) {
        loadPalette(style.palette);
    }
    const Color c = corner.color;
    const uint16_t flat = reduceColor(c.r, c.g, c.b, 0);
    const uint32_t firstU = corner.u | (flipsU ? 1U : 0U);
    const int32_t left = std::max(corner.x, env_.left);
    const int32_t right = std::min(corner.x + width, env_.right + 1);
    const int32_t top = std::max(corner.y, env_.top);
    const int32_t bottom = std::min(corner.y + height, env_.bottom + 1);
    for (int32_t y = top; y < bottom; ++y) {
        if (isSkipped(y)) {
            continue;
        }
        const auto row = static_cast<uint32_t>(y - corner.y);
        const uint32_t v = (flipsV ? corner.v - row : corner.v + row) & 0xFF;
        for (int32_t x = left; x < right; ++x) {
            uint16_t& target = at(static_cast<uint32_t>(x), static_cast<uint32_t>(y));
            if (!style.isTextured) {
                plot(target, flat, style.isTransparent, false);
                continue;
            }
            const auto column = static_cast<uint32_t>(x - corner.x);
            uint16_t color = texel((flipsU ? firstU - column : firstU + column) & 0xFF, v);
            if (color != 0) {
                if (!style.isRaw) {
                    color = modulate(color, c.r, c.g, c.b, 0);
                }
                plot(target, color, style.isTransparent && (color & kMaskBit) != 0, true);
            }
        }
    }
}

void Rasterizer::fill(uint32_t x, uint32_t y, uint32_t width, uint32_t height, Color color) {
    const uint16_t value = pack(color.r >> 3, color.g >> 3, color.b >> 3);
    for (uint32_t row = 0; row < height; ++row) {
        const uint32_t line = (y + row) % kHeight;
        if (isSkipped(static_cast<int32_t>(line))) {
            continue;
        }
        for (uint32_t column = 0; column < width; ++column) {
            at(x + column, line) = value;
        }
    }
}

void Rasterizer::copy(uint32_t fromX, uint32_t fromY, uint32_t toX, uint32_t toY, uint32_t width,
                      uint32_t height) {
    // Pixels go through a buffer, which shows when the areas overlap.
    std::array<uint16_t, 128> buffer{};
    for (uint32_t row = 0; row < height; ++row) {
        for (uint32_t start = 0; start < width; start += buffer.size()) {
            const uint32_t count = std::min<uint32_t>(width - start, buffer.size());
            for (uint32_t i = 0; i < count; ++i) {
                buffer[i] = pixel(fromX + start + i, fromY + row);
            }
            for (uint32_t i = 0; i < count; ++i) {
                store(toX + start + i, toY + row, buffer[i]);
            }
        }
    }
}

void Rasterizer::store(uint32_t x, uint32_t y, uint16_t pixel) {
    plot(at(x, y), pixel, false, true);
}

// `keepsMask` is for pixels that come from the memory.
void Rasterizer::plot(uint16_t& target, uint16_t color, bool isTransparent, bool keepsMask) {
    if (env_.checksMask && (target & kMaskBit) != 0) {
        return;
    }
    if (isTransparent) {
        color = mix(target, color, env_.blend);
    }
    if (!keepsMask) {
        color &= 0x7FFF;
    }
    target = static_cast<uint16_t>(color | (env_.setsMask ? kMaskBit : 0));
}

void Rasterizer::loadPalette(uint16_t position) {
    if (env_.depth == Depth::Direct) {
        return;
    }
    const uint32_t count = env_.depth == Depth::Palette16 ? 16 : 256;
    if (position == palettePosition_ && count <= paletteSize_) {
        return;
    }
    const uint32_t x = (position & 0x3FU) * 16;
    const uint32_t y = position >> 6;
    for (uint32_t i = 0; i < count; ++i) {
        palette_[i] = pixel(x + i, y);
    }
    palettePosition_ = position;
    paletteSize_ = count;
}

uint16_t Rasterizer::texel(uint32_t u, uint32_t v) const {
    u = (u & ~uint32_t{env_.windowMaskU}) | env_.windowOffsetU;
    v = (v & ~uint32_t{env_.windowMaskV}) | env_.windowOffsetV;
    const uint32_t y = env_.pageY + v;
    switch (env_.depth) {
    case Depth::Palette16:
        return palette_[(pixel(env_.pageX + u / 4, y) >> (u % 4 * 4)) & 0x0F];
    case Depth::Palette256:
        return palette_[(pixel(env_.pageX + u / 2, y) >> (u % 2 * 8)) & 0xFF];
    case Depth::Direct: break;
    }
    return pixel(env_.pageX + u, y);
}

} // namespace emu::zn2
