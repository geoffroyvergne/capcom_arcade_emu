#include "machines/zn2/zn2_dma.hpp"
#include "machines/zn2/zn2_interrupts.hpp"
#include "machines/zn2/zn2_serial.hpp"
#include "machines/zn2/zn2_timers.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <vector>

namespace emu::zn2 {
namespace {

// --- Interrupts ---

TEST(ZnInterrupts, KeepsRequestsUntilAcknowledged) {
    using Source = InterruptController::Source;
    InterruptController interrupts;
    interrupts.request(Source::VBlank);
    EXPECT_FALSE(interrupts.isActive()); // masked
    interrupts.setMask(~0U);
    EXPECT_EQ(interrupts.mask(), 0x7FFU);
    EXPECT_TRUE(interrupts.isActive());
    interrupts.setLine(Source::Dma, true);
    EXPECT_EQ(interrupts.status(), 0x009U);
    interrupts.acknowledge(~0x008U);
    interrupts.setLine(Source::Dma, true); // still the same request
    EXPECT_EQ(interrupts.status(), 0x001U);
    interrupts.setLine(Source::Dma, false);
    interrupts.setLine(Source::Dma, true);
    EXPECT_EQ(interrupts.status(), 0x009U);
    interrupts.acknowledge(0);
    EXPECT_FALSE(interrupts.isActive());
}

// --- Timers ---

struct ZnTimersTest : testing::Test {
    ZnTimersTest() { timers.reset(); }
    uint32_t counter(uint32_t index) { return timers.read(index * 16); }
    uint32_t mode(uint32_t index) { return timers.read(index * 16 + 4); }
    void set(uint32_t index, uint32_t mode, uint32_t target = 0) {
        timers.write(index * 16 + 8, target);
        timers.write(index * 16 + 4, mode);
    }

    Timers timers{1000, 2000}; // 2 video clocks per clock
};

TEST_F(ZnTimersTest, CountsEachClock) {
    set(0, 0x100); // pixels
    timers.setDotClocks(8);
    set(1, 0x100); // lines
    set(2, 0x200); // 8 clocks
    timers.run(20);
    timers.run(21);
    timers.setHorizontalBlank(true);
    timers.setHorizontalBlank(false);
    timers.setHorizontalBlank(true);
    EXPECT_EQ(counter(0), 10U); // 82 video clocks
    EXPECT_EQ(counter(1), 2U);
    EXPECT_EQ(counter(2), 5U);
    set(2, 0); // a new mode starts from 0
    EXPECT_EQ(counter(2), 0U);
    timers.run(100);
    EXPECT_EQ(counter(2), 100U);
}

TEST_F(ZnTimersTest, TargetAndEndOfRange) {
    set(2, 0x58, 50); // starts again at the target, repeated interrupt
    EXPECT_EQ(timers.clocksToInterrupt(), 50U);
    timers.run(49);
    EXPECT_EQ(timers.takeInterrupts(), 0U);
    timers.run(1);
    EXPECT_EQ(timers.takeInterrupts(), 4U);
    EXPECT_EQ(timers.takeInterrupts(), 0U);
    timers.run(120);
    EXPECT_EQ(counter(2), 20U);
    EXPECT_EQ(timers.takeInterrupts(), 4U);
    EXPECT_EQ(mode(2) & 0x1C00, 0x0C00U); // reached the target; no pending request
    EXPECT_EQ(mode(2) & 0x1C00, 0x0400U); // cleared by the read

    set(1, 0x20); // once, at the end of the range
    timers.run(0xFFFF);
    EXPECT_EQ(timers.takeInterrupts() & 2, 0U);
    timers.run(1);
    EXPECT_EQ(timers.takeInterrupts() & 2, 2U);
    EXPECT_EQ(counter(1), 0U);
    EXPECT_EQ(mode(1) & 0x1800, 0x1000U);
    timers.run(0x10000);
    EXPECT_EQ(timers.takeInterrupts() & 2, 0U);
}

TEST_F(ZnTimersTest, ToggledInterrupt) {
    set(2, 0xD8, 10);
    timers.run(10);
    EXPECT_EQ(timers.takeInterrupts(), 4U);
    EXPECT_EQ(mode(2) & 0x400, 0U);
    timers.run(10);
    EXPECT_EQ(timers.takeInterrupts(), 0U);
    EXPECT_EQ(mode(2) & 0x400, 0x400U);
}

TEST_F(ZnTimersTest, FollowsBlanking) {
    set(1, 0x1); // stops during the blanking
    timers.run(5);
    timers.setVerticalBlank(true);
    timers.run(5);
    timers.setVerticalBlank(false);
    timers.run(5);
    EXPECT_EQ(counter(1), 10U);
    set(1, 0x3); // restarts at the blanking
    timers.run(5);
    timers.setVerticalBlank(true);
    timers.run(7);
    EXPECT_EQ(counter(1), 7U);
    timers.setVerticalBlank(false);
    set(1, 0x5); // counts only during the blanking
    timers.run(5);
    timers.setVerticalBlank(true);
    timers.run(3);
    EXPECT_EQ(counter(1), 3U);
    timers.setVerticalBlank(false);
    set(1, 0x7); // waits for the first one
    timers.run(5);
    EXPECT_EQ(counter(1), 0U);
    timers.setVerticalBlank(true);
    timers.setVerticalBlank(false);
    timers.run(4);
    EXPECT_EQ(counter(1), 4U);
    set(2, 0x1); // timer 2 just stops
    timers.run(4);
    EXPECT_EQ(counter(2), 0U);
}

// --- DMA ---

struct ZnDmaTest : testing::Test, Dma::Devices {
    ZnDmaTest() { dma.write(0x70, 0x0FEDCBA8); } // every channel enabled

