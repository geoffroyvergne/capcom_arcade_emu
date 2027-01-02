add_library(emu_frontend STATIC
  application.cpp
  audio_output.cpp
  frame_pacer.cpp
  game_library.cpp
  input_manager.cpp
  menu.cpp
  menu_screen.cpp
  slowdown_report.cpp
  thread_priority.cpp
  video_output.cpp)
target_link_libraries(emu_frontend PUBLIC emu_common SDL2::SDL2-static
  PRIVATE machine_cps1 machine_cps2 machine_zn2 emu_warnings)

add_executable(capcom_arcade_emu main.cpp)
target_link_libraries(capcom_arcade_emu PRIVATE
  emu_frontend machine_cps1 machine_cps2 machine_cps_dash machine_test_pattern emu_warnings)
