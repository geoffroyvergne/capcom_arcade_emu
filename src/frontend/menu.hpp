#pragma once

#include "common/imachine.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace emu::frontend {

struct MenuEntry {
    std::string_view group; // entries of a group must be next to each other
    std::string_view name;
    std::string_view title;
    bool isAvailable = true; // others are dimmed, but can still be chosen
};

// Controls that are held down.
struct MenuInput {
    bool up = false;
    bool down = false;
    bool previousGroup = false;
    bool nextGroup = false;
    bool confirm = false;
};

// Startup screen with the list of games: state and drawing only, independent of SDL.
class Menu {
public:
    // The strings must outlive the menu. Throws std::invalid_argument without entries.
    explicit Menu(std::span<const MenuEntry> entries);

    static VideoSpec videoSpec() { return {kWidth, kHeight, 60.0}; }

    // Call once per frame. Returns true when the user chooses the selected entry.
    // Controls already held when the menu appears have no effect until they are released.
    bool update(const MenuInput& input);
    void ignoreHeldInput();

    std::size_t selected() const { return selected_; }

    // Shown until the selection moves, for example why a game did not start.
    void setMessage(std::string message) { message_ = std::move(message); }
    std::string_view message() const { return message_; }

    // RGBA8888 pixels, valid until the next draw().
    std::span<const uint32_t> draw();

private:
    static constexpr uint32_t kWidth = 640;
    static constexpr uint32_t kHeight = 480;
    static constexpr std::size_t kControls = 5;

    void moveTo(std::size_t entry);
    std::size_t groupStart(std::size_t entry) const;
    std::vector<uint32_t> entryRows() const;
    void drawText(uint32_t column, uint32_t row, std::string_view text, uint32_t color);
    void drawWrapped(uint32_t row, std::string_view text, uint32_t color);

    std::vector<MenuEntry> entries_;
    std::vector<uint32_t> rows_;
    std::size_t selected_ = 0;
    std::array<uint32_t, kControls> heldFrames_{};
    std::string message_;
    std::vector<uint32_t> pixels_;
};

} // namespace emu::frontend
