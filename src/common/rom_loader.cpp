#include "common/rom_loader.hpp"

#include <miniz.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <optional>
#include <system_error>
#include <utility>

namespace emu {
namespace {

std::string toLower(std::string_view text) {
    std::string result(text);
    std::ranges::transform(result, result.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    return result;
}

std::string toHex(uint32_t value) {
    std::array<char, 9> text{};
    std::snprintf(text.data(), text.size(), "%08x", static_cast<unsigned int>(value));
    return text.data();
}

std::string describe(const std::vector<RomProblem>& problems) {
    std::string text = "Cannot load ROMs:";
    for (const RomProblem& problem : problems) {
        text += "\n  " + problem.file + ": " + problem.message;
    }
    return text;
}

std::span<const uint8_t> segmentData(std::span<const uint8_t> rom, const RomSegment& segment) {
    if (segment.fileOffset > rom.size() || segment.length > rom.size() - segment.fileOffset) {
        throw std::invalid_argument("ROM segment exceeds its file");
    }
    const auto rest = rom.subspan(segment.fileOffset);
    return segment.length == 0 ? rest : rest.first(segment.length);
}

} // namespace

RomLoadError::RomLoadError(std::vector<RomProblem> problems)
    : std::runtime_error(describe(problems)), problems_(std::move(problems)) {}

uint32_t crc32(std::span<const uint8_t> data) {
    // miniz returns the initial value, 0, for a null pointer.
    return static_cast<uint32_t>(mz_crc32(MZ_CRC32_INIT, data.data(), data.size()));
}

void placeRom(std::span<const uint8_t> rom, std::span<uint8_t> region, uint32_t offset,
              const RomLayout& layout) {
    if (layout.unitSize == 0 || rom.size() % layout.unitSize != 0) {
        throw std::invalid_argument("ROM size is not a multiple of its layout unit");
    }
    if (rom.empty()) {
        return;
    }
    const uint64_t stride = uint64_t{layout.unitSize} + layout.skip;
    const uint64_t units = rom.size() / layout.unitSize;
    if (offset + (units - 1) * stride + layout.unitSize > region.size()) {
        throw std::invalid_argument("ROM does not fit in its region");
    }

    for (uint64_t unit = 0; unit < units; ++unit) {
        const auto source = rom.subspan(unit * layout.unitSize, layout.unitSize);
        const auto target = region.subspan(offset + unit * stride, layout.unitSize);
        if (layout.reverse) {
            std::ranges::reverse_copy(source, target.begin());
        } else {
            std::ranges::copy(source, target.begin());
        }
    }
}

// A place to look for ROM files.
class RomLoader::Source {
public:
    struct Result {
        // Set when no data could be read. The CRC32 of the data is not checked here.
        std::optional<RomProblem::Kind> problem;
        std::string message;
        std::vector<uint8_t> data;
    };

    virtual ~Source() = default;
    virtual Result read(const RomFile& file) const = 0;
    virtual std::vector<RomId> list() const = 0;

protected:
    // Checked before allocating, so a bogus file cannot exhaust memory.
    static std::optional<Result> checkSize(uint64_t actual, uint32_t expected) {
        if (actual == expected) {
            return std::nullopt;
        }
        return Result{RomProblem::Kind::WrongSize,
                      "expected " + std::to_string(expected) + " bytes, found " +
                          std::to_string(actual),
                      {}};
    }
    static Result missing() { return {RomProblem::Kind::Missing, "not found", {}}; }
    static Result unreadable(std::string message) {
        return {RomProblem::Kind::Unreadable, std::move(message), {}};
    }
};

class RomLoader::DirectorySource final : public Source {
public:
    explicit DirectorySource(const std::filesystem::path& path) {
        for (const auto& entry : std::filesystem::directory_iterator(path)) {
            if (entry.is_regular_file()) {
                files_.emplace_back(toLower(entry.path().filename().string()), entry.path());
            }
        }
    }

