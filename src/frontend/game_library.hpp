#pragma once

#include "common/rom_loader.hpp"

#include <filesystem>
#include <span>
#include <string_view>
#include <vector>

namespace emu::frontend {

enum class Board { Cps1, Cps2, Zn2 };

// A game that the emulator knows, whatever its board.
struct GameEntry {
    Board board = Board::Cps1;
    std::string_view name; // MAME set name
    std::string_view parent; // original game of a variant, or empty
    std::string_view title;
    std::vector<RomId> files; // sorted, without the ones of the main board
};

std::span<const GameEntry> allGames();
const GameEntry* findGame(std::string_view name); // null if unknown

// Recognizes the game in a ZIP archive or a folder from the content of its files, or else from
// its name. If no game is complete, returns the closest one. Throws std::runtime_error if the
// file is not a ROM set of a known game.
const GameEntry& identifyGame(const std::filesystem::path& path);

} // namespace emu::frontend
