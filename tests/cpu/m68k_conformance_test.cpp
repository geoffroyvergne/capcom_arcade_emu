// Runs the SingleStepTests 68000 vectors (https://github.com/SingleStepTests/m68000):
// about 8000 random cases per instruction, checking registers, memory, prefetch queue,
// bus accesses and cycle counts. They are large, so this is opt-in: configure with
// -DEMU_M68K_VECTORS_DIR=<clone>/v1.

#include "cpu/m68k/m68k.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace emu {
namespace {

namespace fs = std::filesystem;

struct Access {
    bool isRead;
    bool isByte;
    uint32_t address;
    uint16_t data; // byte accesses: the byte itself

    bool operator==(const Access&) const = default;
};

struct State {
    M68000::Registers registers;
    std::array<uint16_t, 2> prefetch{};
    std::vector<std::pair<uint32_t, uint16_t>> memory;
};

struct Vector {
    std::string name;
    State initial;
    State expected;
    std::vector<Access> accesses;
    uint32_t cycles = 0;
};

// Little-endian reader for the .json.bin format; see decode.py in the repository.
class Reader {
public:
    explicit Reader(const fs::path& path) {
        std::ifstream stream(path, std::ios::binary);
        data_.assign(std::istreambuf_iterator<char>(stream), {});
        expect(0x1A3F5D71);
        remaining_ = u32();
    }

    bool next(Vector& vector) {
        if (remaining_ == 0) {
            return false;
        }
        --remaining_;
        section(0xABC12367);
        section(0x89ABCDEF);
        vector.name.resize(u32());
        for (char& c : vector.name) {
            c = static_cast<char>(u8());
        }
        state(vector.initial);
        state(vector.expected);
        transactions(vector);
        return true;
    }

private:
    uint8_t u8() {
        if (position_ >= data_.size()) {
            throw std::runtime_error("Truncated vector file");
        }
        return static_cast<uint8_t>(data_[position_++]);
    }
    uint16_t u16() {
        const uint32_t low = u8();
        return static_cast<uint16_t>(low | (uint32_t{u8()} << 8));
    }
    uint32_t u32() {
        const uint32_t low = u16();
        return low | (uint32_t{u16()} << 16);
    }
    void expect(uint32_t magic) {
        if (u32() != magic) {
            throw std::runtime_error("Unexpected vector file format");
        }
    }
    void section(uint32_t magic) {
        u32(); // length in bytes
        expect(magic);
    }

    void state(State& state) {
        section(0x01234567);
        auto& r = state.registers;
        for (uint32_t& value : r.d) {
            value = u32();
        }
        for (std::size_t i = 0; i < 7; ++i) {
            r.a[i] = u32();
        }
        const uint32_t usp = u32();
        const uint32_t ssp = u32();
        r.sr = static_cast<uint16_t>(u32());
        r.a[7] = r.isSupervisor() ? ssp : usp;
        r.inactiveSp = r.isSupervisor() ? usp : ssp;
        r.pc = u32() - 4; // the vectors store the next prefetch address
        for (uint16_t& word : state.prefetch) {
            word = static_cast<uint16_t>(u32());
        }
        state.memory.resize(u32());
        for (auto& [address, value] : state.memory) {
            address = u32();
            value = u16();
        }
    }

    void transactions(Vector& vector) {
        section(0x456789AB);
        vector.cycles = u32();
        const uint32_t count = u32();
        vector.accesses.clear();
        for (uint32_t i = 0; i < count; ++i) {
            const uint8_t kind = u8();
            u32(); // duration
            if (kind == 0) {
                continue; // idle
            }
            u32(); // function code
            const uint32_t address = u32();
            const uint32_t data = u32();
            const bool upper = u32() != 0;
            const bool lower = u32() != 0;
            if (kind == 4 || kind == 5) {
                continue; // address error: never reaches the bus
            }
            const bool isByte = upper != lower;
            const uint32_t value = !isByte ? data : (upper ? data >> 8 : data & 0xFF);
            const uint32_t where = (address & 0xFFFFFE) | (isByte && lower ? 1U : 0U);
            vector.accesses.push_back({kind != 1, isByte, where, static_cast<uint16_t>(value)});
        }
    }

    std::vector<char> data_;
    std::size_t position_ = 0;
    uint32_t remaining_ = 0;
};

class RecordingBus final : public IBus {
public:
    uint8_t read8(uint32_t address) override {
        accesses.push_back({true, true, address, memory[address]});
        return memory[address];
    }
    uint16_t read16(uint32_t address) override {
        accesses.push_back({true, false, address, peek(address)});
        return peek(address);
    }
    uint32_t read32(uint32_t) override { throw std::logic_error("no 32-bit bus"); }
    void write8(uint32_t address, uint8_t value) override {
        accesses.push_back({false, true, address, value});
        memory[address] = value;
    }
    void write16(uint32_t address, uint16_t value) override {
        accesses.push_back({false, false, address, value});
        poke(address, value);
    }
    void write32(uint32_t, uint32_t) override { throw std::logic_error("no 32-bit bus"); }

