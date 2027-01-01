add_library(cpu_z80 STATIC z80.cpp z80_ops.cpp)
target_link_libraries(cpu_z80 PUBLIC emu_common PRIVATE emu_warnings)
