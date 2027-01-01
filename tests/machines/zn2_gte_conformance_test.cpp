// Replays a log of the GTE of a real console: gte-fuzz/gte_valid_0xc0ffee_50.log in
// https://github.com/JaCzekanski/ps1-tests
#include "machines/zn2/zn2_gte.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string>

namespace {

TEST(GteConformance, MatchesConsole) {
    std::ifstream log(EMU_GTE_LOG);
    ASSERT_TRUE(log) << EMU_GTE_LOG;
    emu::zn2::Gte gte;
    std::string line;
    std::string command;
    int count = 0;
    while (std::getline(log, line)) {
        unsigned number = 0;
        unsigned value = 0;
        unsigned sf = 0;
        unsigned lm = 0;
        unsigned tx = 0;
        unsigned vx = 0;
        unsigned mx = 0;
        if (std::sscanf(line.c_str(), "> r[%u] = 0x%x", &number, &value) == 2) {
            number < 32 ? gte.writeData(number, value) : gte.writeControl(number - 32, value);
        } else if (std::sscanf(line.c_str(), "< r[%u] = 0x%x", &number, &value) == 2) {
            EXPECT_EQ(number < 32 ? gte.readData(number) : gte.readControl(number - 32), value)
                << command << " r" << number;
        } else if (std::sscanf(line.c_str(),
                               "GTE 0x%x %*s (sf=%u, lm=%u, tx=%u, vx=%u, mx=%u)", &value, &sf,
                               &lm, &tx, &vx, &mx) == 6) {
            command = line;
            gte.execute(value | sf << 19 | lm << 10 | tx << 13 | vx << 15 | mx << 17);
            ++count;
        }
    }
    EXPECT_GT(count, 1000);
}

} // namespace