    uint32_t readDevice(std::size_t) override { return next++; }
    void writeDevice(std::size_t channel, uint32_t word) override {
        lastChannel = channel;
        sent.push_back(word);
    }

    uint32_t word(uint32_t address) const {
        return ram[address] | (uint32_t{ram[address + 1]} << 8) |
               (uint32_t{ram[address + 2]} << 16) | (uint32_t{ram[address + 3]} << 24);
    }
    void setWord(uint32_t address, uint32_t value) {
        for (uint32_t i = 0; i < 4; ++i) {
            ram[address + i] = static_cast<uint8_t>(value >> (8 * i));
        }
    }
    void start(uint32_t channel, uint32_t address, uint32_t blocks, uint32_t control) {
        dma.write(channel * 16, address);
        dma.write(channel * 16 + 4, blocks);
        dma.write(channel * 16 + 8, control);
    }
    uint32_t control(uint32_t channel) const { return dma.read(channel * 16 + 8); }
    void finish() {
        while (dma.clocksToEvent() != Dma::kNever) {
            dma.run(dma.clocksToEvent());
        }
    }

    std::vector<uint8_t> ram = std::vector<uint8_t>(0x1000);
    Dma dma{ram, *this};
    uint32_t next = 100;
    std::size_t lastChannel = 0;
    std::vector<uint32_t> sent;
};

// Same checks as dma/otc-test of ps1-tests, which passes on a console.
TEST_F(ZnDmaTest, ClearsList) {
    const auto clear = [&](uint32_t mode) {
        for (uint32_t i = 0; i < 4; ++i) {
            setWord(0x100 + i * 4, 0x11111111);
        }
        start(6, 0x10C, 4, mode);
        finish();
        return word(0x100) == 0xFFFFFF && word(0x104) == 0x100 && word(0x108) == 0x104 &&
               word(0x10C) == 0x108;
    };
    EXPECT_TRUE(clear(0x11000002));
    EXPECT_EQ(control(6), 0x00000002U);
    EXPECT_FALSE(clear(0x01000002)); // needs the start bit
    EXPECT_FALSE(clear(0x10000002)); // and the enable bit
    EXPECT_TRUE(clear(0x11000000));  // the direction is fixed
    EXPECT_TRUE(clear(0x11000003));
    EXPECT_TRUE(clear(0x11000202));
    EXPECT_TRUE(clear(0x11000402));
    EXPECT_TRUE(clear(0x11000602));
    dma.write(6 * 16 + 8, 0x70770703);
    EXPECT_EQ(control(6), 0x50000002U);
    dma.write(6 * 16 + 8, 0x8E88F8FC);
    EXPECT_EQ(control(6), 0x00000002U);
    dma.write(0x70, 0x07654321);
    EXPECT_FALSE(clear(0x11000002)); // channel disabled
}

TEST_F(ZnDmaTest, CopiesBlocks) {
    std::iota(ram.begin(), ram.begin() + 0x20, uint8_t{0});
    start(2, 0, 0x00020003, 0x01000201); // 2 blocks of 3 words, to the device
    EXPECT_EQ(sent.size(), 6U);
    EXPECT_EQ(sent.front(), 0x03020100U);
    EXPECT_EQ(sent.back(), 0x17161514U);
    EXPECT_EQ(lastChannel, 2U);
    EXPECT_NE(control(2) & (1U << 24), 0U); // still busy
    finish();
    EXPECT_EQ(control(2) & (1U << 24), 0U);
    EXPECT_EQ(dma.read(0x20), 0x18U); // where it stopped

    start(4, 0x200, 0x00010002, 0x01000200); // from the device
    EXPECT_EQ(word(0x200), 100U);
    EXPECT_EQ(word(0x204), 101U);
    EXPECT_EQ(word(0x208), 0U);
}

TEST_F(ZnDmaTest, SendsLists) {
    setWord(0x100, 0x02000200);
    setWord(0x104, 1);
    setWord(0x108, 2);
    setWord(0x200, 0x00000300); // empty
    setWord(0x300, 0x01FFFFFF);
    setWord(0x304, 3);
    start(2, 0x100, 0, 0x01000401);
    finish();
    EXPECT_EQ(sent, (std::vector<uint32_t>{1, 2, 3}));
    EXPECT_EQ(dma.read(0x20), 0xFFFFFFU);
    EXPECT_EQ(control(2) & (1U << 24), 0U);
}

// The program keeps running, and can repair or stop the list.
TEST_F(ZnDmaTest, EndlessListDoesNotBlock) {
    setWord(0x100, 0x01000100);
    setWord(0x104, 7);
    start(2, 0x100, 0, 0x01000401);
    for (int i = 0; i < 100; ++i) {
        dma.run(dma.clocksToEvent());
    }
    EXPECT_NE(control(2) & (1U << 24), 0U);
    setWord(0x100, 0x00FFFFFF);
    finish();
    EXPECT_EQ(control(2) & (1U << 24), 0U);
    setWord(0x100, 0x00000100);
    start(2, 0x100, 0, 0x01000401);
    dma.write(2 * 16 + 8, 0);
    EXPECT_EQ(dma.clocksToEvent(), Dma::kNever);
}

TEST_F(ZnDmaTest, Interrupts) {
    dma.write(0x74, (1U << 23) | (1U << 18)); // channel 2
    start(2, 0, 1, 0x01000201);
    EXPECT_FALSE(dma.interruptRequested());
    finish();
    EXPECT_TRUE(dma.interruptRequested());
    EXPECT_EQ(dma.read(0x74), (1U << 31) | (1U << 26) | (1U << 23) | (1U << 18));
    dma.write(0x74, (1U << 26) | (1U << 23) | (1U << 18));
    EXPECT_FALSE(dma.interruptRequested());
    start(4, 0, 1, 0x01000201); // not enabled
    finish();
    EXPECT_EQ(dma.read(0x74) >> 24, 0U);
}

// --- Serial devices ---

// Slow model, bit by bit, written from the description of the chip: each coefficient is
// computed from the ones of the previous bit.
uint8_t coefficient(const SecurityChip::Key& key, uint32_t selection, uint32_t bit) {
    if (selection == 0) {
        return key[bit];
    }
    const uint32_t previous = coefficient(key, selection - 1, (bit + 7) % 8);
    const uint32_t feedback = (previous >> 7 ^ previous >> 6) & 1;
    const auto shifted = static_cast<uint8_t>((previous << 1) | feedback);
    return bit != 7 ? shifted
                    : static_cast<uint8_t>(shifted ^ coefficient(key, selection, 0));
}

TEST(ZnSecurityChip, FollowsItsDescription) {
    const SecurityChip::Key key{0x12, 0x9A, 0x37, 0xC4, 0x5E, 0xF1, 0x08, 0xAB}; // made up
    constexpr SecurityChip::Key kStart{0xFF, 0xFE, 0xFC, 0xF8, 0xF0, 0xE0, 0xC0, 0x7F};
    SecurityChip chip(key);
    EXPECT_EQ(chip.exchange(0x55), 0xFF); // not selected
    for (int round = 0; round < 2; ++round) { // selecting it again starts from the same state
        chip.select(true);
        uint8_t state = 0xFC;
        const auto transform = [&](const auto& column) {
            uint8_t result = 0;
            for (uint32_t bit = 0; bit < 8; ++bit) {
                if ((state >> bit & 1) != 0) {
                    result = static_cast<uint8_t>(result ^ column(bit));
                }
            }
            state = result;
        };
        for (uint32_t value = 0; value < 256; ++value) {
            transform([&](uint32_t bit) { return kStart[bit]; });
            uint8_t expected = 0;
            for (uint32_t n = 0; n < 8; ++n) {
                expected = static_cast<uint8_t>(expected | (state & (1U << n)));
                if ((value >> n & 1) == 0) {
                    transform([&](uint32_t bit) { return coefficient(key, n, bit); });
                }
            }
            ASSERT_EQ(chip.exchange(static_cast<uint8_t>(value)), expected) << value;
        }
        chip.select(false);
    }
}

struct ZnSerialTest : testing::Test {
    static constexpr uint32_t kMicrosecond = 50;
    static constexpr uint32_t kByteClocks = 8 * 2; // rate 2, factor 1

