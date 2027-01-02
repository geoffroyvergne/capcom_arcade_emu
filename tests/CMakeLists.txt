include(GoogleTest)

# No display, no sound card, and only virtual gamepads: real ones are slow to open, and tests
# that run in parallel would compete for them.
set(EMU_TEST_ENVIRONMENT
  SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
  SDL_JOYSTICK_HIDAPI=0 SDL_JOYSTICK_MFI=0 SDL_JOYSTICK_IOKIT=0)

add_executable(emu_tests
  common/control_map_test.cpp
  common/rom_loader_test.cpp
  common/rom_table_test.cpp
  cpu/m68k_disassembler_test.cpp
  cpu/m68k_test.cpp
  cpu/mips_test.cpp
  cpu/z80_test.cpp
  frontend/audio_output_test.cpp
  frontend/audio_ring_buffer_test.cpp
  frontend/frame_pacer_test.cpp
  frontend/game_library_test.cpp
  frontend/input_manager_test.cpp
  frontend/menu_test.cpp
  frontend/slowdown_report_test.cpp
  frontend/video_output_test.cpp
  machines/cps1_ppu_test.cpp
  machines/cps1_sound_test.cpp
  machines/cps1_test.cpp
  machines/cps2_game_test.cpp
  machines/cps2_ppu_test.cpp
  machines/cps2_test.cpp
  machines/cps_dash_test.cpp
  machines/msm6295_test.cpp
  machines/qsound_test.cpp
  machines/resampler_test.cpp
  machines/test_pattern_machine_test.cpp
  machines/ym2151_test.cpp
  machines/zn2_devices_test.cpp
  machines/zn2_gpu_test.cpp
  machines/zn2_gte_test.cpp
  machines/zn2_spu_test.cpp
  machines/zn2_test.cpp)
target_link_libraries(emu_tests PRIVATE
  cpu_m68k cpu_mips_r3000a cpu_z80 emu_frontend
  machine_cps1 machine_cps2 machine_cps_dash machine_zn2 machine_test_pattern
  miniz emu_warnings GTest::gtest_main)
gtest_discover_tests(emu_tests PROPERTIES
  ENVIRONMENT "${EMU_TEST_ENVIRONMENT}")

# Optional: exhaustive 68000 check against external vectors. Get them with
#   git clone https://github.com/SingleStepTests/m68000
set(EMU_M68K_VECTORS_DIR "" CACHE PATH "Path to the v1 folder of SingleStepTests/m68000")
if(EMU_M68K_VECTORS_DIR)
  add_executable(m68k_conformance cpu/m68k_conformance_test.cpp)
  target_compile_definitions(m68k_conformance PRIVATE
    EMU_M68K_VECTORS_DIR="${EMU_M68K_VECTORS_DIR}")
  target_link_libraries(m68k_conformance PRIVATE cpu_m68k emu_warnings GTest::gtest_main)
  gtest_discover_tests(m68k_conformance)
endif()

# Same for the Z80 (1.4 GB): git clone https://github.com/SingleStepTests/z80
set(EMU_Z80_VECTORS_DIR "" CACHE PATH "Path to the v1 folder of SingleStepTests/z80")
if(EMU_Z80_VECTORS_DIR)
  add_executable(z80_conformance cpu/z80_conformance_test.cpp)
  target_compile_definitions(z80_conformance PRIVATE
    EMU_Z80_VECTORS_DIR="${EMU_Z80_VECTORS_DIR}")
  target_link_libraries(z80_conformance PRIVATE cpu_z80 emu_warnings GTest::gtest_main)
  gtest_discover_tests(z80_conformance)
endif()

# Same for the R3000A (25 MB): git clone https://github.com/SingleStepTests/r3000
set(EMU_MIPS_VECTORS_DIR "" CACHE PATH "Path to the v1 folder of SingleStepTests/r3000")
if(EMU_MIPS_VECTORS_DIR)
  add_executable(mips_conformance cpu/mips_conformance_test.cpp)
  target_compile_definitions(mips_conformance PRIVATE
    EMU_MIPS_VECTORS_DIR="${EMU_MIPS_VECTORS_DIR}")
  target_link_libraries(mips_conformance PRIVATE cpu_mips_r3000a emu_warnings GTest::gtest_main)
  gtest_discover_tests(mips_conformance)
endif()

# Log of the GTE of a console, from https://github.com/JaCzekanski/ps1-tests
set(EMU_GTE_LOG "" CACHE FILEPATH "Path to gte-fuzz/gte_valid_0xc0ffee_50.log of ps1-tests")
if(EMU_GTE_LOG)
  add_executable(zn2_gte_conformance machines/zn2_gte_conformance_test.cpp)
  target_compile_definitions(zn2_gte_conformance PRIVATE EMU_GTE_LOG="${EMU_GTE_LOG}")
  target_link_libraries(zn2_gte_conformance PRIVATE machine_zn2 emu_warnings GTest::gtest_main)
  gtest_discover_tests(zn2_gte_conformance)
endif()

# Full main loops.
add_test(NAME frontend_smoke COMMAND capcom_arcade_emu --test-pattern --frames 30)
add_test(NAME menu_smoke COMMAND capcom_arcade_emu --frames 30)
set_tests_properties(frontend_smoke menu_smoke PROPERTIES
  ENVIRONMENT "${EMU_TEST_ENVIRONMENT}"
  TIMEOUT 30)

# A game given by its name, its path, or both. The folders have no ROMs, so it stops there.
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/sets/sf2" "${CMAKE_CURRENT_BINARY_DIR}/sets/other")
add_test(NAME game_by_path COMMAND capcom_arcade_emu --game sets/other/)
add_test(NAME game_by_position COMMAND capcom_arcade_emu sets/other)
set_tests_properties(game_by_path game_by_position PROPERTIES
  PASS_REGULAR_EXPRESSION "other has no ROM of a known")
add_test(NAME game_by_name_and_path COMMAND capcom_arcade_emu sets/other --game sf2)
set_tests_properties(game_by_name_and_path PROPERTIES
  PASS_REGULAR_EXPRESSION "sf2e_30g.11e: not found")
add_test(NAME game_path_not_found COMMAND capcom_arcade_emu --game sets/nothing.zip)
set_tests_properties(game_path_not_found PROPERTIES
  PASS_REGULAR_EXPRESSION "Cannot find sets/nothing.zip")
add_test(NAME help_shows_controls COMMAND capcom_arcade_emu --help)
set_tests_properties(help_shows_controls PROPERTIES PASS_REGULAR_EXPRESSION "insert coin +5")
add_test(NAME game_list COMMAND capcom_arcade_emu --list)
set_tests_properties(game_list PROPERTIES PASS_REGULAR_EXPRESSION "ghouls +CPS-1: Ghouls'n Ghosts")
