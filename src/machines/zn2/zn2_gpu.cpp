#include "machines/zn2/zn2_gpu.hpp"

#include "common/imachine.hpp"

#include <algorithm>

namespace emu::zn2 {
namespace {

constexpr uint32_t kDefaultFirstClock = 0x260; // left edge of the output
constexpr uint32_t kDefaultLastClock = 0xC60;
constexpr uint32_t kDefaultFirstLine = 0x10; // top edge
constexpr uint32_t kDefaultLastLine = 0x100;
constexpr uint32_t kOutputClocks = (kDefaultLastClock - kDefaultFirstClock) / Gpu::kOutputWidth;

constexpr uint32_t kPageBits = 0x7FF; // of the status that show command $E1
constexpr uint32_t kUpperPage = 0x800;
constexpr uint32_t kPolygonPageBits = 0x9FF; // the ones that a polygon can change

Rasterizer::Color colorOf(uint32_t word) {
    return {static_cast<uint8_t>(word), static_cast<uint8_t>(word >> 8),
            static_cast<uint8_t>(word >> 16)};
}

int32_t signExtend11(uint32_t value) { return static_cast<int32_t>(value << 21) >> 21; }

uint32_t expand5(uint32_t value) { return (value << 3) | (value >> 2); }

} // namespace

Gpu::Gpu() : framebuffer_(std::size_t{kOutputWidth} * kOutputHeight) { reset(); }

void Gpu::reset() {
    rasterizer_.reset();
    std::ranges::fill(framebuffer_, packRgba8888(0, 0, 0));
    line_ = 0;
    isOddField_ = false;
    allowsUpperPages_ = false;
    reply_ = 0;
    writeControl(0);
}

uint32_t Gpu::readStatus() const {
    const auto& env = rasterizer_.environment();
    uint32_t status = texturePage_ & kPageBits;
    const auto set = [&](uint32_t bit, bool isSet) { status |= isSet ? 1U << bit : 0U; };
    set(11, env.setsMask);
    set(12, env.checksMask);
    set(13, !isInterlaced() || isOddField_);
    set(15, (texturePage_ & kUpperPage) != 0);
    status |= ((displayMode_ >> 6) & 1) << 16;
    status |= (displayMode_ & 0x3F) << 17;
    set(23, isDisplayOff_);
    set(24, hasInterrupt_);
    const bool canSend = transfer_ == Transfer::Download;
    set(26, transfer_ == Transfer::None && commandSize_ == 0);
    set(27, canSend);
    set(28, !canSend);
    status |= dmaDirection_ << 29;
    set(25, dmaDirection_ == 3 ? canSend : dmaDirection_ != 0 && !canSend);
    // Which lines the beam draws: alternate fields, or else alternate lines.
    set(31, isInterlaced() ? isOddField_ && !isVerticalBlank() : (line_ & 1) != 0);
    return status;
}

bool Gpu::nextLine() {
    const bool wasVisible = isLineVisible(line_);
    if (++line_ >= linesInField()) {
        line_ = 0;
    }
    if (!wasVisible || isLineVisible(line_)) {
        return false;
    }
    isOddField_ = isInterlaced() && !isOddField_;
    updateLineSkipping();
    return true;
}

// Interlaced fields have 262.5 lines.
uint32_t Gpu::linesInField() const {
    return isInterlaced() && isOddField_ ? kLinesPerFrame - 1 : kLinesPerFrame;
}

uint32_t Gpu::dotClocks() const {
    constexpr std::array<uint32_t, 4> kDividers{10, 8, 5, 4}; // 256, 320, 512, 640 pixels
    return (displayMode_ & 0x40) != 0 ? 7 : kDividers[displayMode_ & 3]; // 7: 368 pixels
}

void Gpu::writeControl(uint32_t word) {
    const uint32_t number = (word >> 24) & 0x3F;
    switch (number) {
    case 0x00: // reset
        writeControl(0x01000000);
        hasInterrupt_ = false;
        isDisplayOff_ = true;
        dmaDirection_ = 0;
        displayX_ = 0;
        displayY_ = 0;
        firstClock_ = kDefaultFirstClock;
        lastClock_ = kDefaultLastClock;
        firstLine_ = kDefaultFirstLine;
        lastLine_ = kDefaultLastLine;
        displayMode_ = 0;
        for (uint32_t opcode = 0xE1; opcode <= 0xE6; ++opcode) {
            setEnvironment(opcode, 0);
        }
        break;
    case 0x01: // abandon the current command
        commandSize_ = 0;
        transfer_ = Transfer::None;
        rasterizer_.forgetPalette();
        break;
    case 0x02: hasInterrupt_ = false; break;
    case 0x03: isDisplayOff_ = (word & 1) != 0; break;
    case 0x04: dmaDirection_ = word & 3; break;
    case 0x05:
        displayX_ = word & 0x3FF;
        displayY_ = (word >> 10) & 0x3FF;
        updateLineSkipping();
        break;
    case 0x06:
        firstClock_ = word & 0xFFF;
        lastClock_ = (word >> 12) & 0xFFF;
        break;
    case 0x07:
        firstLine_ = word & 0x3FF;
        lastLine_ = (word >> 10) & 0x3FF;
        break;
    case 0x08:
        displayMode_ = word & 0xFF;
        updateLineSkipping();
        break;
    case 0x09: allowsUpperPages_ = (word & 1) != 0; break;
    default: break;
    }
    if (number >= 0x10 && number < 0x20) { // questions
        switch (word & 0x0F) {
        case 2: reply_ = textureWindow_; break;
        case 3: reply_ = clipStart_; break;
        case 4: reply_ = clipEnd_; break;
        case 5: reply_ = offset_; break;
        case 7: reply_ = 2; break; // type of GPU
        case 8: reply_ = 0; break;
        default: break; // the previous reply stays
        }
    }
}

// The lines on display are not drawn in interlaced modes, unless bit 10 allows it.
void Gpu::updateLineSkipping() {
    auto& env = rasterizer_.environment();
    env.skipsLines = hasDoubleHeight() && (texturePage_ & 0x400) == 0;
    env.skippedParity = (displayY_ + (isOddField_ ? 1 : 0)) & 1;
}

std::size_t Gpu::commandLength(uint32_t opcode) {
    const bool isTextured = (opcode & 0x04) != 0;
    const bool isShaded = (opcode & 0x10) != 0;
    switch (opcode >> 5) {
    case 1: { // polygons
        const std::size_t points = (opcode & 0x08) != 0 ? 4 : 3;
        return 1 + points * (isTextured ? 2 : 1) + (isShaded ? points - 1 : 0);
    }
    case 2: return isShaded ? 4 : 3; // lines
    case 3: return 2 + (isTextured ? 1U : 0U) + ((opcode & 0x18) == 0 ? 1U : 0U); // rectangles
    case 4: return 4; // copies
    case 5:
    case 6: return 3;
    default: return opcode == 0x02 ? 3 : 1;
    }
}

void Gpu::writeCommand(uint32_t word) {
    if (transfer_ == Transfer::Upload) {
        upload(word);
        return;
    }
    if (transfer_ == Transfer::LineStrip) {
        continueLine(word);
        return;
    }
    command_[commandSize_++] = word;
    if (commandSize_ == commandLength(command_[0] >> 24)) {
        commandSize_ = 0;
        execute();
    }
}

void Gpu::execute() {
    const uint32_t opcode = command_[0] >> 24;
    switch (opcode >> 5) {
    case 0:
        if (opcode == 0x01) {
            rasterizer_.forgetPalette();
        } else if (opcode == 0x02) {
            fill();
        } else if (opcode == 0x1F) {
            hasInterrupt_ = true;
        }
        break;
    case 1: drawPolygon(); break;
    case 2: drawLine(); break;
    case 3: drawRectangle(); break;
    case 4: copy(); break;
    case 5: startTransfer(Transfer::Upload); break;
    case 6: startTransfer(Transfer::Download); break;
    default: setEnvironment(opcode, command_[0] & 0xFFFFFF); break;
    }
}

void Gpu::setEnvironment(uint32_t opcode, uint32_t word) {
    auto& env = rasterizer_.environment();
    switch (opcode) {
    case 0xE1: setTexturePage(word, 0x3FFF); break;
    case 0xE2: {
        textureWindow_ = word & 0xFFFFF;
        const auto field = [&](uint32_t shift) { return ((word >> shift) & 0x1F) * 8; };
        env.windowMaskU = static_cast<uint8_t>(field(0));
        env.windowMaskV = static_cast<uint8_t>(field(5));
        env.windowOffsetU = static_cast<uint8_t>(field(10) & field(0));
        env.windowOffsetV = static_cast<uint8_t>(field(15) & field(5));
        break;
    }
    case 0xE3:
        clipStart_ = word & 0xFFFFF;
        env.left = static_cast<int32_t>(word & 0x3FF);
        env.top = static_cast<int32_t>((word >> 10) & 0x3FF);
        break;
    case 0xE4:
        clipEnd_ = word & 0xFFFFF;
        env.right = static_cast<int32_t>(word & 0x3FF);
        env.bottom = static_cast<int32_t>((word >> 10) & 0x3FF);
        break;
    case 0xE5:
        offset_ = word & 0x3FFFFF;
        offsetX_ = signExtend11(word);
        offsetY_ = signExtend11(word >> 11);
        break;
    case 0xE6:
        env.setsMask = (word & 1) != 0;
        env.checksMask = (word & 2) != 0;
        break;
    default: break;
    }
}

void Gpu::setTexturePage(uint32_t value, uint32_t mask) {
    if (!allowsUpperPages_) {
        value &= ~kUpperPage;
    }
    texturePage_ = (texturePage_ & ~mask) | (value & mask);
    auto& env = rasterizer_.environment();
    env.pageX = (texturePage_ & 0x0F) * 64;
    env.pageY = ((texturePage_ >> 4) & 1) * 256 + ((texturePage_ >> 11) & 1) * 512;
    env.blend = static_cast<Rasterizer::Blend>((texturePage_ >> 5) & 3);
    env.depth = static_cast<Rasterizer::Depth>(std::min((texturePage_ >> 7) & 3, 2U));
    env.isDithered = (texturePage_ & 0x200) != 0;
    updateLineSkipping();
}

Rasterizer::Vertex Gpu::vertexAt(uint32_t word) const {
    Rasterizer::Vertex vertex;
    vertex.x = signExtend11(word) + offsetX_;
    vertex.y = signExtend11(word >> 16) + offsetY_;
    return vertex;
}

void Gpu::drawPolygon() {
    const uint32_t opcode = command_[0] >> 24;
    Rasterizer::Style style;
    style.isShaded = (opcode & 0x10) != 0;
    style.isTextured = (opcode & 0x04) != 0;
    style.isTransparent = (opcode & 0x02) != 0;
    style.isRaw = style.isTextured && (opcode & 0x01) != 0;

    const std::size_t points = (opcode & 0x08) != 0 ? 4 : 3;
    std::array<Rasterizer::Vertex, 4> vertices;
    std::array<uint32_t, 4> extra{}; // palette, then texture page
    std::size_t next = 1;
    Rasterizer::Color color = colorOf(command_[0]);
    for (std::size_t i = 0; i < points; ++i) {
        if (style.isShaded && i > 0) {
            color = colorOf(command_[next++]);
        }
        vertices[i] = vertexAt(command_[next++]);
        vertices[i].color = color;
        if (style.isTextured) {
            const uint32_t word = command_[next++];
            vertices[i].u = static_cast<uint8_t>(word);
            vertices[i].v = static_cast<uint8_t>(word >> 8);
            extra[i] = word >> 16;
        }
    }
    if (style.isTextured) {
        style.palette = static_cast<uint16_t>(extra[0]);
        setTexturePage(extra[1], kPolygonPageBits);
    }
    rasterizer_.drawTriangle({vertices[0], vertices[1], vertices[2]}, style);
    if (points == 4) {
        rasterizer_.drawTriangle({vertices[1], vertices[2], vertices[3]}, style);
    }
}

void Gpu::drawLine() {
    const uint32_t opcode = command_[0] >> 24;
    lineStyle_ = {};
    lineStyle_.isShaded = (opcode & 0x10) != 0;
    lineStyle_.isTransparent = (opcode & 0x02) != 0;
    Rasterizer::Vertex from = vertexAt(command_[1]);
    from.color = colorOf(command_[0]);
    lineEnd_ = vertexAt(command_[lineStyle_.isShaded ? 3 : 2]);
    lineEnd_.color = lineStyle_.isShaded ? colorOf(command_[2]) : from.color;
    rasterizer_.drawLine(from, lineEnd_, lineStyle_);
    if ((opcode & 0x08) != 0) {
        transfer_ = Transfer::LineStrip;
        lineColor_ = lineEnd_.color;
        expectsColor_ = lineStyle_.isShaded;
    }
}

void Gpu::continueLine(uint32_t word) {
    const bool startsPoint = expectsColor_ || !lineStyle_.isShaded;
    if (startsPoint && (word & 0xF000F000) == 0x50005000) {
        transfer_ = Transfer::None;
        return;
    }
    if (expectsColor_) {
        lineColor_ = colorOf(word);
        expectsColor_ = false;
        return;
    }
    Rasterizer::Vertex to = vertexAt(word);
    to.color = lineColor_;
    rasterizer_.drawLine(lineEnd_, to, lineStyle_);
    lineEnd_ = to;
    expectsColor_ = lineStyle_.isShaded;
}

void Gpu::drawRectangle() {
    const uint32_t opcode = command_[0] >> 24;
    Rasterizer::Style style;
    style.isTextured = (opcode & 0x04) != 0;
    style.isTransparent = (opcode & 0x02) != 0;
    style.isRaw = (opcode & 0x01) != 0;

    Rasterizer::Vertex corner = vertexAt(command_[1]);
    corner.x = signExtend11(static_cast<uint32_t>(corner.x));
    corner.y = signExtend11(static_cast<uint32_t>(corner.y));
    corner.color = colorOf(command_[0]);
    std::size_t next = 2;
    if (style.isTextured) {
        const uint32_t word = command_[next++];
        corner.u = static_cast<uint8_t>(word);
        corner.v = static_cast<uint8_t>(word >> 8);
        style.palette = static_cast<uint16_t>(word >> 16);
    }
    constexpr std::array<int32_t, 4> kSizes{0, 1, 8, 16};
    int32_t width = kSizes[(opcode >> 3) & 3];
    int32_t height = width;
    if (width == 0) {
        width = static_cast<int32_t>(command_[next] & 0x3FF);
        height = static_cast<int32_t>((command_[next] >> 16) & 0x1FF);
    }
    rasterizer_.drawRectangle(corner, width, height, style, (texturePage_ & 0x1000) != 0,
                              (texturePage_ & 0x2000) != 0);
}

// Only whole blocks of 16 pixels.
void Gpu::fill() {
    const uint32_t width = ((command_[2] & 0x3FF) + 0x0F) & ~0x0FU;
    const uint32_t height = (command_[2] >> 16) & 0x3FF;
    rasterizer_.fill(command_[1] & 0x3F0, (command_[1] >> 16) & 0x3FF, width, height,
                     colorOf(command_[0]));
}

void Gpu::copy() {
    const uint32_t width = (((command_[3] & 0xFFFF) - 1) & 0x3FF) + 1;
    const uint32_t height = (((command_[3] >> 16) - 1) & 0x3FF) + 1;
    rasterizer_.copy(command_[1] & 0x3FF, (command_[1] >> 16) & 0x3FF, command_[2] & 0x3FF,
                     (command_[2] >> 16) & 0x3FF, width, height);
}

void Gpu::startTransfer(Transfer transfer) {
    transfer_ = transfer;
    area_ = {command_[1] & 0x3FF, (command_[1] >> 16) & 0x3FF,
             (((command_[2] & 0xFFFF) - 1) & 0x3FF) + 1, (((command_[2] >> 16) - 1) & 0x3FF) + 1,
             0, 0};
}

void Gpu::Area::advance() {
    if (++column == width) {
        column = 0;
        ++row;
    }
}

void Gpu::upload(uint32_t word) {
    for (const uint32_t pixel : {word, word >> 16}) {
        if (!area_.isFinished()) {
            rasterizer_.store(area_.x + area_.column, area_.y + area_.row,
                              static_cast<uint16_t>(pixel));
            area_.advance();
        }
    }
    if (area_.isFinished()) {
        transfer_ = Transfer::None;
    }
}

uint16_t Gpu::download() {
    if (area_.isFinished()) {
        return 0;
    }
    const uint16_t pixel = rasterizer_.pixel(area_.x + area_.column, area_.y + area_.row);
    area_.advance();
    return pixel;
}

uint32_t Gpu::readData() {
    if (transfer_ == Transfer::Download) {
        const uint32_t low = download();
        reply_ = low | (uint32_t{download()} << 16);
        if (area_.isFinished()) {
            transfer_ = Transfer::None;
        }
    }
    return reply_;
}

uint32_t Gpu::displayedPixel(uint32_t x, uint32_t y) const {
    if ((displayMode_ & 0x10) == 0) {
        const uint32_t pixel = rasterizer_.pixel(displayX_ + x, y);
        const auto component = [&](uint32_t shift) {
            return static_cast<uint8_t>(expand5((pixel >> shift) & 0x1F));
        };
        return packRgba8888(component(0), component(5), component(10));
    }
    // 24 bits per pixel: 3 bytes in a row.
    const auto byteAt = [&](uint32_t offset) {
        return static_cast<uint8_t>(rasterizer_.pixel(displayX_ + offset / 2, y) >>
                                    (offset % 2 * 8));
    };
    return packRgba8888(byteAt(x * 3), byteAt(x * 3 + 1), byteAt(x * 3 + 2));
}

void Gpu::renderFrame() {
    const uint32_t clocks = dotClocks();
    const uint32_t scale = hasDoubleHeight() ? 2 : 1;
    std::array<uint32_t, kOutputWidth> columns{};
    std::array<bool, kOutputWidth> isShown{};
    for (uint32_t x = 0; x < kOutputWidth; ++x) {
        const uint32_t clock = kDefaultFirstClock + x * kOutputClocks;
        isShown[x] = clock >= firstClock_ && clock < lastClock_;
        columns[x] = isShown[x] ? (clock - firstClock_) / clocks : 0;
    }
    auto output = framebuffer_.begin();
    for (uint32_t row = 0; row < kOutputHeight; ++row, output += kOutputWidth) {
        const uint32_t line = kDefaultFirstLine + row / 2;
        const auto pixels = std::span(output, kOutputWidth);
        if (isDisplayOff_ || !isLineVisible(line)) {
            std::ranges::fill(pixels, packRgba8888(0, 0, 0));
            continue;
        }
        const uint32_t y = displayY_ + (line - firstLine_) * scale + (scale == 2 ? row % 2 : 0);
        for (uint32_t x = 0; x < kOutputWidth; ++x) {
            pixels[x] = isShown[x] ? displayedPixel(columns[x], y) : packRgba8888(0, 0, 0);
        }
    }
}

} // namespace emu::zn2