    Result read(const RomFile& file) const override {
        const std::string name = toLower(file.name);
        Result result = missing();
        const auto found = std::ranges::find(files_, name, &Entry::first);
        if (found != files_.end()) {
            result = readFile(found->second, file.size);
            if (!result.problem && crc32(result.data) == file.crc32) {
                return result;
            }
        }
        // Perhaps under another name.
        for (const auto& [otherName, path] : files_) {
            std::error_code error;
            if (std::filesystem::file_size(path, error) == file.size && !error) {
                Result other = readFile(path, file.size);
                if (!other.problem && crc32(other.data) == file.crc32) {
                    return other;
                }
            }
        }
        return result;
    }

    std::vector<RomId> list() const override {
        std::vector<RomId> ids;
        for (const auto& [name, path] : files_) {
            std::error_code error;
            const auto size = std::filesystem::file_size(path, error);
            if (error || size > kLargestRom) {
                continue;
            }
            const Result result = readFile(path, static_cast<uint32_t>(size));
            if (!result.problem) {
                ids.push_back({static_cast<uint32_t>(size), crc32(result.data)});
            }
        }
        return ids;
    }

private:
    static constexpr uint32_t kLargestRom = 0x1000000;

    static Result readFile(const std::filesystem::path& path, uint32_t expectedSize) {
        std::error_code error;
        const auto size = std::filesystem::file_size(path, error);
        if (error) {
            return unreadable(error.message());
        }
        if (auto wrongSize = checkSize(size, expectedSize)) {
            return *wrongSize;
        }
        Result result;
        result.data.resize(expectedSize);
        std::ifstream stream(path, std::ios::binary);
        if (!stream.read(reinterpret_cast<char*>(result.data.data()),
                         static_cast<std::streamsize>(result.data.size()))) {
            return unreadable("read error");
        }
        return result;
    }

    using Entry = std::pair<std::string, std::filesystem::path>;
    std::vector<Entry> files_;
};

class RomLoader::ZipSource final : public Source {
public:
    explicit ZipSource(const std::filesystem::path& path) {
        if (mz_zip_reader_init_file(&archive_, path.string().c_str(), 0) == MZ_FALSE) {
            throw std::runtime_error("Cannot open ZIP archive " + path.string() + ": " +
                                     lastError());
        }
        try {
            readDirectory();
        } catch (...) {
            mz_zip_reader_end(&archive_);
            throw;
        }
    }
    ~ZipSource() override { mz_zip_reader_end(&archive_); }

    ZipSource(const ZipSource&) = delete;
    ZipSource& operator=(const ZipSource&) = delete;

    Result read(const RomFile& file) const override {
        const Entry* entry = find(file);
        if (entry == nullptr) {
            return missing();
        }
        if (auto wrongSize = checkSize(entry->size, file.size)) {
            return *wrongSize;
        }
        Result result;
        result.data.resize(file.size);
        if (mz_zip_reader_extract_to_mem(&archive_, entry->index, result.data.data(),
                                         result.data.size(), 0) == MZ_FALSE) {
            return unreadable(lastError());
        }
        return result;
    }

    std::vector<RomId> list() const override {
        std::vector<RomId> ids;
        for (const Entry& entry : entries_) {
            ids.push_back({static_cast<uint32_t>(entry.size), entry.crc32});
        }
        return ids;
    }

private:
    struct Entry {
        std::string name; // lower case, without its folder
        uint64_t size = 0;
        uint32_t crc32 = 0;
        mz_uint index = 0;
    };

    void readDirectory() {
        const mz_uint count = mz_zip_reader_get_num_files(&archive_);
        for (mz_uint i = 0; i < count; ++i) {
            mz_zip_archive_file_stat stat{};
            if (mz_zip_reader_file_stat(&archive_, i, &stat) == MZ_FALSE) {
                throw std::runtime_error("Corrupt ZIP directory: " + lastError());
            }
            if (stat.m_is_directory != MZ_FALSE) {
                continue;
            }
            const std::string_view fullName(stat.m_filename);
            const std::string_view name = fullName.substr(fullName.find_last_of("/\\") + 1);
            entries_.push_back(
                {toLower(name), stat.m_uncomp_size, static_cast<uint32_t>(stat.m_crc32), i});
        }
    }

