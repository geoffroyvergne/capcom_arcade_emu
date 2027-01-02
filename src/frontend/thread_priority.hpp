#pragma once

namespace emu::frontend {

// Asks the system to wake the calling thread on time even when the computer is busy. For a
// thread that works for a part of each frame and then sleeps. Failure is not fatal.
void useRealTimePriority();

} // namespace emu::frontend
