include(FetchContent)

# Treat third-party headers as system headers (no warnings) where CMake supports it.
set(EMU_FETCH_OPTIONS "")
if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.25)
  list(APPEND EMU_FETCH_OPTIONS SYSTEM)
endif()
# Extracted files get the extraction time, so a version bump triggers a rebuild.
if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()

# Silences warnings in code we do not maintain, so that any warning in the build
# output comes from this project.
function(emu_silence_warnings)
  foreach(target IN LISTS ARGN)
    if(TARGET ${target})
      target_compile_options(${target} PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-w>
        $<$<CXX_COMPILER_ID:MSVC>:/w>)
    endif()
  endforeach()
endfunction()

# --- SDL2 (static) ---
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST OFF CACHE BOOL "" FORCE)
set(SDL2_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
set(SDL2_DISABLE_UNINSTALL ON CACHE BOOL "" FORCE)
FetchContent_Declare(SDL2
  URL https://github.com/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-2.32.10.tar.gz
  URL_HASH SHA256=5f5993c530f084535c65a6879e9b26ad441169b3e25d789d83287040a9ca5165
  ${EMU_FETCH_OPTIONS})
# Part of SDL2 only asks for CMake 3.5 policies, which recent versions deprecate.
set(CMAKE_POLICY_VERSION_MINIMUM 3.10)
FetchContent_MakeAvailable(SDL2)
unset(CMAKE_POLICY_VERSION_MINIMUM)
emu_silence_warnings(SDL2-static SDL2main)

# --- miniz (ZIP archives) ---
# The release archive is a single .c/.h pair without a CMakeLists.txt.
FetchContent_Declare(miniz
  URL https://github.com/richgel999/miniz/releases/download/3.1.1/miniz-3.1.1.zip
  URL_HASH SHA256=cb28402bb2af93bdc331b60d16807e89727d1712a2d0a7ba0cac79a3e406fe40)
FetchContent_MakeAvailable(miniz)
add_library(miniz STATIC ${miniz_SOURCE_DIR}/miniz.c)
target_include_directories(miniz SYSTEM PUBLIC ${miniz_SOURCE_DIR})
emu_silence_warnings(miniz)

# --- GoogleTest ---
if(BUILD_TESTING)
  set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
  set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
  FetchContent_Declare(googletest
    URL https://github.com/google/googletest/releases/download/v1.17.0/googletest-1.17.0.tar.gz
    URL_HASH SHA256=65fab701d9829d38cb77c14acdc431d2108bfdbf8979e40eb8ae567edf10b27c
    ${EMU_FETCH_OPTIONS})
  FetchContent_MakeAvailable(googletest)
  emu_silence_warnings(gtest gtest_main gmock gmock_main)
endif()