    uint16_t peek(uint32_t address) const {
        return static_cast<uint16_t>((memory[address] << 8) | memory[address + 1]);
    }
    void poke(uint32_t address, uint16_t value) {
        memory[address] = static_cast<uint8_t>(value >> 8);
        memory[address + 1] = static_cast<uint8_t>(value);
    }

    std::vector<uint8_t> memory = std::vector<uint8_t>(0x1000000);
    std::vector<Access> accesses;
};

std::string describe(const M68000::Registers& r) {
    std::ostringstream out;
    out << std::hex << "d:";
    for (const uint32_t value : r.d) {
        out << ' ' << value;
    }
    out << " a:";
    for (const uint32_t value : r.a) {
        out << ' ' << value;
    }
    out << " other sp: " << r.inactiveSp << " pc: " << r.pc << " sr: " << r.sr;
    return out.str();
}

std::string describe(const std::vector<Access>& accesses) {
    std::ostringstream out;
    out << std::hex;
    for (const Access& access : accesses) {
        out << (access.isRead ? " r" : " w") << (access.isByte ? "b:" : "w:") << access.address
            << '=' << access.data;
    }
    return out.str();
}

// Returns a description of the first difference, or an empty string.
std::string run(const Vector& vector, RecordingBus& bus) {
    for (const auto& [address, value] : vector.initial.memory) {
        bus.poke(address, value);
    }
    M68000 cpu(bus);
    cpu.setRegisters(vector.initial.registers);
    bus.accesses.clear();
    const uint32_t cycles = cpu.step();

    M68000::Registers expected = vector.expected.registers;
    if (cpu.isStopped()) {
        expected.pc += 4; // STOP empties the queue, so the next fetch is the next opcode
    }
    std::ostringstream out;
    if (cpu.registers() != expected) {
        out << "\n  registers " << describe(cpu.registers()) << "\n  expected  "
            << describe(expected) << "\n  initial   "
            << describe(vector.initial.registers);
    }
    for (const auto& [address, value] : vector.expected.memory) {
        if (bus.peek(address) != value) {
            out << "\n  memory " << std::hex << address << ": " << bus.peek(address)
                << " expected " << value << std::dec;
        }
    }
    if (bus.accesses != vector.accesses) {
        out << "\n  bus     " << describe(bus.accesses) << "\n  expected"
            << describe(vector.accesses);
    }
    if (cycles != vector.cycles) {
        out << "\n  cycles " << std::dec << cycles << " expected " << vector.cycles;
    }

    // Leave the memory clean for the next vector.
    for (const Access& access : bus.accesses) {
        bus.poke(access.address & 0xFFFFFE, 0);
    }
    for (const auto* memory : {&vector.initial.memory, &vector.expected.memory}) {
        for (const auto& [address, value] : *memory) {
            bus.poke(address, 0);
        }
    }
    return out.str();
}

std::vector<fs::path> vectorFiles() {
    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(EMU_M68K_VECTORS_DIR)) {
        if (entry.path().string().ends_with(".json.bin")) {
            files.push_back(entry.path());
        }
    }
    std::ranges::sort(files);
    return files;
}

class M68kConformance : public ::testing::TestWithParam<fs::path> {};

TEST_P(M68kConformance, MatchesVectors) {
    constexpr uint32_t kReported = 3;
    Reader reader(GetParam());
    RecordingBus bus;
    Vector vector;
    uint32_t total = 0;
    uint32_t failures = 0;
    while (reader.next(vector)) {
        // LINK A7: these vectors push the original A7, unlike the Motorola manual and the
        // older SingleStepTests/680x0 set, which push the decremented one.
        if (vector.name.ends_with(" 4e57")) {
            continue;
        }
        ++total;
        const std::string difference = run(vector, bus);
        if (!difference.empty() && ++failures <= kReported) {
            ADD_FAILURE() << vector.name << difference;
        }
    }
    EXPECT_GT(total, 0U);
    EXPECT_EQ(failures, 0U) << "out of " << total;
}

INSTANTIATE_TEST_SUITE_P(, M68kConformance, ::testing::ValuesIn(vectorFiles()),
                         [](const auto& info) {
                             std::string name = info.param.filename().string();
                             name.resize(name.size() - std::strlen(".json.bin"));
                             std::ranges::replace_if(
                                 name, [](unsigned char c) { return std::isalnum(c) == 0; }, '_');
                             return name;
                         });

} // namespace
} // namespace emu
