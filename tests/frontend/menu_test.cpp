#include "frontend/menu.hpp"

#include "frontend/application.hpp"
#include "frontend/input_manager.hpp"
#include "frontend/menu_screen.hpp"
#include "frontend/video_output.hpp"
#include "machines/test_pattern/test_pattern_machine.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using emu::frontend::Menu;
using emu::frontend::MenuEntry;
using emu::frontend::MenuInput;

constexpr std::array kEntries{
    MenuEntry{"A", "a1", "Game A1"}, MenuEntry{"A", "a2", "Game A2"},
    MenuEntry{"B", "b1", "Game B1"}, MenuEntry{"B", "b2", "Game B2"},
    MenuEntry{"C", "c1", "Game C1", false},
};

constexpr MenuInput kUp{.up = true};
constexpr MenuInput kDown{.down = true};
constexpr MenuInput kLeft{.previousGroup = true};
constexpr MenuInput kRight{.nextGroup = true};
constexpr MenuInput kConfirm{.confirm = true};

struct MenuTest : testing::Test {
    MenuTest() { menu.update({}); }

    bool press(const MenuInput& input) {
        const bool isChosen = menu.update(input);
        menu.update({});
        return isChosen;
    }
    std::vector<uint32_t> picture() {
        const auto pixels = menu.draw();
        return {pixels.begin(), pixels.end()};
    }

    Menu menu{kEntries};
};

TEST_F(MenuTest, MovesAndWrapsAround) {
    EXPECT_EQ(menu.selected(), 0U);
    press(kDown);
    EXPECT_EQ(menu.selected(), 1U);
    press(kUp);
    press(kUp);
    EXPECT_EQ(menu.selected(), 4U);
    press(kDown);
    EXPECT_EQ(menu.selected(), 0U);
}

TEST_F(MenuTest, JumpsToTheFirstGameOfABoard) {
    press(kDown);
    press(kRight);
    EXPECT_EQ(menu.selected(), 2U);
    press(kRight);
    EXPECT_EQ(menu.selected(), 4U);
    press(kRight);
    EXPECT_EQ(menu.selected(), 0U);
    press(kLeft);
    EXPECT_EQ(menu.selected(), 4U);
    press(kLeft);
    EXPECT_EQ(menu.selected(), 2U);
    press(kDown);
    press(kLeft);
    EXPECT_EQ(menu.selected(), 0U);
}

TEST_F(MenuTest, HeldDirectionRepeatsAfterADelay) {
    for (int i = 0; i < 24; ++i) {
        menu.update(kDown);
    }
    EXPECT_EQ(menu.selected(), 1U);
    for (int i = 0; i < 10; ++i) {
        menu.update(kDown);
    }
    EXPECT_EQ(menu.selected(), 3U);
}

TEST_F(MenuTest, ConfirmsOncePerPress) {
    EXPECT_TRUE(menu.update(kConfirm));
    for (int i = 0; i < 100; ++i) {
        EXPECT_FALSE(menu.update(kConfirm));
    }
    menu.update({});
    EXPECT_TRUE(menu.update(kConfirm));
}

TEST_F(MenuTest, IgnoresControlsHeldFromBefore) {
    Menu fresh(kEntries);
    EXPECT_FALSE(fresh.update(kConfirm));
    fresh.update({});
    EXPECT_TRUE(fresh.update(kConfirm));
    fresh.update({});
    fresh.ignoreHeldInput();
    EXPECT_FALSE(fresh.update(kConfirm));
}

TEST_F(MenuTest, MessageStaysUntilTheSelectionMoves) {
    const auto before = picture();
    menu.setMessage("ROM missing");
    menu.update({});
    EXPECT_NE(picture(), before);
    press(kDown);
    EXPECT_EQ(menu.message(), "");
    press(kUp);
    EXPECT_EQ(picture(), before);
}

TEST_F(MenuTest, SelectionIsVisible) {
    const auto before = picture();
    press(kDown);
    EXPECT_NE(picture(), before);
}

