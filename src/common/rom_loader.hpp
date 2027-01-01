#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace emu {

// How the bytes of one ROM chip are spread over a memory region: units of
// `unitSize` bytes, each followed by a gap of `skip` bytes that other chips fill.
// `reverse` swaps the bytes within each unit.
struct RomLayout {
    uint32_t unitSize = 1;
    uint32_t skip = 0;
    bool reverse = false;
};

// Common layouts, with the equivalent macro in MAME's ROM definitions.
namespace rom_layout {
inline constexpr RomLayout kContiguous{};              // ROM_LOAD
inline constexpr RomLayout kWordSwap{2, 0, true};      // ROM_LOAD16_WORD_SWAP
inline constexpr RomLayout kInterleaved16{1, 1};       // ROM_LOAD16_BYTE (even/odd pair)
inline constexpr RomLayout kInterleaved32{1, 3};       // ROM_LOAD32_BYTE
inline constexpr RomLayout kInterleaved64{1, 7};       // ROM_LOAD64_BYTE
inline constexpr RomLayout kInterleaved64Words{2, 6};  // ROM_LOAD64_WORD (CPS graphics)
} // namespace rom_layout

// Places part of a ROM file in a region. A file with several segments corresponds
// to MAME's ROM_CONTINUE.
struct RomSegment {
    uint32_t regionOffset = 0;
    RomLayout layout{};
    uint32_t fileOffset = 0;
    uint32_t length = 0; // 0: up to the end of the file
};

struct RomFile {
    std::string name;
    uint32_t size = 0;
    uint32_t crc32 = 0;
    std::vector<RomSegment> segments;
};

// One memory region (program, graphics, samples...) and the chips that fill it.
// Bytes are stored in the order the emulated CPU addresses them, so M68000 regions
// are big-endian. Bytes covered by no chip are `fill`.
struct RomRegion {
    uint32_t size = 0;
    std::vector<RomFile> files;
    uint8_t fill = 0;
};

struct RomProblem {
    enum class Kind { Missing, WrongSize, WrongCrc, Unreadable };

    Kind kind = Kind::Missing;
    std::string file;
    std::string message;
};

// Lists every unusable file of a region, so a bad set can be fixed in one go.
class RomLoadError : public std::runtime_error {
public:
    explicit RomLoadError(std::vector<RomProblem> problems);
    const std::vector<RomProblem>& problems() const { return problems_; }

private:
    std::vector<RomProblem> problems_;
};

// What identifies the content of a ROM file.
struct RomId {
    uint32_t size = 0;
    uint32_t crc32 = 0;
    auto operator<=>(const RomId&) const = default;
};

// Standard CRC-32 (as used by ZIP and MAME).
uint32_t crc32(std::span<const uint8_t> data);

// Copies `rom` into `region` from `offset`, following `layout`. Throws
// std::invalid_argument if it does not fit or is not a whole number of units.
void placeRom(std::span<const uint8_t> rom, std::span<uint8_t> region, uint32_t offset,
              const RomLayout& layout);

// Loads regions from a list of directories and ZIP archives. For a split MAME set,
// add the clone first, then its parent.
class RomLoader {
public:
    RomLoader();
    ~RomLoader();
    RomLoader(RomLoader&&) noexcept;
    RomLoader& operator=(RomLoader&&) noexcept;

    // Loader for the set `name` in `romPath`, which is the set itself (ZIP archive or
    // directory) or a directory containing <name>.zip or <name>/.
    // The set `parent`, if not empty, is added when it is in the same place.
    static RomLoader forSet(std::string_view name, const std::filesystem::path& romPath,
                            std::string_view parent = {});

    // Throws std::runtime_error if path is neither a directory nor a readable ZIP.
    void addSource(const std::filesystem::path& path);

    // Every file of the sources, whatever its name.
    std::vector<RomId> listFiles() const;

    // Sources are searched in the order they were added until one has a file with the
    // right size and CRC32. Names are case-insensitive; a file with a different name
    // but the right CRC32 is accepted too.
    // Throws RomLoadError if files are missing or bad, and std::invalid_argument if
    // the region definition itself is inconsistent.
    std::vector<uint8_t> loadRegion(const RomRegion& region) const;

private:
    class Source;
    class DirectorySource;
    class ZipSource;

    std::vector<uint8_t> loadFile(const RomFile& file, std::vector<RomProblem>& problems) const;

    std::vector<std::unique_ptr<Source>> sources_;
};

} // namespace emu
