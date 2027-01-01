# Shares the video chips, tile renderer and tracer of CPS-1.
add_library(machine_cps2 STATIC cps2_bus.cpp cps2_crypt.cpp cps2_game.cpp cps2_machine.cpp
  cps2_ppu.cpp cps2_raster.cpp cps2_sound.cpp eeprom_93c46.cpp qsound.cpp)
target_link_libraries(machine_cps2 PUBLIC machine_cps1 PRIVATE emu_warnings)
