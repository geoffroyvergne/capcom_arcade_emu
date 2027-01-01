#include "machines/cps1/cps1_tracer.hpp"

#include "cpu/m68k/m68k_disassembler.hpp"

#include <array>
#include <cstdarg>
#include <cstdio>
#include <string_view>

namespace emu::cps1 {
namespace {

constexpr uint32_t kAddressMask = 0xFFFFFF;

#if defined(__GNUC__)
__attribute__((format(printf, 1, 2)))
#endif
std::string
format(const char* pattern, ...) {
    std::array<char, 160> text{};
    std::va_list arguments;
    va_start(arguments, pattern);
    std::vsnprintf(text.data(), text.size(), pattern, arguments);
    va_end(arguments);
    return text.data();
}

std::string_view vectorName(uint32_t vector) {
    switch (vector) {
    case 2: return "bus error";
    case 3: return "address error";
    case 4: return "illegal instruction";
    case 5: return "divide by zero";
    case 6: return "CHK";
    case 7: return "TRAPV";
    case 8: return "privilege violation";
    case 9: return "trace";
    case 10: return "line A";
    case 11: return "line F";
    default: return vector >= 24 && vector < 32 ? "interrupt" : vector < 48 ? "TRAP" : "user";
    }
}

std::string changedRegisters(const M68000::Registers& before, const M68000::Registers& after) {
    std::string text;
    for (unsigned int i = 0; i < 8; ++i) {
        if (after.d[i] != before.d[i]) {
            text += format(" d%u=%08x", i, static_cast<unsigned int>(after.d[i]));
        }
    }
    for (unsigned int i = 0; i < 8; ++i) {
        if (after.a[i] != before.a[i]) {
            text += format(" a%u=%08x", i, static_cast<unsigned int>(after.a[i]));
        }
    }
    if (after.sr != before.sr) {
        text += format(" sr=%04x", static_cast<unsigned int>(after.sr));
    }
    return text;
}

} // namespace

Tracer::Tracer(std::ostream& output, Mode mode, const TracedBus& bus)
    : output_(output), mode_(mode), bus_(bus), visited_((kAddressMask + 1) / 2) {}

void Tracer::beginInstruction(uint64_t cycle, const M68000& cpu) {
    before_ = cpu.registers();
    line_.clear();
    accesses_.clear();
    if (cpu.isStopped() || cpu.isHalted()) {
        return;
    }
    const uint32_t pc = before_.pc & kAddressMask;
    if (mode_ == Mode::NewCode && visited_[pc / 2]) {
        return;
    }
    visited_[pc / 2] = true;

    std::string words;
    const auto readWord = [&](uint32_t address) {
        const uint16_t word = bus_.peekCode(address).value_or(0xFFFF);
        words += format("%04x ", static_cast<unsigned int>(word));
        return word;
    };
    const Disassembly instruction = disassembleM68k(pc, readWord);
    line_ = format("%10llu  %06x  %-25s %-36s", static_cast<unsigned long long>(cycle),
                   static_cast<unsigned int>(pc), words.c_str(), instruction.text.c_str());
}

void Tracer::endInstruction(const M68000& cpu) {
    const uint32_t vector = cpu.exceptionVector();
    const bool isInterrupt = vector >= 24 && vector < 32;
    if (isInterrupt) {
        // Replaced the instruction, which will be shown when it really executes.
        if (!line_.empty()) {
            visited_[(before_.pc & kAddressMask) / 2] = false;
            line_.clear();
        }
    }
    if (!line_.empty()) {
        std::string text = line_ + changedRegisters(before_, cpu.registers());
        text.erase(text.find_last_not_of(' ') + 1);
        output_ << text << '\n';
    }
    output_ << accesses_;

    if (vector != 0 && (mode_ == Mode::All || !isInterrupt || !seenInterrupts_[vector])) {
        seenInterrupts_[vector & 0xFF] = true;
        output_ << format("            * exception %u (%.*s) at %06x, handler %06x\n",
                          static_cast<unsigned int>(vector),
                          static_cast<int>(vectorName(vector).size()), vectorName(vector).data(),
                          static_cast<unsigned int>(before_.pc & kAddressMask),
                          static_cast<unsigned int>(cpu.programCounter() & kAddressMask));
    }
    if (cpu.isHalted() != isHalted_) {
        isHalted_ = cpu.isHalted();
        if (isHalted_) {
            output_ << "            * CPU halted by a double fault\n";
        }
    }
}

void Tracer::read(uint32_t address, uint16_t value, uint16_t mask, bool isMapped) {
    access(false, address, value, mask, isMapped);
}
void Tracer::write(uint32_t address, uint16_t value, uint16_t mask, bool isMapped) {
    access(true, address, value, mask, isMapped);
}

void Tracer::access(bool isWrite, uint32_t address, uint16_t value, uint16_t mask, bool isMapped) {
    value &= mask;
    const auto [last, isFirst] = lastValues_.try_emplace(address | (isWrite ? 1U : 0U), value);
    const bool isNew = isFirst || last->second != value || !line_.empty();
    last->second = value;
    if (mode_ == Mode::NewCode && !isNew) {
        return;
    }
    // Bytes are shown at their own address.
    const bool isByte = mask != 0xFFFF;
    const bool isOdd = mask == 0x00FF;
    const auto data = static_cast<unsigned int>(isByte && !isOdd ? value >> 8 : value);
    const std::string name = isMapped ? bus_.registerName(address) : "(unmapped)";
    accesses_ += format(isByte ? "            > %s %06x %s = %02x\n" : "            > %s %06x %s = %04x\n",
                        isWrite ? "write" : "read ",
                        static_cast<unsigned int>(address + (isOdd ? 1 : 0)), name.c_str(), data);
}

} // namespace emu::cps1