TEST_F(MenuTest, DrawsExactGlyphs) {
    // The C of the title, at column 2 and row 2.
    constexpr std::array<std::string_view, 8> kExpected{"..####..", ".##..##.", "##......",
                                                        "##......", "##......", ".##..##.",
                                                        "..####..", "........"};
    const auto pixels = menu.draw();
    const uint32_t background = pixels[0];
    for (std::size_t y = 0; y < 8; ++y) {
        std::string line;
        for (std::size_t x = 0; x < 8; ++x) {
            line += pixels[(26 + y) * 640 + 16 + x] == background ? '.' : '#';
        }
        EXPECT_EQ(line, kExpected[y]) << y;
    }
}

TEST_F(MenuTest, LongTextStaysInsideTheScreen) {
    menu.setMessage(std::string(5000, 'x') + "\n\n" + std::string(3, '\xC3') + " y");
    EXPECT_EQ(menu.draw().size(), 640U * 480U);
    // The help below the message is intact.
    const auto withMessage = picture();
    menu.setMessage("");
    const auto without = picture();
    EXPECT_TRUE(std::equal(withMessage.begin() + 640 * 35 * 12, withMessage.end(),
                           without.begin() + 640 * 35 * 12));

    const std::string longTitle(200, 'W');
    const std::vector<MenuEntry> many(100, {"group", longTitle, longTitle});
    Menu crowded(many);
    crowded.update({});
    crowded.update(kUp); // the last entry is outside
    EXPECT_EQ(crowded.draw().size(), 640U * 480U);
}

TEST(Menu, LongListScrollsWithTheSelection) {
    std::vector<std::string> titles;
    for (int i = 0; i < 100; ++i) {
        titles.push_back("Game " + std::to_string(i));
    }
    std::vector<MenuEntry> entries;
    for (std::size_t i = 0; i < titles.size(); ++i) {
        entries.push_back({i < 50 ? "First" : "Second", titles[i], titles[i]});
    }
    Menu menu(entries);
    menu.update({});
    std::set<std::vector<uint32_t>> pictures;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        EXPECT_EQ(menu.selected(), i);
        const auto pixels = menu.draw();
        pictures.emplace(pixels.begin(), pixels.end());
        menu.update(kDown);
        menu.update({});
    }
    EXPECT_EQ(pictures.size(), entries.size());
}

TEST(Menu, NeedsEntries) {
    EXPECT_THROW(Menu({}), std::invalid_argument);
}

struct MenuScreenTest : testing::Test {
    static void push(uint32_t type, SDL_Scancode key = SDL_SCANCODE_UNKNOWN) {
        SDL_Event event{};
        event.type = type;
        event.key.keysym.scancode = key;
        SDL_PushEvent(&event);
    }

    Menu menu{kEntries};
    emu::frontend::VideoOutput video{"test", Menu::videoSpec()};
    emu::frontend::InputManager input;
};

TEST_F(MenuScreenTest, StopsOnEscapeCloseOrFrameLimit) {
    push(SDL_KEYDOWN, SDL_SCANCODE_ESCAPE);
    EXPECT_FALSE(runMenu(menu, video, input));
    push(SDL_QUIT);
    EXPECT_FALSE(runMenu(menu, video, input));
    EXPECT_FALSE(runMenu(menu, video, input, 2));
}

TEST_F(MenuScreenTest, GameAndMenuShareTheWindow) {
    using emu::frontend::StopReason;
    const auto machine = std::make_unique<emu::TestPatternMachine>();
    for (int round = 0; round < 2; ++round) {
        EXPECT_FALSE(runMenu(menu, video, input, 2));
        emu::frontend::Application game(*machine, video, input);
        EXPECT_EQ(game.run(2), StopReason::FrameLimit);
        push(SDL_KEYDOWN, SDL_SCANCODE_ESCAPE);
        EXPECT_EQ(game.run(), StopReason::Escape);
        push(SDL_QUIT);
        EXPECT_EQ(game.run(), StopReason::WindowClosed);
    }
}

TEST_F(MenuScreenTest, WindowCanShowAnotherPictureSize) {
    video.setSource("other", {384, 224, 60.0});
    EXPECT_THROW(video.present(menu.draw()), std::invalid_argument);
    video.present(std::vector<uint32_t>(384 * 224));
    video.setSource("menu", Menu::videoSpec());
    EXPECT_NO_THROW(video.present(menu.draw()));
}

} // namespace
