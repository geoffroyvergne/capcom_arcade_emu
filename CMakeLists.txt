cmake_minimum_required(VERSION 3.20)
# List each static library once on the link line; Apple's linker warns otherwise.
if(POLICY CMP0156)
  cmake_policy(SET CMP0156 NEW)
endif()
project(capcom_arcade_emu VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

include(CTest) # defines BUILD_TESTING and calls enable_testing()
include(cmake/Dependencies.cmake)

# Strict warnings, linked only by our own targets so third-party code is unaffected.
add_library(emu_warnings INTERFACE)
target_compile_options(emu_warnings INTERFACE
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Werror>
  $<$<CXX_COMPILER_ID:MSVC>:/W4;/WX>)

add_subdirectory(src)

if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
