#include "machines/zn2/zn2_gte.hpp"

#include <algorithm>
#include <bit>

namespace emu::zn2 {
namespace {

constexpr std::size_t kFlag = 31;

// Bits of FLAG, numbered for the first of 3 components.
constexpr uint32_t kIr0Saturated = 1U << 12;
constexpr uint32_t kScreenYSaturated = 1U << 13;
constexpr uint32_t kScreenXSaturated = 1U << 14;
constexpr uint32_t kMac0Negative = 1U << 15;
constexpr uint32_t kMac0Positive = 1U << 16;
constexpr uint32_t kDivisionOverflow = 1U << 17;
constexpr uint32_t kDepthSaturated = 1U << 18;
constexpr uint32_t kColorSaturated = 1U << 21; // then 20, 19
constexpr uint32_t kIrSaturated = 1U << 24;    // then 23, 22
constexpr uint32_t kMacNegative = 1U << 27;    // then 26, 25
constexpr uint32_t kMacPositive = 1U << 30;    // then 29, 28
constexpr uint32_t kErrorSummary = 0x7F87E000; // the flags that also set bit 31

constexpr uint32_t clearLowBits(uint32_t flags) { return flags & 0x7FFFF000; }

// First guess of the reciprocal of 1.0 to 2.0.
constexpr auto kReciprocals = [] {
    std::array<uint8_t, 0x101> table{};
    for (int i = 0; i <= 0x100; ++i) {
        table[static_cast<std::size_t>(i)] =
            static_cast<uint8_t>(std::max(0, (0x40000 / (i + 0x100) + 1) / 2 - 0x101));
    }
    return table;
}();

constexpr uint32_t kMaxQuotient = 0x1FFFF;

// numerator / denominator with a fraction of 16 bits, with the errors of the hardware.
uint32_t divide(uint32_t numerator, uint32_t denominator) {
    const auto shift = static_cast<uint32_t>(std::countl_zero(static_cast<uint16_t>(denominator)));
    const auto scaled = static_cast<int32_t>(denominator << shift);
    const int32_t guess = kReciprocals[((static_cast<uint32_t>(scaled) & 0x7FFF) + 0x40) >> 7] +
                          0x101;
    const int32_t correction = ((0x80 - guess * scaled) >> 8) & 0x1FFFF;
    const auto reciprocal = static_cast<uint32_t>((guess * correction + 0x80) >> 8);
    const uint64_t quotient =
        (uint64_t{reciprocal} * (uint64_t{numerator} << shift) + 0x8000) >> 16;
    return static_cast<uint32_t>(std::min<uint64_t>(quotient, kMaxQuotient));
}

} // namespace

void Gte::reset() {
    data_.fill(0);
    control_.fill(0);
}

// --- Registers ---

uint32_t Gte::readData(uint32_t number) {
    switch (number) {
    case 15: return data_[14];
    case 28:
    case 29: {
        uint32_t color = 0;
        for (std::size_t i = 0; i < 3; ++i) {
            color |= static_cast<uint32_t>(std::clamp(ir(i + 1) >> 7, 0, 0x1F)) << (5 * i);
        }
        return color;
    }
    default: return data_[number];
    }
}

void Gte::writeData(uint32_t number, uint32_t value) {
    switch (number) {
    case 1:
    case 3:
    case 5:
    case 8:
    case 9:
    case 10:
    case 11: data_[number] = static_cast<uint32_t>(low(value)); break;
    case 7:
    case 16:
    case 17:
    case 18:
    case 19: data_[number] = value & 0xFFFF; break;
    case 15:
        data_[12] = data_[13];
        data_[13] = data_[14];
        data_[14] = value;
        break;
    case 28:
        for (std::size_t i = 0; i < 3; ++i) {
            setIr(i + 1, static_cast<int32_t>(((value >> (5 * i)) & 0x1F) << 7));
        }
        break;
    case 29: break;
    case 30:
        data_[30] = value;
        data_[31] = static_cast<uint32_t>((value >> 31) != 0 ? std::countl_one(value)
                                                             : std::countl_zero(value));
        break;
    case 31: break;
    default: data_[number] = value; break;
    }
}

uint32_t Gte::readControl(uint32_t number) { return control_[number]; }

void Gte::writeControl(uint32_t number, uint32_t value) {
    switch (number) {
    case 4:
    case 12:
    case 20:
    case 26:
    case 27:
    case 29:
    case 30: value = static_cast<uint32_t>(low(value)); break;
    case kFlag:
        value = clearLowBits(value);
        value |= (value & kErrorSummary) != 0 ? 0x80000000U : 0U;
        break;
    default: break;
    }
    control_[number] = value;
}

Gte::Vector Gte::vector(uint32_t number) const {
    if (number == 3) {
        return {ir(1), ir(2), ir(3)};
    }
    return {low(data_[number * 2]), high(data_[number * 2]), low(data_[number * 2 + 1])};
}

Gte::Matrix Gte::matrix(uint32_t number) const {
    if (number == 3) { // no such matrix: other registers appear instead
        const auto red = static_cast<int32_t>(color(0) << 4);
        const int32_t r13 = low(control_[1]);
        const int32_t r22 = low(control_[2]);
        return {{{-red, red, ir(0)}, {r13, r13, r13}, {r22, r22, r22}}};
    }
    const uint32_t* c = &control_[number * 8];
    return {{{low(c[0]), high(c[0]), low(c[1])},
             {high(c[1]), low(c[2]), high(c[2])},
             {low(c[3]), high(c[3]), low(c[4])}}};
}

Gte::Vector Gte::translation(uint32_t number) const {
    if (number == 3) {
        return {};
    }
    const uint32_t* c = &control_[number * 8 + 5];
    return {static_cast<int32_t>(c[0]), static_cast<int32_t>(c[1]), static_cast<int32_t>(c[2])};
}

// --- Arithmetic ---

int32_t Gte::clamp(int64_t value, int32_t least, int32_t most, uint32_t flag) {
    if (value < least || value > most) {
        control_[kFlag] |= flag;
    }
    return static_cast<int32_t>(std::clamp<int64_t>(value, least, most));
}

// The adders of MAC1-MAC3 have 44 bits.
int64_t Gte::wrap44(std::size_t row, int64_t value) {
    constexpr int64_t kLimit = int64_t{1} << 43;
    if (value >= kLimit) {
        control_[kFlag] |= kMacPositive >> row;
    } else if (value < -kLimit) {
        control_[kFlag] |= kMacNegative >> row;
    }
    return static_cast<int64_t>(static_cast<uint64_t>(value) << 20) >> 20;
}

// `i` is 1 to 3.
void Gte::setMac(std::size_t i, int64_t value) {
    data_[24 + i] = static_cast<uint32_t>(wrap44(i - 1, value) >> shift_);
}

int64_t Gte::checkMac0(int64_t value) {
    if (value > INT32_MAX) {
        control_[kFlag] |= kMac0Positive;
    } else if (value < INT32_MIN) {
        control_[kFlag] |= kMac0Negative;
    }
    data_[24] = static_cast<uint32_t>(value);
    return value;
}

// IR1-IR3 receive MAC1-MAC3 in 16 bits.
void Gte::saturate(std::size_t i, bool isPositive) {
    setIr(i, clamp(mac(i), isPositive ? 0 : -0x8000, 0x7FFF, kIrSaturated >> (i - 1)));
}

int64_t Gte::transformRow(std::size_t row, const Vector& coefficients, const Vector& v,
                          int32_t offset) {
    int64_t sum = int64_t{offset} * 0x1000;
    for (std::size_t i = 0; i < 3; ++i) {
        sum = wrap44(row, sum + int64_t{coefficients[i]} * v[i]);
    }
    return sum;
}

void Gte::transform(const Matrix& m, const Vector& v, const Vector& offset) {
    for (std::size_t row = 0; row < 3; ++row) {
        setMac(row + 1, transformRow(row, m[row], v, offset[row]));
    }
    for (std::size_t i = 1; i <= 3; ++i) {
        saturate(i, isPositive_);
    }
}

// With the far color as the translation, the first two terms only count for the flags.
void Gte::transformBuggy(const Matrix& m, const Vector& v, const Vector& offset) {
    for (std::size_t row = 0; row < 3; ++row) {
        setMac(row + 1, int64_t{offset[row]} * 0x1000 + int64_t{m[row][0]} * v[0]);
        clamp(mac(row + 1), -0x8000, 0x7FFF, kIrSaturated >> row);
        setMac(row + 1, int64_t{m[row][1]} * v[1] + int64_t{m[row][2]} * v[2]);
    }
    for (std::size_t i = 1; i <= 3; ++i) {
        saturate(i, isPositive_);
    }
}

// --- Commands ---

void Gte::project(uint32_t vectorNumber, bool isLast) {
    const Matrix rotation = matrix(0);
    const Vector v = vector(vectorNumber);
    const Vector offset = translation(0);
    int64_t depth = 0;
    for (std::size_t row = 0; row < 3; ++row) {
        depth = transformRow(row, rotation[row], v, offset[row]);
        setMac(row + 1, depth);
    }
    saturate(1, isPositive_);
    saturate(2, isPositive_);
    // The flag of IR3 ignores the shift of the command.
    depth >>= 12;
    clamp(static_cast<int32_t>(depth), -0x8000, 0x7FFF, kIrSaturated >> 2);
    setIr(3, std::clamp(mac(3), isPositive_ ? 0 : -0x8000, 0x7FFF));

    data_[16] = data_[17];
    data_[17] = data_[18];
    data_[18] = data_[19];
    data_[19] = static_cast<uint32_t>(clamp(depth, 0, 0xFFFF, kDepthSaturated));

    const uint32_t distance = control_[26] & 0xFFFF;
    int64_t ratio = kMaxQuotient;
    if (distance < data_[19] * 2) {
        ratio = divide(distance, data_[19]);
    } else {
        control_[kFlag] |= kDivisionOverflow;
    }
    const auto screen = [&](std::size_t axis, uint32_t flag) {
        const auto center = static_cast<int32_t>(control_[24 + axis]);
        const int64_t position = checkMac0(center + ratio * ir(axis + 1)) >> 16;
        return static_cast<uint32_t>(clamp(position, -0x400, 0x3FF, flag)) & 0xFFFF;
    };
    const uint32_t x = screen(0, kScreenXSaturated);
    const uint32_t y = screen(1, kScreenYSaturated);
    writeData(15, x | (y << 16));

    if (isLast) {
        const int64_t cue = checkMac0(static_cast<int32_t>(control_[28]) +
                                      ratio * low(control_[27]));
        setIr(0, clamp(cue >> 12, 0, 0x1000, kIr0Saturated));
    }
}

void Gte::applyLight(uint32_t vectorNumber) { transform(matrix(1), vector(vectorNumber), {}); }

void Gte::applyLightColor() { transform(matrix(2), vector(3), translation(1)); }

Gte::Wide Gte::coloredLight() const {
    return {(color(0) << 4) * ir(1), (color(1) << 4) * ir(2), (color(2) << 4) * ir(3)};
}

void Gte::applyColor() {
    const Wide light = coloredLight();
    for (std::size_t i = 1; i <= 3; ++i) {
        setMac(i, light[i - 1]);
        saturate(i, isPositive_);
    }
}

// Goes from the input to the far color by IR0.
void Gte::fadeToFarColor(const Wide& input) {
    for (std::size_t i = 1; i <= 3; ++i) {
        setMac(i, int64_t{farColor(i - 1)} * 0x1000 - input[i - 1]);
        saturate(i, false);
        setMac(i, input[i - 1] + int64_t{ir(i)} * ir(0));
        saturate(i, isPositive_);
    }
}

void Gte::pushColor() {
    data_[20] = data_[21];
    data_[21] = data_[22];
    uint32_t result = data_[6] & 0xFF000000;
    for (std::size_t i = 0; i < 3; ++i) {
        const int32_t value = clamp(mac(i + 1) >> 4, 0, 0xFF, kColorSaturated >> i);
        result |= static_cast<uint32_t>(value) << (8 * i);
    }
    data_[22] = result;
}

uint32_t Gte::execute(uint32_t command) {
    shift_ = (command & (1U << 19)) != 0 ? 12 : 0;
    isPositive_ = (command & (1U << 10)) != 0;
    control_[kFlag] = 0;

    const auto forEachVector = [](auto&& apply) {
        for (uint32_t i = 0; i < 3; ++i) {
            apply(i);
        }
    };
    const auto screenX = [this](std::size_t i) { return int64_t{low(data_[12 + i])}; };
    const auto screenY = [this](std::size_t i) { return int64_t{high(data_[12 + i])}; };

    uint32_t cycles = 0;
    switch (command & 0x3F) {
    case 0x00:
    case 0x01: // RTPS: rotation, translation and perspective
        project(0, true);
        cycles = 15;
        break;
    case 0x30: // RTPT: same for 3 vectors
        forEachVector([this](uint32_t i) { project(i, i == 2); });
        cycles = 23;
        break;
    case 0x06: // NCLIP: area of a triangle, negative if it is seen from behind
        checkMac0(screenX(0) * screenY(1) + screenX(1) * screenY(2) + screenX(2) * screenY(0) -
                  screenX(0) * screenY(2) - screenX(1) * screenY(0) - screenX(2) * screenY(1));
        cycles = 8;
        break;
    case 0x0C: { // OP: cross product with the diagonal of the rotation matrix
        const Matrix r = matrix(0);
        const Vector v = vector(3);
        setMac(1, int64_t{r[1][1]} * v[2] - int64_t{r[2][2]} * v[1]);
        setMac(2, int64_t{r[2][2]} * v[0] - int64_t{r[0][0]} * v[2]);
        setMac(3, int64_t{r[0][0]} * v[1] - int64_t{r[1][1]} * v[0]);
        for (std::size_t i = 1; i <= 3; ++i) {
            saturate(i, isPositive_);
        }
        cycles = 6;
        break;
    }
    case 0x10: // DPCS: depth cueing of a color
        fadeToFarColor({color(0) << 16, color(1) << 16, color(2) << 16});
        pushColor();
        cycles = 8;
        break;
    case 0x2A: // DPCT: same for the last 3 results
        forEachVector([this](uint32_t) {
            const uint32_t oldest = data_[20];
            fadeToFarColor({int64_t{oldest & 0xFF} << 16, int64_t{(oldest >> 8) & 0xFF} << 16,
                            int64_t{(oldest >> 16) & 0xFF} << 16});
            pushColor();
        });
        cycles = 17;
        break;
    case 0x11: // INTPL: depth cueing of a vector
        fadeToFarColor({int64_t{ir(1)} * 0x1000, int64_t{ir(2)} * 0x1000,
                        int64_t{ir(3)} * 0x1000});
        pushColor();
        cycles = 8;
        break;
    case 0x12: { // MVMVA: any matrix, vector and translation
        const Matrix m = matrix((command >> 17) & 3);
        const Vector v = vector((command >> 15) & 3);
        const uint32_t offset = (command >> 13) & 3;
        if (offset == 2) {
            transformBuggy(m, v, translation(2));
        } else {
            transform(m, v, translation(offset));
        }
        cycles = 8;
        break;
    }
    case 0x13: // NCDS: light, color and depth cueing
        applyLight(0);
        applyLightColor();
        fadeToFarColor(coloredLight());
        pushColor();
        cycles = 19;
        break;
    case 0x16: // NCDT
        forEachVector([this](uint32_t i) {
            applyLight(i);
            applyLightColor();
            fadeToFarColor(coloredLight());
            pushColor();
        });
        cycles = 44;
        break;
    case 0x14: // CDP: NCDS without the light matrix
        applyLightColor();
        fadeToFarColor(coloredLight());
        pushColor();
        cycles = 13;
        break;
    case 0x1B: // NCCS: light and color
        applyLight(0);
        applyLightColor();
        applyColor();
        pushColor();
        cycles = 17;
        break;
    case 0x3F: // NCCT
        forEachVector([this](uint32_t i) {
            applyLight(i);
            applyLightColor();
            applyColor();
            pushColor();
        });
        cycles = 39;
        break;
    case 0x1C: // CC: NCCS without the light matrix
        applyLightColor();
        applyColor();
        pushColor();
        cycles = 11;
        break;
    case 0x1E: // NCS: light
        applyLight(0);
        applyLightColor();
        pushColor();
        cycles = 14;
        break;
    case 0x20: // NCT
        forEachVector([this](uint32_t i) {
            applyLight(i);
            applyLightColor();
            pushColor();
        });
        cycles = 30;
        break;
    case 0x28: // SQR
        for (std::size_t i = 1; i <= 3; ++i) {
            setMac(i, int64_t{ir(i)} * ir(i));
            saturate(i, isPositive_);
        }
        cycles = 5;
        break;
    case 0x1A:
    case 0x29: // DCPL: depth cueing of a colored light
        fadeToFarColor(coloredLight());
        pushColor();
        cycles = 8;
        break;
    case 0x2D:   // AVSZ3: average depth of a triangle
    case 0x2E: { // AVSZ4: of a quad
        const bool isQuad = (command & 0x3F) == 0x2E;
        const int64_t depths = int64_t{data_[17]} + data_[18] + data_[19] +
                               (isQuad ? data_[16] : 0U);
        const int64_t average = checkMac0(depths * low(control_[isQuad ? 30 : 29]));
        data_[7] = static_cast<uint32_t>(clamp(average >> 12, 0, 0xFFFF, kDepthSaturated));
        cycles = isQuad ? 6 : 5;
        break;
    }
    case 0x3D: // GPF: IR times IR0
    case 0x3E: // GPL: added to MAC
        for (std::size_t i = 1; i <= 3; ++i) {
            const int64_t base =
                (command & 0x3F) == 0x3E ? int64_t{mac(i)} * (int64_t{1} << shift_) : 0;
            setMac(i, base + int64_t{ir(0)} * ir(i));
        }
        for (std::size_t i = 1; i <= 3; ++i) {
            saturate(i, isPositive_);
        }
        pushColor();
        cycles = 5;
        break;
    default: break;
    }

    if ((control_[kFlag] & kErrorSummary) != 0) {
        control_[kFlag] |= 0x80000000;
    }
    return cycles;
}

} // namespace emu::zn2
