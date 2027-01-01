// Runs the SingleStepTests Z80 vectors (https://github.com/SingleStepTests/z80): 1000
// random cases per opcode, checking registers (with WZ and Q), memory, I/O, the order of
// bus accesses and cycle counts. They are large, so this is opt-in: configure with
// -DEMU_Z80_VECTORS_DIR=<clone>/v1.

#include "cpu/z80/z80.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace emu {
namespace {

namespace fs = std::filesystem;

struct Access {
    char kind; // r, w: memory; i, o: ports
    uint16_t address;
    uint8_t written; // 0 for reads

    bool operator==(const Access&) const = default;
};

using Memory = std::vector<std::pair<uint16_t, uint8_t>>;

struct State {
    Z80::Registers registers;
    Memory memory;
};

struct Vector {
    std::string name;
    State initial;
    State expected;
    std::vector<Access> accesses;
    std::deque<uint8_t> portInput;
    uint32_t cycles = 0;
};

// Just enough JSON for these files: no escapes, fractions or negative numbers.
class Reader {
public:
    explicit Reader(const fs::path& path) {
        std::ifstream stream(path, std::ios::binary);
        text_.assign(std::istreambuf_iterator<char>(stream), {});
        expect('[');
    }

    bool next(Vector& vector) {
        if (accept(']')) {
            return false;
        }
        accept(',');
        vector = {};
        object([&](std::string_view key) {
            if (key == "name") {
                vector.name = string();
            } else if (key == "initial") {
                state(vector.initial);
            } else if (key == "final") {
                state(vector.expected);
            } else if (key == "cycles") {
                array([&] { cycle(vector); });
            } else if (key == "ports") {
                array([&] { port(vector); });
            } else {
                throw std::runtime_error("Unexpected key");
            }
        });
        return true;
    }

private:
    void skipSpace() {
        while (position_ < text_.size() &&
               std::isspace(static_cast<unsigned char>(text_[position_])) != 0) {
            ++position_;
        }
    }
    char peek() {
        skipSpace();
        if (position_ >= text_.size()) {
            throw std::runtime_error("Truncated vector file");
        }
        return text_[position_];
    }
    bool accept(char c) {
        if (peek() != c) {
            return false;
        }
        ++position_;
        return true;
    }
    void expect(char c) {
        if (!accept(c)) {
            throw std::runtime_error("Unexpected vector file format");
        }
    }
    std::string_view string() {
        expect('"');
        const std::size_t end = text_.find('"', position_);
        const std::string_view result =
            std::string_view(text_).substr(position_, end - position_);
        position_ = end + 1;
        return result;
    }
    uint32_t number() { // null reads as 0
        if (peek() == 'n') {
            position_ += std::strlen("null");
            return 0;
        }
        if (std::isdigit(static_cast<unsigned char>(peek())) == 0) {
            throw std::runtime_error("Expected a number");
        }
        uint32_t value = 0;
        while (std::isdigit(static_cast<unsigned char>(text_[position_])) != 0) {
            value = value * 10 + static_cast<uint32_t>(text_[position_++] - '0');
        }
        return value;
    }
    uint8_t byte() { return static_cast<uint8_t>(number()); }
    uint16_t word() { return static_cast<uint16_t>(number()); }

    template <typename F>
    void object(F&& member) {
        expect('{');
        while (!accept('}')) {
            accept(',');
            const std::string_view key = string();
            expect(':');
            member(key);
        }
    }
    template <typename F>
    void array(F&& element) {
        expect('[');
        while (!accept(']')) {
            accept(',');
            element();
        }
    }

