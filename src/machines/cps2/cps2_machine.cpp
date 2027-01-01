#include "machines/cps2/cps2_machine.hpp"

#include "common/trace.hpp"

#include <algorithm>
#include <utility>

namespace emu::cps2 {

Machine::Machine(const Game& game, RomSet roms)
    : title_(game.title), rotation_(game.rotation),
      sound_(std::move(roms.soundProgram), std::move(roms.soundSamples)),
      bus_(game.controls, std::move(roms.program), std::move(roms.instructions), sound_,
           game.isPhoenix),
      ppu_(roms.graphics, bus_), cpu_(bus_) {
    bus_.video().setPaletteBaseWritten([this] { ppu_.copyPalette(); });
    bus_.setBeamColumn([this] {
        // Position at the start of the current instruction, which can be in the line after.
        const uint64_t pixels = (cpuCycles_ - std::min(cpuCycles_, lineStart_)) / kCyclesPerPixel;
        return static_cast<uint32_t>(pixels % kPixelsPerLine);
    });
    cpu_.setInterruptAcknowledge([this](uint32_t level) {
        interrupts_ = 0; // the acknowledge cycle releases both sources
        cpu_.setInterruptLevel(0);
        return M68000::autovector(level);
    });
    reset();
}

VideoSpec Machine::videoSpec() const {
    return {kWidth, kHeight,
            static_cast<double>(kPixelClockHz) / (uint64_t{kPixelsPerLine} * kLinesPerFrame),
            rotation_};
}

void Machine::reset() {
    sound_.reset();
    bus_.reset();
    ppu_.reset();
    interrupts_ = 0;
    cpu_.setInterruptLevel(0);
    cpu_.reset();
    cpuCycles_ = 0;
    lineStart_ = 0;
}

void Machine::runFrame(const InputState& input) {
    bus_.setInputs(input);
    sound_.clearSamples();
    for (uint32_t line = 0; line < kLinesPerFrame; ++line) {
        const bool hasRasterInterrupt = bus_.raster().beginLine(line);
        if (line == kVBlankLine) {
            ppu_.finishFrame();
            requestInterrupt(kVBlankInterrupt);
        }
        if (hasRasterInterrupt) {
            runCpuUntil(lineStart_ + bus_.raster().interruptColumn() * kCyclesPerPixel);
            // The changes made by the handler are visible from the next line.
            if (line >= Ppu::kFirstLine && line < kVBlankLine) {
                ppu_.renderUntil(line - Ppu::kFirstLine + 1);
            }
            requestInterrupt(kRasterInterrupt);
        }
        runCpuUntil(lineStart_ + kCyclesPerLine);
        lineStart_ += kCyclesPerLine;
        sound_.run(SoundBoard::kClockHz / kPixelClockHz * kPixelsPerLine);
    }
}

void Machine::requestInterrupt(uint32_t source) {
    interrupts_ |= source;
    cpu_.setInterruptLevel(interrupts_);
}

void Machine::runCpuUntil(uint64_t cycle) {
    // The last instruction may end late; the next slice is then shorter.
    while (cpuCycles_ < cycle) {
        EMU_TRACE(tracer_, beginInstruction(cpuCycles_, cpu_));
        cpuCycles_ += cpu_.step();
        EMU_TRACE(tracer_, endInstruction(cpu_));
    }
}

void Machine::setTracer(cps1::Tracer* tracer) {
    tracer_ = tracer;
    bus_.setTracer(tracer);
}

} // namespace emu::cps2
