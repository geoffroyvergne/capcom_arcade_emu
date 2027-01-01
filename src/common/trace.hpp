#pragma once

namespace emu {

#if EMU_ENABLE_TRACE
inline constexpr bool kTraceEnabled = true;
#else
inline constexpr bool kTraceEnabled = false;
#endif

} // namespace emu

// Calls a method of a tracer, unless the pointer is null:
//     EMU_TRACE(tracer_, ioWrite(address, value));
// Compiled out, arguments included, when the EMU_ENABLE_TRACE CMake option is off.
#define EMU_TRACE(tracer, call)                                                                    \
    do {                                                                                           \
        if constexpr (::emu::kTraceEnabled) {                                                      \
            if ((tracer) != nullptr) {                                                             \
                (tracer)->call;                                                                    \
            }                                                                                      \
        }                                                                                          \
    } while (false)