    // Prefers an exact match, then a renamed file, then a file with the right name
    // whose contents are wrong (so that the error can say so).
    const Entry* find(const RomFile& file) const {
        const std::string name = toLower(file.name);
        const Entry* sameContents = nullptr;
        const Entry* sameName = nullptr;
        for (const Entry& entry : entries_) {
            const bool contentsMatch = entry.crc32 == file.crc32 && entry.size == file.size;
            const bool nameMatches = entry.name == name;
            if (contentsMatch && nameMatches) {
                return &entry;
            }
            if (contentsMatch && sameContents == nullptr) {
                sameContents = &entry;
            }
            if (nameMatches && sameName == nullptr) {
                sameName = &entry;
            }
        }
        return sameContents != nullptr ? sameContents : sameName;
    }

    std::string lastError() const {
        return mz_zip_get_error_string(mz_zip_get_last_error(&archive_));
    }

    // miniz takes a non-const pointer even for reads (file position, last error).
    mutable mz_zip_archive archive_{};
    std::vector<Entry> entries_;
};

RomLoader::RomLoader() = default;
RomLoader::~RomLoader() = default;
RomLoader::RomLoader(RomLoader&&) noexcept = default;
RomLoader& RomLoader::operator=(RomLoader&&) noexcept = default;

RomLoader RomLoader::forSet(std::string_view name, const std::filesystem::path& romPath,
                            std::string_view parent) {
    RomLoader loader;
    const auto addSet = [&loader](const std::filesystem::path& folder, const std::string& set) {
        for (const auto& candidate : {folder / (set + ".zip"), folder / set}) {
            if (std::filesystem::exists(candidate)) {
                loader.addSource(candidate);
            }
        }
    };
    std::filesystem::path folder = romPath;
    addSet(folder, std::string(name));
    if (loader.sources_.empty()) {
        loader.addSource(romPath);
        folder = std::filesystem::absolute(romPath).parent_path();
    }
    if (!parent.empty()) {
        addSet(folder, std::string(parent));
    }
    return loader;
}

std::vector<RomId> RomLoader::listFiles() const {
    std::vector<RomId> ids;
    for (const auto& source : sources_) {
        const auto files = source->list();
        ids.insert(ids.end(), files.begin(), files.end());
    }
    return ids;
}

void RomLoader::addSource(const std::filesystem::path& path) {
    if (std::filesystem::is_directory(path)) {
        sources_.push_back(std::make_unique<DirectorySource>(path));
    } else {
        sources_.push_back(std::make_unique<ZipSource>(path));
    }
}

std::vector<uint8_t> RomLoader::loadRegion(const RomRegion& region) const {
    std::vector<uint8_t> memory(region.size, region.fill);
    std::vector<RomProblem> problems;
    for (const RomFile& file : region.files) {
        if (file.size == 0 || file.segments.empty()) {
            throw std::invalid_argument("ROM definition has no data: " + file.name);
        }
        const std::size_t problemCount = problems.size();
        const std::vector<uint8_t> data = loadFile(file, problems);
        if (problems.size() != problemCount) {
            continue;
        }
        for (const RomSegment& segment : file.segments) {
            placeRom(segmentData(data, segment), memory, segment.regionOffset, segment.layout);
        }
    }
    if (!problems.empty()) {
        throw RomLoadError(std::move(problems));
    }
    return memory;
}

std::vector<uint8_t> RomLoader::loadFile(const RomFile& file,
                                         std::vector<RomProblem>& problems) const {
    RomProblem problem{RomProblem::Kind::Missing, file.name, "not found"};
    for (const auto& source : sources_) {
        Source::Result result = source->read(file);
        if (!result.problem) {
            const uint32_t actual = crc32(result.data);
            if (actual == file.crc32) {
                return std::move(result.data);
            }
            result.problem = RomProblem::Kind::WrongCrc;
            result.message = "expected CRC32 " + toHex(file.crc32) + ", found " + toHex(actual);
        }
        // Report the first bad copy rather than "not found" in a later source.
        if (problem.kind == RomProblem::Kind::Missing) {
            problem.kind = *result.problem;
            problem.message = std::move(result.message);
        }
    }
    problems.push_back(std::move(problem));
    return {};
}

} // namespace emu
