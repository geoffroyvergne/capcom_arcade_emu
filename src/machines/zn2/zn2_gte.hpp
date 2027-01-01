#pragma once

#include "cpu/mips_r3000a/mips_r3000a.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace emu::zn2 {

// Geometry Transformation Engine: coprocessor 2 of the PlayStation CPU. It turns 3D points
// into screen coordinates and computes lighting, in fixed point. It has no memory access.
//
// Data registers, as numbered by the CPU:
//   0-5    vectors V0-V2 (X, Y in one register, Z in the next)
//   6      RGBC, the input color, and a byte copied to the results
//   7      OTZ, average depth
//   8-11   IR0-IR3, 16-bit accumulators
//   12-15  SXY0-SXY2, last 3 screen points; writes to 15 push one
//   16-19  SZ0-SZ3, last 4 depths
//   20-22  RGB0-RGB2, last 3 colors
//   24-27  MAC0-MAC3, 32-bit accumulators
//   28-29  IR1-IR3 as a 15-bit color
//   30-31  leading bit counter: input and result
// Control registers:
//   0-4 rotation matrix     5-7 translation    8-12 light matrix    13-15 background color
//   16-20 light colors      21-23 far color    24-25 screen offset  26 screen distance
//   27-28 depth cueing      29-30 factors of the average depths     31 FLAG, errors
class Gte final : public R3000A::Coprocessor2 {
public:
    void reset();

    uint32_t readData(uint32_t number) override;
    void writeData(uint32_t number, uint32_t value) override;
    uint32_t readControl(uint32_t number) override;
    void writeControl(uint32_t number, uint32_t value) override;
    uint32_t execute(uint32_t command) override;

private:
    using Vector = std::array<int32_t, 3>;
    using Wide = std::array<int64_t, 3>;
    using Matrix = std::array<Vector, 3>;

    // Signed halves of a register.
    static int16_t low(uint32_t value) { return static_cast<int16_t>(value); }
    static int16_t high(uint32_t value) { return static_cast<int16_t>(value >> 16); }

    int32_t ir(std::size_t i) const { return low(data_[8 + i]); }
    void setIr(std::size_t i, int32_t value) { data_[8 + i] = static_cast<uint32_t>(value); }
    int32_t mac(std::size_t i) const { return static_cast<int32_t>(data_[24 + i]); }
    int64_t color(std::size_t i) const { return (data_[6] >> (8 * i)) & 0xFF; }
    int32_t farColor(std::size_t i) const { return static_cast<int32_t>(control_[21 + i]); }

    Vector vector(uint32_t number) const; // 3: IR1-IR3
    Matrix matrix(uint32_t number) const; // rotation, light, colors
    Vector translation(uint32_t number) const;

    int32_t clamp(int64_t value, int32_t least, int32_t most, uint32_t flag);
    int64_t wrap44(std::size_t row, int64_t value);
    void setMac(std::size_t i, int64_t value);
    int64_t checkMac0(int64_t value);
    void saturate(std::size_t i, bool isPositive);

    // Sum of a translation and a product, one row at a time.
    int64_t transformRow(std::size_t row, const Vector& coefficients, const Vector& v,
                         int32_t offset);
    void transform(const Matrix& m, const Vector& v, const Vector& offset);
    void transformBuggy(const Matrix& m, const Vector& v, const Vector& offset);

    void project(uint32_t vectorNumber, bool isLast);
    void applyLight(uint32_t vectorNumber);
    void applyLightColor();
    void applyColor();
    Wide coloredLight() const;
    void fadeToFarColor(const Wide& input);
    void pushColor();

    std::array<uint32_t, 32> data_{};
    std::array<uint32_t, 32> control_{};

    // Fields of the current command.
    uint32_t shift_ = 0;      // of the results: 0 or 12
    bool isPositive_ = false; // negative results become 0
};

} // namespace emu::zn2
