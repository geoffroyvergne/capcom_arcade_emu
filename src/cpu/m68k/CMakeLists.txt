add_library(cpu_m68k STATIC m68k.cpp m68k_disassembler.cpp m68k_ops.cpp)
target_link_libraries(cpu_m68k PUBLIC emu_common PRIVATE emu_warnings)
