# PlayStation hardware with the sound board of CPS-2.
add_library(machine_zn2 STATIC
  zn2_bus.cpp zn2_dma.cpp zn2_game.cpp zn2_gpu.cpp zn2_gte.cpp zn2_machine.cpp zn2_rasterizer.cpp
  zn2_serial.cpp zn2_spu.cpp zn2_timers.cpp)
target_link_libraries(machine_zn2 PUBLIC cpu_mips_r3000a machine_cps2 PRIVATE emu_warnings)
