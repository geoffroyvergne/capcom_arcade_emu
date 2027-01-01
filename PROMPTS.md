# Phase 1 : Technical base

# Prompt 1 : Initialisation CMake, SDL2 and main loop

Read CLAUDE.md and .claude/rules/cpp-emu-standards.md. 
Initialize the root CMakeLists.txt using C++20, fetching SDL2 and GoogleTest via FetchContent. 
Create the abstract base interfaces in src/common/ (IMachine, ICpu, IBus) and implement the SDL2 frontend in src/frontend/ capable of opening a window, rendering an RGBA8888 pixel buffer at 60Hz, initializing a basic audio ring-buffer, and polling keyboard/gamepad inputs. 
Verify that everything compiles cleanly with zero warnings.

# Prompt 2 : ROMs loader (MAME format)

Implement a flexible ROM loading system in src/common/rom_loader.hpp/.cpp. 
It must load binary ROM files from a directory or ZIP archive (using a lightweight library like miniz via CMake FetchContent), verify CRC32 checksums, and handle byte-swapping and interleaving (even/odd ROM chips) required by Capcom arcade hardware. 
Write unit tests in tests/common/ to verify interleaving and CRC32 validation.

# Phase 2 : Base CPU core

# Prompt 3 : Le Motorola 68000 processor (Core CPS-1 & CPS-2)

/cpu-core-dev
Implement the Motorola 68000 CPU core in src/cpu/m68k/. 
Use a 65536-entry opcode lookup table for fast decoding. Support all standard addressing modes, condition codes (X, N, Z, V, C), supervisor/user modes, exception vectors, and IPL interrupt levels (1-7). 
Each step() call must return exact clock cycles. Write comprehensive GoogleTest unit tests in tests/cpu/m68k_test.cpp covering ALU operations, branching, and stack manipulation.

# Prompt 4 : CPU Zilog Z80 (Sub systeme audio CPS-1 & CPS-2)

/cpu-core-dev
Implement the Zilog Z80 CPU core in src/cpu/z80/. 
Include primary and alternate register sets, IX/IY index registers, all standard and extended opcode tables (CB, DD, ED, FD prefixes), NMI, and interrupt modes IM0, IM1, and IM2. 
Write unit tests in tests/cpu/z80_test.cpp verifying flag behavior (including undocumented flags if needed) and interrupt handling.

# Phase 3 : Capcom CP System / CPS-1

# Prompt 5 : Main board CPS-1 and Memory Bus

/cps-hardware
Create the CPS-1 machine class in src/machines/cps1/. 
Implement the M68000 memory map (Program ROM, Work RAM, GFX RAM, CPS-A and CPS-B custom registers, and JAMMA I/O ports for Coin, Start, Joystick, and 6 buttons). 
Connect the M68000 to this bus and implement a basic debug disassembler/logger to trace the boot sequence of a CPS-1 game (like Final Fight or Street Fighter II).

# Prompt 6 : Video engine 2D CPS-1 (PPU)

/cps-hardware
Implement the CPS-1 2D video renderer (384x224 resolution) in src/machines/cps1/cps1_ppu.cpp. 
Decode the 4bpp tile graphics ROMs into a cache on startup. Render the 3 scrolling tilemap layers (Scroll 1 8x8, Scroll 2 16x16, Scroll 3 32x32), the Object (sprite 16x16) layer, and the 15-bit RGB palette RAM with layer priority registers from CPS-B. 
Output the final RGBA8888 frame to the SDL frontend.

# Prompt 7 : Audio CPS-1 (YM2151 + OKI MSM6295)

/cps-hardware
Implement the CPS-1 sound subsystem in src/machines/cps1/cps1_sound.cpp. 
Connect the Z80 CPU to its dedicated ROM/RAM, the M68000 communication latch, the Yamaha YM2151 FM synthesizer, and the OKI MSM6295 ADPCM sample player. 
Synchronize Z80 execution per scanline with the M68000 and mix the generated 44.1kHz stereo audio into the SDL audio buffer.

# Phase 4 : Capcom CP System 2 / CPS-2

# Prompt 8 : Extension CPS-2 (Decrypting & Extended Video)

/cps-hardware
Create the CPS-2 machine in src/machines/cps2/ by inheriting or sharing components from CPS-1. 
Implement the XOR/Kabuki ROM decryption layer during ROM loading (supporting standard MAME key files). 
Update the PPU to support CPS-2 specific features: per-line row scrolling, sprite priority masks, and extended palette banks.

# Prompt 9 : DSP Audio QSound (CPS-2)

/cps-hardware
Implement the Capcom QSound DSP (16-channel PCM with spatial panning and pitch control) in src/machines/cps2/qsound.cpp. 
Connect the Z80 memory map to the QSound shared RAM registers and mix its output into the SDL audio pipeline.

# Phase 5 : Capcom ZN-2 / Base PS1

# Prompt 10 : MIPS R3000A CPU

/cpu-core-dev
Implement the MIPS R3000A CPU core in src/cpu/mips_r3000a/. 
Include all 32 general-purpose registers, HI/LO multiplication registers, branch delay slots, Little-Endian load/store instructions (LWL/LWR/SWL/SWR), Coprocessor 0 (CP0) exception handling, and instruction cache emulation. 
Verify with unit tests in tests/cpu/mips_test.cpp.

# Prompt 11 : Architecture ZN-2, GTE et GPU 3D

/zn2-hardware
Create the Capcom ZN-2 machine in src/machines/zn2/. 
Implement the ZN-2 memory map (BIOS, Main RAM, Scratchpad, DMA controller, Timers, and JAMMA I/O). 
Implement the Coprocessor 2 Geometry Transformation Engine (GTE) for fixed-point 3D matrix math, and build the PS1 GPU (GP0/GP1 commands, 1MB VRAM, CLUTs, Gouraud-shaded and textured polygons) backed by an OpenGL context inside SDL2.

# Prompt 12 : Audio SPU (ZN-2) and finalization

/zn2-hardware
Implement the 24-channel ADPCM Sound Processing Unit (SPU) with ADSR envelopes and reverb for the ZN-2 machine in src/machines/zn2/zn2_spu.cpp. 
Add a CLI launcher or simple SDL UI menu in src/frontend/ allowing the user to select between CPS-1, CPS-2, and ZN-2 games at startup.