    void state(State& state) {
        Z80::Registers& r = state.registers;
        object([&](std::string_view key) {
            const std::pair<std::string_view, uint8_t*> bytes[] = {
                {"a", &r.a}, {"b", &r.b}, {"c", &r.c}, {"d", &r.d}, {"e", &r.e}, {"f", &r.f},
                {"h", &r.h}, {"l", &r.l}, {"i", &r.i}, {"r", &r.r}, {"q", &r.q},
                {"im", &r.interruptMode}};
            const std::pair<std::string_view, uint16_t*> words[] = {
                {"pc", &r.pc},      {"sp", &r.sp},      {"ix", &r.ix},
                {"iy", &r.iy},      {"wz", &r.wz},      {"af_", &r.afAlt},
                {"bc_", &r.bcAlt},  {"de_", &r.deAlt},  {"hl_", &r.hlAlt}};
            for (const auto& [name, target] : bytes) {
                if (name == key) {
                    *target = byte();
                    return;
                }
            }
            for (const auto& [name, target] : words) {
                if (name == key) {
                    *target = word();
                    return;
                }
            }
            if (key == "iff1") {
                r.iff1 = number() != 0;
            } else if (key == "iff2") {
                r.iff2 = number() != 0;
            } else if (key == "ram") {
                array([&] {
                    expect('[');
                    const uint16_t address = word();
                    expect(',');
                    state.memory.emplace_back(address, byte());
                    expect(']');
                });
            } else if (key == "ei" || key == "p") {
                number(); // only matter if an interrupt follows
            } else {
                throw std::runtime_error("Unexpected register");
            }
        });
    }

    void cycle(Vector& vector) { // one T-state: [address, data, pins]
        ++vector.cycles;
        expect('[');
        const uint16_t address = word();
        expect(',');
        const uint8_t data = byte();
        expect(',');
        const std::string_view pins = string();
        expect(']');
        const bool isPort = pins.at(3) == 'i';
        if (pins.at(0) == 'r') {
            vector.accesses.push_back({isPort ? 'i' : 'r', address, 0});
        } else if (pins.at(1) == 'w') {
            vector.accesses.push_back({isPort ? 'o' : 'w', address, data});
        }
    }

    void port(Vector& vector) { // [port, data, "r" or "w"]
        expect('[');
        number();
        expect(',');
        const uint8_t data = byte();
        expect(',');
        if (string() == "r") {
            vector.portInput.push_back(data);
        }
        expect(']');
    }

    std::string text_;
    std::size_t position_ = 0;
};

// Memory and I/O space sharing one access log.
class Recorder {
public:
    class Bus final : public IBus {
    public:
        Bus(Recorder& owner, bool isPort) : owner_(owner), isPort_(isPort) {}
        uint8_t read8(uint32_t address) override { return owner_.read(address, isPort_); }
        void write8(uint32_t address, uint8_t value) override {
            owner_.write(address, value, isPort_);
        }
        uint16_t read16(uint32_t) override { throw std::logic_error("8-bit bus"); }
        uint32_t read32(uint32_t) override { throw std::logic_error("8-bit bus"); }
        void write16(uint32_t, uint16_t) override { throw std::logic_error("8-bit bus"); }
        void write32(uint32_t, uint32_t) override { throw std::logic_error("8-bit bus"); }

    private:
        Recorder& owner_;
        bool isPort_;
    };

