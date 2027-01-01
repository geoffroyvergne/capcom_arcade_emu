#pragma once

#include "frontend/input_manager.hpp"
#include "frontend/menu.hpp"
#include "frontend/video_output.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>

namespace emu::frontend {

// Shows the menu until the user chooses an entry. Returns its index, or nothing if the user
// quits or after frameLimit frames.
std::optional<std::size_t> runMenu(Menu& menu, VideoOutput& video, InputManager& input,
                                   std::optional<uint64_t> frameLimit = std::nullopt);

} // namespace emu::frontend
