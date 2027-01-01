#define SDL_MAIN_HANDLED // we provide a standard main() on every platform

#include "common/trace.hpp"
#include "frontend/application.hpp"
#include "frontend/game_library.hpp"
#include "frontend/menu.hpp"
#include "frontend/menu_screen.hpp"
#include "machines/cps1/cps1_game.hpp"
#include "machines/cps1/cps1_machine.hpp"
#include "machines/cps1/cps1_tracer.hpp"
#include "machines/cps2/cps2_game.hpp"
#include "machines/cps2/cps2_machine.hpp"
#include "machines/cps_dash/dash_machine.hpp"
#include "machines/test_pattern/test_pattern_machine.hpp"
#include "machines/zn2/zn2_game.hpp"
#include "machines/zn2/zn2_machine.hpp"

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using emu::frontend::Board;

struct UsageError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct Options {
    std::optional<uint64_t> frameLimit;
    std::string game; // empty: ask with the menu
    bool testPattern = false;
    bool listGames = false;
    bool showHelp = false;
    std::string romPath = "roms";
    std::string tracePath; // empty: no trace
    bool traceAll = false;
};

uint64_t parseCount(std::string_view text) {
    uint64_t value = 0;
    const char* end = text.data() + text.size();
    const auto [stop, error] = std::from_chars(text.data(), end, value);
    if (error != std::errc{} || stop != end) {
        throw UsageError("Not a number: " + std::string(text));
    }
    return value;
}

Options parseOptions(int argc, char* argv[]) {
    Options options;
    std::string romFile;
    bool hasRomPath = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view option = argv[i];
        const auto value = [&]() -> std::string {
            if (++i >= argc) {
                throw UsageError("Missing value for " + std::string(option));
            }
            return argv[i];
        };
        if (option == "--frames") {
            options.frameLimit = parseCount(value());
        } else if (option == "--game") {
            options.game = value();
        } else if (option == "--test-pattern") {
            options.testPattern = true;
        } else if (option == "--help") {
            options.showHelp = true;
        } else if (option == "--list") {
            options.listGames = true;
        } else if (option == "--roms") {
            options.romPath = value();
            hasRomPath = true;
        } else if (option == "--trace") {
            options.tracePath = value();
        } else if (option == "--trace-all") {
            options.traceAll = true;
        } else if (option.starts_with('-') || option.empty()) {
            throw UsageError("Unknown option " + std::string(option));
        } else if (!romFile.empty()) {
            throw UsageError("Only one ROM set can be given");
        } else {
            romFile = option;
        }
    }
    if (options.game.empty()) {
        options.game = romFile;
    } else if (!romFile.empty()) {
        // The file, with the name of its game.
        if (hasRomPath) {
            throw UsageError("--roms is not needed with a ROM set");
        }
        options.romPath = romFile;
    }
    if (options.testPattern && !options.game.empty()) {
        throw UsageError("--test-pattern cannot be used with a game");
    }
    if (options.game.empty() && !options.tracePath.empty()) {
        throw UsageError("--trace needs a game");
    }
    if (options.traceAll && options.tracePath.empty()) {
        throw UsageError("--trace-all needs --trace");
    }
    return options;
}

void printUsage(std::FILE* output, const char* program) {
    std::fprintf(output,
                 "Usage: %s [options] [ROM set]\n"
                 "  ROM set         run the game of this ZIP archive or folder\n"
                 "  --game <game>   same, or the name of a game in the folder of --roms\n"
                 "                  (default: choose from a menu)\n"
                 "  --help          show this text and the controls\n"
                 "  --list          show the names of the games\n"
                 "  --test-pattern  run a test of the video, sound and controls\n"
                 "  --roms <path>   the folder of the ROM sets (default: roms)\n"
                 "  --frames <n>    stop after n frames\n"
                 "  --trace <file>  log executed code and register accesses\n"
                 "  --trace-all     log every instruction, not only the first time\n",
                 program);
}

void printControls() {
    std::puts("Controls         Keyboard (by position on a US keyboard)  Gamepad\n"
              "  insert coin    5                                        Back, Select or -\n"
              "  start          1                                        Start or +\n"
              "  move           arrows                                   D-pad or left stick\n"
              "  buttons 1-3    A S D                                    left, top, R1\n"
              "  buttons 4-6    Z X C                                    bottom, right, R2\n"
              "  player 2       I J K L, keypad 1-6, 2 (start), 6 (coin) second gamepad\n"
              "  F3 reset, F11 full screen, F2 test menu, Esc quit\n"
              "Some games need 2 coins before they start.");
}

std::string_view boardName(Board board) {
    switch (board) {
    case Board::Cps1: return "CPS-1";
    case Board::Cps2: return "CPS-2";
    case Board::Zn2: break;
    }
    return "ZN-2";
}

void printGames() {
    for (const auto& game : emu::frontend::allGames()) {
        std::printf("%-12s %s: %s\n", std::string(game.name).c_str(),
                    std::string(boardName(game.board)).c_str(), std::string(game.title).c_str());
    }
}

// A machine, with the trace that may be attached to it.
struct Session {
    std::unique_ptr<std::ofstream> traceFile;
    std::unique_ptr<emu::cps1::Tracer> tracer;
    std::unique_ptr<emu::IMachine> machine;
};

