# Abstract interfaces and ROM loading. No SDL dependency.
# Without optimization a ZN-2 frame takes three times longer than it lasts.
option(EMU_OPTIMIZE_DEBUG "Optimize the emulator in Debug builds too" ON)
if(EMU_OPTIMIZE_DEBUG AND NOT MSVC)
  add_compile_options($<$<CONFIG:Debug>:-O2>)
endif()

option(EMU_ENABLE_TRACE "Compile the debug tracing of CPU instructions and I/O accesses" ON)
add_library(emu_common STATIC common/control_map.cpp common/rom_loader.cpp common/rom_table.cpp)
target_include_directories(emu_common PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(emu_common PUBLIC EMU_ENABLE_TRACE=$<BOOL:${EMU_ENABLE_TRACE}>)
target_link_libraries(emu_common PRIVATE miniz emu_warnings)

add_subdirectory(cpu/m68k)
add_subdirectory(cpu/mips_r3000a)
add_subdirectory(cpu/z80)
add_subdirectory(machines/cps1)
add_subdirectory(machines/cps2)
add_subdirectory(machines/cps_dash)
add_subdirectory(machines/test_pattern)
add_subdirectory(machines/zn2)
add_subdirectory(frontend)