    ZnSerialTest() {
        port.write(0xE, 2);
        port.write(0x8, 0x0D);
        port.write(0xA, 0x1003); // interrupt when the device is ready
    }
    uint16_t status() { return port.read(0x4); }
    uint8_t exchange(uint8_t value) {
        port.write(0x0, value);
        port.run(kByteClocks);
        return static_cast<uint8_t>(port.read(0x0));
    }

    SecurityChip::Key boardKey{1, 2, 3, 4, 5, 6, 7, 8};
    SecurityChip::Key gameKey{8, 7, 6, 5, 4, 3, 2, 1};
    SerialPort port{kMicrosecond * 1'000'000, boardKey, gameKey};
};

TEST_F(ZnSerialTest, ChoosesTheChip) {
    SecurityChip board(boardKey);
    SecurityChip game(gameKey);
    board.select(true);
    game.select(true);
    port.selectDevices(0x88); // bit 2 is low
    EXPECT_EQ(exchange(0x10), board.exchange(0x10));
    EXPECT_EQ(exchange(0x4A), board.exchange(0x4A));
    port.selectDevices(0x84); // bit 3 is low
    EXPECT_EQ(exchange(0x33), game.exchange(0x33));
    port.selectDevices(0x0C);
    EXPECT_EQ(exchange(0x33), 0xFF);
    EXPECT_EQ(port.selection(), 0x0C);
}

TEST_F(ZnSerialTest, StatusOfATransfer) {
    EXPECT_EQ(status() & 0x7, 0x5);
    port.write(0x0, 1);
    port.write(0x0, 2); // waits for its turn
    EXPECT_EQ(status() & 0x7, 0x0);
    EXPECT_EQ(port.clocksToEvent(), kByteClocks);
    port.run(kByteClocks);
    EXPECT_EQ(status() & 0x17, 0x3);
    port.run(kByteClocks);
    EXPECT_EQ(status() & 0x17, 0x17); // the first byte was not read
    port.write(0xA, 0x40);
    EXPECT_EQ(status() & 0x17, 0x5);
}

TEST_F(ZnSerialTest, ReadsSwitches) {
    port.setSwitches(0x0D);
    port.selectDevices(0x8C);
    port.run(50 * kMicrosecond - 1);
    EXPECT_EQ(status() & 0x80, 0);
    EXPECT_FALSE(port.interruptRequested());
    port.run(1);
    EXPECT_EQ(status() & 0x280, 0x280);
    EXPECT_TRUE(port.interruptRequested());
    port.write(0xA, 0x1013); // acknowledge
    EXPECT_FALSE(port.interruptRequested());
    port.run(5 * kMicrosecond);
    EXPECT_EQ(status() & 0x80, 0);
    EXPECT_EQ(exchange(0), 0x1D); // one more byte, and the switches
    port.run(50 * kMicrosecond);
    EXPECT_TRUE(port.interruptRequested());
    EXPECT_EQ(exchange(0), 0x00);
    port.run(100 * kMicrosecond);
    EXPECT_EQ(status() & 0x80, 0); // the end
}

} // namespace
} // namespace emu::zn2