    Bus memoryBus{*this, false};
    Bus portBus{*this, true};
    std::vector<uint8_t> memory = std::vector<uint8_t>(0x10000);
    std::vector<Access> accesses;
    std::deque<uint8_t> portInput;

private:
    uint8_t read(uint32_t address, bool isPort) {
        accesses.push_back({isPort ? 'i' : 'r', static_cast<uint16_t>(address), 0});
        if (!isPort) {
            return memory.at(address);
        }
        if (portInput.empty()) {
            return 0;
        }
        const uint8_t value = portInput.front();
        portInput.pop_front();
        return value;
    }
    void write(uint32_t address, uint8_t value, bool isPort) {
        accesses.push_back({isPort ? 'o' : 'w', static_cast<uint16_t>(address), value});
        if (!isPort) {
            memory.at(address) = value;
        }
    }
};

std::string describe(const Z80::Registers& r) {
    std::ostringstream out;
    out << std::hex << "af " << r.af() << " bc " << r.bc() << " de " << r.de() << " hl " << r.hl()
        << " alt " << r.afAlt << ' ' << r.bcAlt << ' ' << r.deAlt << ' ' << r.hlAlt << " ix "
        << r.ix << " iy " << r.iy << " sp " << r.sp << " pc " << r.pc << " i " << int{r.i} << " r "
        << int{r.r} << " wz " << r.wz << " q " << int{r.q} << " iff " << r.iff1 << r.iff2 << " im "
        << int{r.interruptMode};
    return out.str();
}

std::string describe(const std::vector<Access>& accesses) {
    std::ostringstream out;
    out << std::hex;
    for (const Access& access : accesses) {
        out << ' ' << access.kind << ':' << access.address << '=' << int{access.written};
    }
    return out.str();
}

// Returns a description of the differences, or an empty string.
std::string run(const Vector& vector, Recorder& recorder) {
    for (const auto& [address, value] : vector.initial.memory) {
        recorder.memory[address] = value;
    }
    recorder.accesses.clear();
    recorder.portInput = vector.portInput;
    Z80 cpu(recorder.memoryBus, recorder.portBus);
    cpu.setRegisters(vector.initial.registers);
    const uint32_t cycles = cpu.step();

    std::ostringstream out;
    if (cpu.registers() != vector.expected.registers) {
        out << "\n  initial   " << describe(vector.initial.registers) << "\n  registers "
            << describe(cpu.registers()) << "\n  expected  "
            << describe(vector.expected.registers);
    }
    for (const auto& [address, value] : vector.expected.memory) {
        if (recorder.memory[address] != value) {
            out << "\n  memory " << std::hex << address << ": " << int{recorder.memory[address]}
                << " expected " << int{value} << std::dec;
        }
    }
    if (recorder.accesses != vector.accesses) {
        out << "\n  bus     " << describe(recorder.accesses) << "\n  expected"
            << describe(vector.accesses);
    }
    if (cycles != vector.cycles) {
        out << "\n  cycles " << cycles << " expected " << vector.cycles;
    }

    // Leave the memory clean for the next vector.
    for (const Access& access : recorder.accesses) {
        recorder.memory[access.address] = 0;
    }
    for (const auto& [address, value] : vector.initial.memory) {
        recorder.memory[address] = 0;
    }
    return out.str();
}

std::string prefixOf(const fs::path& path) {
    const std::string name = path.filename().string();
    if (name.starts_with("dd cb") || name.starts_with("fd cb")) {
        return name.substr(0, 5);
    }
    return name.find(' ') == std::string::npos ? "main" : name.substr(0, 2);
}

// One test per prefix and half of the opcode range, to share the load between ctest jobs.
class Z80Conformance : public ::testing::TestWithParam<std::tuple<const char*, int>> {};

TEST_P(Z80Conformance, MatchesVectors) {
    constexpr uint32_t kReportedFiles = 10;
    const auto [prefix, half] = GetParam();
    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(EMU_Z80_VECTORS_DIR)) {
        if (entry.path().extension() == ".json" && prefixOf(entry.path()) == prefix) {
            files.push_back(entry.path());
        }
    }
    std::ranges::sort(files);
    ASSERT_FALSE(files.empty());

    Recorder recorder;
    Vector vector;
    uint32_t failedFiles = 0;
    for (std::size_t i = static_cast<std::size_t>(half); i < files.size(); i += 2) {
        Reader reader(files[i]);
        uint32_t total = 0;
        uint32_t failures = 0;
        std::string first;
        while (reader.next(vector)) {
            ++total;
            const std::string difference = run(vector, recorder);
            if (!difference.empty() && failures++ == 0) {
                first = vector.name + difference;
            }
        }
        EXPECT_GT(total, 0U);
        if (failures != 0 && ++failedFiles <= kReportedFiles) {
            ADD_FAILURE() << files[i].filename() << ": " << failures << " of " << total
                          << " failed, first " << first;
        }
    }
    EXPECT_EQ(failedFiles, 0U);
}

INSTANTIATE_TEST_SUITE_P(
    , Z80Conformance,
    ::testing::Combine(::testing::Values("main", "cb", "ed", "dd", "fd", "dd cb", "fd cb"),
                       ::testing::Values(0, 1)),
    [](const auto& info) {
        std::string name = std::get<0>(info.param);
        std::ranges::replace(name, ' ', '_');
        return name + (std::get<1>(info.param) == 0 ? "_even" : "_odd");
    });

} // namespace
} // namespace emu
