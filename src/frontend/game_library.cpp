#include "frontend/game_library.hpp"

#include "machines/cps1/cps1_game.hpp"
#include "machines/cps2/cps2_game.hpp"
#include "machines/zn2/zn2_game.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <initializer_list>
#include <stdexcept>
#include <string>

namespace emu::frontend {
namespace {

std::vector<RomId> sortedIds(std::vector<RomId> ids) {
    std::ranges::sort(ids);
    const auto repeated = std::ranges::unique(ids);
    ids.erase(repeated.begin(), repeated.end());
    return ids;
}

std::vector<RomId> filesOf(std::initializer_list<const RomRegion*> regions) {
    std::vector<RomId> ids;
    for (const RomRegion* region : regions) {
        for (const RomFile& file : region->files) {
            ids.push_back({file.size, file.crc32});
        }
    }
    return sortedIds(std::move(ids));
}

std::vector<GameEntry> makeList() {
    std::vector<GameEntry> list;
    for (const auto& game : cps1::games()) {
        list.push_back({Board::Cps1, game.name, game.parent, game.title,
                        filesOf({&game.program, &game.graphics, &game.soundProgram,
                                 &game.soundSamples})});
    }
    for (const auto& game : cps2::games()) {
        list.push_back({Board::Cps2, game.name, game.parent, game.title,
                        filesOf({&game.program, &game.key, &game.graphics, &game.soundProgram,
                                 &game.soundSamples})});
    }
    for (const auto& game : zn2::games()) {
        list.push_back({Board::Zn2, game.name, game.parent, game.title,
                        filesOf({&game.region, &game.program, &game.soundProgram,
                                 &game.soundSamples, &game.key})});
    }
    return list;
}

std::string fileName(const std::filesystem::path& path) {
    const bool endsWithSlash = !path.has_filename();
    return (endsWithSlash ? path.parent_path() : path).filename().string();
}

// "roms/SF2.zip" and the folder "roms/sf2/" are named after sf2.
std::string setName(const std::filesystem::path& path) {
    std::string name = fileName(path);
    std::ranges::transform(name, name.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    if (name.ends_with(".zip")) {
        name.resize(name.size() - 4);
    }
    return name;
}

std::size_t countIn(std::span<const RomId> files, std::span<const RomId> available) {
    return static_cast<std::size_t>(std::ranges::count_if(
        files, [&](const RomId& id) { return std::ranges::binary_search(available, id); }));
}

// Whether `available` has every file that the original of a variant does not have.
bool hasOwnFiles(const GameEntry& game, std::span<const RomId> available) {
    const auto& shared = findGame(game.parent)->files;
    return std::ranges::all_of(game.files, [&](const RomId& id) {
        return std::ranges::binary_search(available, id) ||
               std::ranges::binary_search(shared, id);
    });
}

void checkArchive(const std::filesystem::path& path) {
    if (std::filesystem::is_directory(path)) {
        return;
    }
    std::array<char, 2> start{};
    std::ifstream(path, std::ios::binary).read(start.data(), start.size());
    if (start != std::array{'P', 'K'}) {
        const bool isWebPage = start[0] == '<';
        throw std::runtime_error(fileName(path) + " is not a ZIP archive" +
                                 (isWebPage ? ": it is a web page, so the download failed." : "."));
    }
}

} // namespace

std::span<const GameEntry> allGames() {
    static const std::vector<GameEntry> list = makeList();
    return list;
}

const GameEntry* findGame(std::string_view name) {
    const auto list = allGames();
    const auto found = std::ranges::find(list, name, &GameEntry::name);
    return found == list.end() ? nullptr : &*found;
}

const GameEntry& identifyGame(const std::filesystem::path& path) {
    if (!std::filesystem::exists(path)) {
        throw std::runtime_error("Cannot find " + path.string());
    }
    const std::string name = setName(path);
    const GameEntry* named = findGame(name);

    checkArchive(path);
    RomLoader loader;
    loader.addSource(path);
    const std::vector<RomId> files = sortedIds(loader.listFiles());

    struct Match {
        const GameEntry* game = nullptr;
        bool isComplete = false;
        bool isNamed = false;
        std::size_t found = 0;
        std::size_t missing = 0;
    };
    // A complete set, then the game that the archive is named after or its variants, then the
    // one with most files, and the original rather than a variant.
    const auto isBetter = [](const Match& a, const Match& b) {
        if (a.isComplete != b.isComplete) {
            return a.isComplete;
        }
        if (a.isNamed != b.isNamed) {
            return a.isNamed;
        }
        if (a.found != b.found) {
            return a.found > b.found;
        }
        if (a.missing != b.missing) {
            return a.missing < b.missing;
        }
        return a.game->parent.empty() && !b.game->parent.empty();
    };
    Match best;
    for (const GameEntry& game : allGames()) {
        const std::size_t found = countIn(game.files, files);
        if (found == 0) {
            continue;
        }
        const bool isNamed =
            named != nullptr && (&game == named || game.parent == named->name);
        Match match{&game, found == game.files.size(), isNamed, found,
                    game.files.size() - found};
        if (!match.isComplete && !game.parent.empty() && hasOwnFiles(game, files)) {
            // The set of a variant often has only the files that differ.
            const RomLoader both = RomLoader::forSet(game.name, path, game.parent);
            const auto available = sortedIds(both.listFiles());
            match.isComplete = countIn(game.files, available) == game.files.size();
        }
        if (best.game == nullptr || isBetter(match, best)) {
            best = match;
        }
    }
    if (best.game == nullptr) {
        throw std::runtime_error(fileName(path) +
                                 " has no ROM of a known CPS-1, CPS-2 or ZN-2 game.");
    }
    return *best.game;
}

} // namespace emu::frontend
