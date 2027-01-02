#include "frontend/thread_priority.hpp"

#include "frontend/sdl_support.hpp"

#ifdef __APPLE__
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread.h>

#include <cstdint>
#endif

namespace emu::frontend {

#ifdef __APPLE__

// Ordinary threads can wake up 10 ms late on a busy Mac.
void useRealTimePriority() {
    mach_timebase_info_data_t timebase{};
    mach_timebase_info(&timebase);
    const auto ticks = [&timebase](uint64_t microseconds) {
        return static_cast<uint32_t>(microseconds * 1000 * timebase.denom / timebase.numer);
    };
    thread_time_constraint_policy_data_t policy{};
    policy.period = ticks(16'700);
    policy.computation = ticks(8'000); // a heavy ZN-2 frame
    policy.constraint = ticks(14'000);
    policy.preemptible = 1;
    const kern_return_t result = thread_policy_set(
        pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
        reinterpret_cast<thread_policy_t>(&policy), THREAD_TIME_CONSTRAINT_POLICY_COUNT);
    if (result != KERN_SUCCESS) {
        SDL_Log("Continuing without real-time priority (error %d)", result);
    }
}

#else

void useRealTimePriority() {
    if (SDL_SetThreadPriority(SDL_THREAD_PRIORITY_HIGH) != 0) {
        SDL_Log("Continuing with normal priority: %s", SDL_GetError());
    }
}

#endif

} // namespace emu::frontend
