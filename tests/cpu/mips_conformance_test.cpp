// Runs the SingleStepTests R3000 vectors (https://github.com/SingleStepTests/r3000): 1000
// random cases per instruction, checking registers, delay slots, exceptions and memory.
// Opt-in: configure with -DEMU_MIPS_VECTORS_DIR=<clone>/v1.

#include "cpu/mips_r3000a/mips_r3000a.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace emu {
namespace {

namespace fs = std::filesystem;
using Bytes = std::map<uint32_t, uint8_t>;

constexpr uint32_t physical(uint32_t address) {
    return address >= 0x80000000 && address < 0xC0000000 ? address & 0x1FFFFFFF : address;
}

struct Vector {
    std::string name;
    R3000A::Registers initial;
    R3000A::Registers expected;
    Bytes input;
    Bytes written;
};

class Reader {
public:
    explicit Reader(const fs::path& path) {
        std::ifstream stream(path, std::ios::binary);
        bytes_.assign(std::istreambuf_iterator<char>(stream), {});
    }

    uint32_t word() {
        uint32_t value = 0;
        for (uint32_t i = 0; i < 4; ++i) {
            value |= uint32_t{static_cast<uint8_t>(bytes_.at(at_++))} << (i * 8);
        }
        return value;
    }

    Vector vector() {
        constexpr std::size_t kNameSize = 51; // the first byte is the length
        Vector result;
        const auto length = static_cast<uint8_t>(bytes_.at(at_));
        result.name.assign(&bytes_.at(at_ + 1), length);
        at_ += kNameSize;
        word(); // opcode, also in the list of accesses
        word();
        result.initial = registers();
        result.expected = registers();
        const uint32_t count = word();
        for (uint32_t i = 0; i < count; ++i) {
            access(result);
        }
        return result;
    }

    bool atEnd() const { return at_ == bytes_.size(); }

private:
    R3000A::Registers registers() {
        R3000A::Registers r;
        std::ranges::generate(r.gpr, [this] { return word(); });
        r.hi = word();
        r.lo = word();
        r.epc = word();
        r.targetAddress = word();
        r.cause = word();
        r.pc = word();
        r.branch.target = word();
        r.branch.isPending = word() != 0;
        r.branch.isTaken = word() != 0;
        const uint32_t number = word();
        r.load.value = word();
        r.load.number = number < 32 ? number : 0;
        if (r.load.number == 0) {
            r.load.value = 0;
        }
        return r;
    }

    void access(Vector& vector) {
        constexpr uint32_t kWrite = 2;
        const uint32_t value = word();
        word();
        const uint32_t kind = word();
        const uint32_t address = word();
        word();
        const uint32_t size = word();
        if (kind == 0) {
            return;
        }
        for (uint32_t i = 0; i < size; ++i) {
            (kind == kWrite ? vector.written : vector.input)[physical(address) + i] =
                static_cast<uint8_t>(value >> (i * 8));
        }
    }

    std::string bytes_;
    std::size_t at_ = 0;
};

class VectorBus final : public IBus {
public:
    uint8_t read8(uint32_t address) override {
        const auto found = input.find(address);
        return found == input.end() ? uint8_t{0} : found->second;
    }
    uint16_t read16(uint32_t address) override {
        return static_cast<uint16_t>(read8(address) | (read8(address + 1) << 8));
    }
    uint32_t read32(uint32_t address) override {
        return read16(address) | (uint32_t{read16(address + 2)} << 16);
    }
    void write8(uint32_t address, uint8_t value) override { written[address] = value; }
    void write16(uint32_t address, uint16_t value) override {
        write8(address, static_cast<uint8_t>(value));
        write8(address + 1, static_cast<uint8_t>(value >> 8));
    }
    void write32(uint32_t address, uint32_t value) override {
        write16(address, static_cast<uint16_t>(value));
        write16(address + 2, static_cast<uint16_t>(value >> 16));
    }

    Bytes input;
    Bytes written;
};

std::string describe(const R3000A::Registers& r) {
    std::string text;
    const auto add = [&text](const std::string& name, uint32_t value) {
        constexpr char kDigits[] = "0123456789abcdef";
        text += " " + name + "=";
        for (uint32_t i = 0; i < 8; ++i) {
            text += kDigits[(value >> (28 - i * 4)) & 0xF];
        }
    };
    for (std::size_t i = 0; i < r.gpr.size(); ++i) {
        add("r" + std::to_string(i), r.gpr[i]);
    }
    add("hi", r.hi), add("lo", r.lo), add("pc", r.pc);
    add("epc", r.epc), add("tar", r.targetAddress), add("cause", r.cause);
    add("slot", r.branch.isPending), add("taken", r.branch.isTaken);
    add("to", r.branch.isTaken ? r.branch.target : 0);
    add("load", r.load.number), add("value", r.load.value);
    return text;
}

class MipsConformance : public ::testing::TestWithParam<fs::path> {};

TEST_P(MipsConformance, MatchesVectors) {
    Reader reader(GetParam());
    const uint32_t count = reader.word();
    ASSERT_GT(count, 0U);
    for (uint32_t i = 0; i < count; ++i) {
        const Vector vector = reader.vector();
        VectorBus bus;
        bus.input = vector.input;
        R3000A cpu(bus);
        cpu.setInterruptLevel(vector.initial.cause & R3000A::kHardwareInterrupt);
        cpu.setRegisters(vector.initial);
        cpu.step();
        ASSERT_EQ(describe(cpu.registers()), describe(vector.expected)) << vector.name;
        ASSERT_EQ(bus.written, vector.written) << vector.name;
    }
    EXPECT_TRUE(reader.atEnd());
}

std::vector<fs::path> vectorFiles() {
    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(EMU_MIPS_VECTORS_DIR)) {
        if (entry.path().extension() == ".bin") {
            files.push_back(entry.path());
        }
    }
    std::ranges::sort(files);
    if (files.empty()) {
        throw std::runtime_error("No vectors in " EMU_MIPS_VECTORS_DIR);
    }
    return files;
}

INSTANTIATE_TEST_SUITE_P(Vectors, MipsConformance, ::testing::ValuesIn(vectorFiles()),
                         [](const auto& info) {
                             return info.param.stem().stem().string();
                         });

} // namespace
} // namespace emu
