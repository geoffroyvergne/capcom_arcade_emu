add_library(machine_cps1 STATIC cps1_bus.cpp cps1_game.cpp cps1_machine.cpp cps1_ppu.cpp
  cps1_sound.cpp cps1_tracer.cpp cps1_video_registers.cpp msm6295.cpp resampler.cpp
  tile_renderer.cpp ym2151.cpp)
target_link_libraries(machine_cps1 PUBLIC cpu_m68k cpu_z80 emu_common PRIVATE emu_warnings)
