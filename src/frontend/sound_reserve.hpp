#pragma once

#include <algorithm>
#include <cstddef>

namespace emu::frontend {

// How many sample pairs to keep waiting. Some sound outputs, for instance a TV, ask for more at
// once than others: the reserve grows when gaps come back soon after one another. A single
// gap, as when the window is moved, changes nothing.
class SoundReserve {
public:
    SoundReserve(std::size_t initial, std::size_t step, std::size_t maximum,
                 std::size_t memory)
        : target_(initial), step_(step), maximum_(maximum), memory_(memory),
          sinceGap_(memory) {}

    std::size_t target() const { return target_; }

    void played(std::size_t frames) { sinceGap_ = std::min(sinceGap_ + frames, memory_); }

    void gapStarted() {
        if (sinceGap_ < memory_) {
            target_ = std::min(target_ + step_, maximum_);
        }
        sinceGap_ = 0;
    }

private:
    std::size_t target_;
    std::size_t step_;
    std::size_t maximum_;
    std::size_t memory_; // a gap is forgotten after this many sample pairs
    std::size_t sinceGap_;
};

} // namespace emu::frontend
