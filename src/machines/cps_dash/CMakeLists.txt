# CPS-1 boards with the sound hardware of CPS-2.
add_library(machine_cps_dash STATIC dash_bus.cpp dash_machine.cpp kabuki.cpp)
target_link_libraries(machine_cps_dash PUBLIC machine_cps1 machine_cps2 PRIVATE emu_warnings)