// For any machine that accepts the CPS tracer.
template <typename Machine>
Session makeSession(std::unique_ptr<Machine> machine, const Options& options) {
    Session session;
    if (!options.tracePath.empty()) {
        if (!emu::kTraceEnabled) {
            throw std::runtime_error("This build has no tracing (EMU_ENABLE_TRACE is off)");
        }
        session.traceFile = std::make_unique<std::ofstream>(options.tracePath);
        if (!*session.traceFile) {
            throw std::runtime_error("Cannot write " + options.tracePath);
        }
        const auto mode = options.traceAll ? emu::cps1::Tracer::Mode::All
                                           : emu::cps1::Tracer::Mode::NewCode;
        session.tracer =
            std::make_unique<emu::cps1::Tracer>(*session.traceFile, mode, machine->bus());
        machine->setTracer(session.tracer.get());
    }
    session.machine = std::move(machine);
    return session;
}

// `game` is the name of a game, or the path of its ROM set.
Session loadGame(const std::string& game, const Options& options) {
    const emu::frontend::GameEntry* entry = emu::frontend::findGame(game);
    std::filesystem::path romPath = options.romPath;
    if (entry == nullptr) {
        const std::filesystem::path path(game);
        if (!path.has_parent_path() && !path.has_extension() && !std::filesystem::exists(path)) {
            throw std::runtime_error("Unknown game " + game + ". See --list.");
        }
        entry = &emu::frontend::identifyGame(path);
        romPath = path;
        std::printf("%s: %s\n", std::string(entry->name).c_str(),
                    std::string(entry->title).c_str());
    }
    if (entry->board == Board::Zn2) {
        if (!options.tracePath.empty()) {
            throw std::runtime_error("--trace only works with CPS-1 and CPS-2 games");
        }
        const auto& zn2Game = *emu::zn2::findGame(entry->name);
        Session session;
        session.machine = std::make_unique<emu::zn2::Machine>(
            zn2Game, emu::zn2::loadRoms(zn2Game, romPath));
        return session;
    }
    if (const auto* cps2Game = emu::cps2::findGame(entry->name)) {
        return makeSession(std::make_unique<emu::cps2::Machine>(
                               *cps2Game, emu::cps2::loadRoms(*cps2Game, romPath)),
                           options);
    }
    const auto& cps1Game = *emu::cps1::findGame(entry->name);
    auto roms = emu::cps1::loadRoms(cps1Game, romPath);
    if (cps1Game.board == emu::cps1::Board::QSound) {
        return makeSession(
            std::make_unique<emu::cps_dash::Machine>(cps1Game, std::move(roms)), options);
    }
    return makeSession(std::make_unique<emu::cps1::Machine>(cps1Game, std::move(roms)), options);
}

// Without the menu.
void runMachine(emu::IMachine& machine, const Options& options) {
    emu::frontend::VideoOutput video(std::string(machine.name()), machine.videoSpec());
    emu::frontend::InputManager input;
    emu::frontend::Application(machine, video, input).run(options.frameLimit);
}

// Without the variants, which are many: they can be started from the command line.
std::vector<emu::frontend::MenuEntry> menuEntries() {
    std::vector<emu::frontend::MenuEntry> entries;
    for (const auto& game : emu::frontend::allGames()) {
        if (game.parent.empty()) {
            entries.push_back(
                {boardName(game.board), game.name, game.title, true});
        }
    }
    return entries;
}

// Escape in a game comes back to the menu.
void runFromMenu(const Options& options) {
    using emu::frontend::Menu;
    const auto entries = menuEntries();
    Menu menu(entries);
    emu::frontend::VideoOutput video("", Menu::videoSpec());
    video.present(menu.draw()); // some gamepads take seconds to open
    emu::frontend::InputManager input;
    while (const auto choice = runMenu(menu, video, input, options.frameLimit)) {
        try {
            const Session session = loadGame(std::string(entries[*choice].name), options);
            const auto reason =
                emu::frontend::Application(*session.machine, video, input).run(options.frameLimit);
            if (reason != emu::frontend::StopReason::Escape) {
                return;
            }
            menu.setMessage("");
        } catch (const std::exception& error) {
            menu.setMessage(error.what());
        }
    }
}

} // namespace

int main(int argc, char* argv[]) {
    try {
        const Options options = parseOptions(argc, argv);
        if (options.listGames) {
            printGames();
            return 0;
        }
        if (options.showHelp) {
            printUsage(stdout, argv[0]);
            printControls();
            return 0;
        }
        SDL_SetMainReady();
        printControls();
        std::fflush(stdout);
        if (options.testPattern) {
            emu::TestPatternMachine machine;
            runMachine(machine, options);
        } else if (!options.game.empty()) {
            const Session session = loadGame(options.game, options);
            runMachine(*session.machine, options);
        } else {
            runFromMenu(options);
        }
    } catch (const UsageError& error) {
        std::fprintf(stderr, "%s\n", error.what());
        printUsage(stderr, argv[0]);
        return 2;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Fatal error: %s\n", error.what());
        return 1;
    }
    return 0;
}
