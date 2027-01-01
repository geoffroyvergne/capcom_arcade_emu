#include "machines/cps_dash/dash_machine.hpp"

#include "common/trace.hpp"

#include <utility>

namespace emu::cps_dash {

Machine::Machine(const cps1::Game& game, cps1::RomSet roms)
    : Machine(game, std::move(roms), decryptKabuki(roms.soundProgram, kabukiKey(game.soundKey))) {}

Machine::Machine(const cps1::Game& game, cps1::RomSet&& roms, KabukiProgram soundProgram)
    : title_(game.title), rotation_(game.rotation),
      cyclesPerLine_(uint64_t{game.cpuClockHz} * kPixelsPerLine / kPixelClockHz),
      sound_(std::move(soundProgram.data), std::move(roms.soundSamples),
             std::move(soundProgram.instructions)),
      bus_(game, std::move(roms.program), std::move(roms.soundProgram), sound_),
      ppu_(game, roms.graphics, bus_.main().video()), cpu_(bus_) {
    bus_.main().video().setPaletteBaseWritten([this] { ppu_.copyPalette(); });
    cpu_.setInterruptAcknowledge([this](uint32_t level) {
        cpu_.setInterruptLevel(0); // the acknowledge cycle releases the line
        return M68000::autovector(level);
    });
    reset();
}

VideoSpec Machine::videoSpec() const {
    return {cps1::Ppu::kWidth, cps1::Ppu::kHeight,
            static_cast<double>(kPixelClockHz) / (uint64_t{kPixelsPerLine} * kLinesPerFrame),
            rotation_};
}

void Machine::reset() {
    sound_.reset();
    sound_.setCpuReset(false);
    bus_.reset();
    ppu_.reset();
    cpu_.setInterruptLevel(0);
    cpu_.reset();
    cpuCycles_ = 0;
    lineCycles_ = 0;
}

void Machine::runFrame(const InputState& input) {
    bus_.main().setInputs(input);
    sound_.clearSamples();
    for (uint32_t line = 0; line < kLinesPerFrame; ++line) {
        if (line == kVBlankLine) {
            ppu_.renderFrame();
            ppu_.latchSprites();
            cpu_.setInterruptLevel(kVBlankInterruptLevel);
        }
        lineCycles_ += cyclesPerLine_;
        // The last instruction may end late; the next line is then shorter.
        while (cpuCycles_ < lineCycles_) {
            EMU_TRACE(tracer_, beginInstruction(cpuCycles_, cpu_));
            cpuCycles_ += cpu_.step();
            EMU_TRACE(tracer_, endInstruction(cpu_));
        }
        sound_.run(cps2::SoundBoard::kClockHz / kPixelClockHz * kPixelsPerLine);
    }
}

void Machine::setTracer(cps1::Tracer* tracer) {
    tracer_ = tracer;
    bus_.setTracer(tracer);
}

} // namespace emu::cps_dash
