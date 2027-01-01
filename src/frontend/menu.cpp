#include "frontend/menu.hpp"

#include "frontend/font8x8.hpp"

#include <algorithm>
#include <optional>
#include <stdexcept>

namespace emu::frontend {
namespace {

constexpr uint32_t kGlyphSize = 8;
constexpr uint32_t kRowHeight = 12; // the glyph is in the middle

constexpr uint32_t kBackground = packRgba8888(0x10, 0x14, 0x28);
constexpr uint32_t kSelection = packRgba8888(0x28, 0x48, 0x98);
constexpr uint32_t kHeading = packRgba8888(0xFF, 0xC8, 0x30);
constexpr uint32_t kText = packRgba8888(0xF0, 0xF0, 0xF0);
constexpr uint32_t kDimmed = packRgba8888(0x90, 0x98, 0xA8);
constexpr uint32_t kError = packRgba8888(0xFF, 0x80, 0x70);

// Layout, in columns and rows.
constexpr uint32_t kMargin = 2;
constexpr uint32_t kTitleRow = 2;
constexpr uint32_t kListRow = 5;
constexpr uint32_t kListRows = 21;
constexpr uint32_t kMessageRow = 27;
constexpr uint32_t kHelpRow = 36;
constexpr uint32_t kTitleColumn = kMargin + 10;

// A held direction repeats, after a delay. In frames.
constexpr uint32_t kRepeatDelay = 24;
constexpr uint32_t kRepeatPeriod = 5;

} // namespace

Menu::Menu(std::span<const MenuEntry> entries)
    : entries_(entries.begin(), entries.end()), pixels_(std::size_t{kWidth} * kHeight) {
    if (entries_.empty()) {
        throw std::invalid_argument("A menu needs at least one entry");
    }
    rows_ = entryRows();
    ignoreHeldInput();
}

void Menu::ignoreHeldInput() {
    heldFrames_.fill(1);
}

bool Menu::update(const MenuInput& input) {
    const std::array<bool, kControls> isHeld{input.up, input.down, input.previousGroup,
                                             input.nextGroup, input.confirm};
    std::array<bool, kControls> isTriggered{};
    for (std::size_t i = 0; i < kControls; ++i) {
        uint32_t& frames = heldFrames_[i];
        frames = isHeld[i] ? frames + 1 : 0;
        isTriggered[i] = frames == 1 || (frames > kRepeatDelay &&
                                         (frames - kRepeatDelay) % kRepeatPeriod == 0);
    }
    const auto [up, down, previousGroup, nextGroup, confirm] = isTriggered;
    const std::size_t count = entries_.size();
    if (up) {
        moveTo((selected_ + count - 1) % count);
    } else if (down) {
        moveTo((selected_ + 1) % count);
    } else if (previousGroup) {
        moveTo(groupStart((groupStart(selected_) + count - 1) % count));
    } else if (nextGroup) {
        std::size_t next = selected_;
        while (next < count && entries_[next].group == entries_[selected_].group) {
            ++next;
        }
        moveTo(next % count);
    }
    return confirm && heldFrames_[4] == 1; // never repeats
}

void Menu::moveTo(std::size_t entry) {
    selected_ = entry;
    message_.clear();
}

std::size_t Menu::groupStart(std::size_t entry) const {
    while (entry > 0 && entries_[entry - 1].group == entries_[entry].group) {
        --entry;
    }
    return entry;
}

// Position of each entry in the list, which also has the names of the groups.
std::vector<uint32_t> Menu::entryRows() const {
    std::vector<uint32_t> rows;
    uint32_t row = 0;
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        if (groupStart(i) == i) {
            row += i == 0 ? 1 : 2;
        }
        rows.push_back(row++);
    }
    return rows;
}

std::span<const uint32_t> Menu::draw() {
    std::ranges::fill(pixels_, kBackground);
    drawText(kMargin, kTitleRow, "CAPCOM ARCADE EMULATOR", kHeading);

    // Scrolls to keep the selection in the middle of the list, except near its ends.
    const uint32_t selectedRow = rows_[selected_];
    const uint32_t lastScroll = rows_.back() + 1 - std::min(rows_.back() + 1, kListRows);
    const uint32_t scroll =
        std::min(selectedRow - std::min(selectedRow, kListRows / 2), lastScroll);
    const auto screenRow = [scroll](uint32_t row) -> std::optional<uint32_t> {
        const bool isVisible = row >= scroll && row - scroll < kListRows;
        return isVisible ? std::optional(kListRow + row - scroll) : std::nullopt;
    };
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        const MenuEntry& entry = entries_[i];
        if (groupStart(i) == i) {
            if (const auto row = screenRow(rows_[i] - 1)) {
                drawText(kMargin, *row, entry.group, kHeading);
            }
        }
        const auto row = screenRow(rows_[i]);
        if (!row) {
            continue;
        }
        if (i == selected_) {
            const auto line = pixels_.begin() + std::ptrdiff_t{*row} * kRowHeight * kWidth;
            std::fill_n(line, kRowHeight * kWidth, kSelection);
        }
        const uint32_t color = entry.isAvailable ? kText : kDimmed;
        drawText(kMargin, *row, entry.name, color);
        drawText(kTitleColumn, *row, entry.title, color);
    }

    drawWrapped(kMessageRow, message_, kError);
    drawText(kMargin, kHelpRow, "Up/Down: select   Left/Right: board   Enter: start", kDimmed);
    drawText(kMargin, kHelpRow + 1, "F11: full screen   Esc: quit, or leave a game", kDimmed);
    return pixels_;
}

// Clipped to the screen.
void Menu::drawText(uint32_t column, uint32_t row, std::string_view text, uint32_t color) {
    if ((row + 1) * kRowHeight > kHeight) {
        return;
    }
    const uint32_t top = row * kRowHeight + (kRowHeight - kGlyphSize) / 2;
    for (const char character : text) {
        if ((column + 1) * kGlyphSize > kWidth) {
            return;
        }
        const bool isKnown = character >= kFirstGlyph && character <= kLastGlyph;
        const auto& glyph =
            kFont8x8[static_cast<std::size_t>((isKnown ? character : '?') - kFirstGlyph)];
        for (uint32_t y = 0; y < kGlyphSize; ++y) {
            for (uint32_t x = 0; x < kGlyphSize; ++x) {
                if (((glyph[y] >> x) & 1) != 0) {
                    pixels_[std::size_t{top + y} * kWidth + column * kGlyphSize + x] = color;
                }
            }
        }
        ++column;
    }
}

void Menu::drawWrapped(uint32_t row, std::string_view text, uint32_t color) {
    constexpr std::size_t kColumns = kWidth / kGlyphSize - 2 * kMargin;
    for (; !text.empty() && row < kHelpRow - 1; ++row) {
        std::size_t length = std::min(text.find('\n'), text.size());
        if (length > kColumns) {
            const std::size_t space = text.rfind(' ', kColumns);
            length = space == std::string_view::npos || space == 0 ? kColumns : space;
        }
        drawText(kMargin, row, text.substr(0, length), color);
        text.remove_prefix(length);
        if (!text.empty() && (text.front() == ' ' || text.front() == '\n')) {
            text.remove_prefix(1);
        }
    }
}

} // namespace emu::frontend
