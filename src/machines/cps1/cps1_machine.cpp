#include "machines/cps1/cps1_machine.hpp"

#include "common/trace.hpp"

#include <utility>

namespace emu::cps1 {

Machine::Machine(const Game& game, RomSet roms)
    : game_(game), bus_(game, std::move(roms.program)),
      ppu_(game, roms.graphics, bus_.video()), cpu_(bus_),
      sound_(std::move(roms.soundProgram), std::move(roms.soundSamples), bus_) {
    bus_.video().setPaletteBaseWritten([this] { ppu_.copyPalette(); });
    cpu_.setInterruptAcknowledge([this](uint32_t level) {
        cpu_.setInterruptLevel(0); // the acknowledge cycle releases the line
        return M68000::autovector(level);
    });
    reset();
}

VideoSpec Machine::videoSpec() const {
    return {kWidth, kHeight, static_cast<double>(kPixelClockHz) / kPixelsPerFrame,
            game_.rotation};
}

void Machine::reset() {
    bus_.reset();
    ppu_.reset();
    sound_.reset();
    cpu_.setInterruptLevel(0);
    cpu_.reset();
    cpuCycles_ = 0;
    lineCycles_ = 0;
    soundRemainder_ = 0;
}

void Machine::runFrame(const InputState& input) {
    bus_.setInputs(input);
    sound_.clearSamples();

    // 640 cycles at 10 MHz, 768 at 12 MHz.
    const uint64_t cyclesPerLine = uint64_t{game_.cpuClockHz} * kPixelsPerLine / kPixelClockHz;
    for (uint32_t line = 0; line < kLinesPerFrame; ++line) {
        if (line == kVBlankLine) {
            // The visible lines are over. Games change registers and graphics RAM in the
            // interrupt handler, so the whole picture can be drawn from the current state.
            ppu_.renderFrame();
            ppu_.latchSprites();
            cpu_.setInterruptLevel(kVBlankInterruptLevel);
        }
        lineCycles_ += cyclesPerLine;
        runCpuUntil(lineCycles_);

        soundRemainder_ += uint64_t{Sound::kClockHz} * kPixelsPerLine; // about 229.1 cycles
        sound_.run(static_cast<uint32_t>(soundRemainder_ / kPixelClockHz));
        soundRemainder_ %= kPixelClockHz;
    }
}

void Machine::runCpuUntil(uint64_t cycle) {
    // The last instruction may end late; the next line is then shorter.
    while (cpuCycles_ < cycle) {
        EMU_TRACE(tracer_, beginInstruction(cpuCycles_, cpu_));
        cpuCycles_ += cpu_.step();
        EMU_TRACE(tracer_, endInstruction(cpu_));
    }
}

void Machine::setTracer(Tracer* tracer) {
    tracer_ = tracer;
    bus_.setTracer(tracer);
}

} // namespace emu::cps1
