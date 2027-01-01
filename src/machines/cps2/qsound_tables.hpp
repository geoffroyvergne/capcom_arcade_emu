#pragma once

// Constants from the mask ROM of the DL-1425, the DSP that runs the QSound program. They come
// from https://github.com/ValleyBell/qsound-hle (qsound.c).
//
// BSD 3-Clause License
//
// Copyright (c) 2018, ValleyBell, Ian Karlsson
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
// * Redistributions of source code must retain the above copyright notice, this
//   list of conditions and the following disclaimer.
//
// * Redistributions in binary form must reproduce the above copyright notice,
//   this list of conditions and the following disclaimer in the documentation
//   and/or other materials provided with the distribution.
//
// * Neither the name of the copyright holder nor the names of its
//   contributors may be used to endorse or promote products derived from
//   this software without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
// DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
// FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
// DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
// SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
// CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
// OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
// OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

#include <array>
#include <cstdint>

namespace emu::cps2::qsound_tables {

// Levels of the left speaker for each pan position, from left to right; the right speaker
// uses the mirrored position. Sounds are subtracted, so levels are negative; unity is -16384.
inline constexpr std::array<int16_t, 33> kDryMix{
    -16384, -16384, -16384, -16384, -16384, -16384, -16384, -16384, -16384, -16384, -16384,
    -16384, -16384, -16384, -16384, -16384, -16384, -14746, -13107, -11633, -10486, -9175, -8520,
    -7209, -6226, -5226, -4588, -3768, -3277, -2703, -2130, -1802, 0,
};

// Same, for the part that goes through the spatial filters.
inline constexpr std::array<int16_t, 33> kWetMix{
    0, -1638, -1966, -2458, -2949, -3441, -4096, -4669, -4915, -5120, -5489, -6144, -7537, -8831,
    -9339, -9830, -10240, -10322, -10486, -10568, -10650, -11796, -12288, -12288, -12534, -12648,
    -12780, -12829, -12943, -13107, -13418, -14090, -16384,
};

// Plain stereo panning, without spatial effect.
inline constexpr std::array<int16_t, 33> kLinearMix{
    -16379, -16338, -16257, -16135, -15973, -15772, -15531, -15251, -14934, -14580, -14189,
    -13763, -13303, -12810, -12284, -11729, -11729, -11144, -10531, -9893, -9229, -8543, -7836,
    -7109, -6364, -5604, -4829, -4043, -3246, -2442, -1631, -817, 0,
};

// Address of kFilterRom in the DSP ROM.
inline constexpr uint32_t kFilterRomStart = 0xD53;

// Filter coefficients. Filters are selected by address.
inline constexpr std::array<int16_t, 684> kFilterRom{
    0, 0, 0, 6, 44, -24, -53, -10, 59, -40, -27, 1, 39, -27, 56, 127, 174, 36, -13, 49, 212, 142,
    143, -73, -20, 66, -108, -117, -399, -265, -392, -569, -473, -71, 95, -319, -218, -230, 331,
    638, 449, 477, -180, 532, 1107, 750, 9899, 3828, -2418, 1071, -176, 191, -431, 64, 117, -150,
    -274, -97, -238, 165, 166, 250, -19, 4, 37, 204, 186, -6, 140, -77, -1, 1, 18, -10, -151,
    -149, -103, -9, 55, 23, -102, -97, -11, 13, -48, -27, 5, 18, -61, -30, 64, 72, 0, 0, 0, 0, 0,
    0, 85, 24, -76, -123, -86, -29, -14, -20, -7, 6, -28, -87, -89, -5, 100, 154, 160, 150, 118,
    41, -48, -78, -23, 59, 83, -2, -176, -333, -344, -203, -66, -39, 2, 224, 495, 495, 280, 432,
    1340, 2483, 5377, 1905, 658, 0, 97, 347, 285, 35, -95, -78, -82, -151, -192, -171, -149, -147,
    -113, -22, 71, 118, 129, 127, 110, 71, 31, 20, 36, 46, 23, -27, -63, -53, -21, -19, -60, -92,
    -69, -12, 25, 29, 30, 40, 41, 29, 30, 46, 39, -15, -74, 0, 0, 0, 0, 0, 0, 23, 42, 47, 29, 10,
    2, -14, -54, -92, -93, -70, -64, -77, -57, 18, 94, 113, 87, 69, 67, 50, 25, 29, 58, 62, 24,
    -39, -131, -256, -325, -234, -45, 58, 78, 223, 485, 496, 127, 6, 857, 2283, 2683, 4928, 1328,
    132, 79, 314, 189, -80, -90, 35, -21, -186, -195, -99, -136, -258, -189, 82, 257, 185, 53, 41,
    84, 68, 38, 63, 77, 14, -60, -71, -71, -120, -151, -84, 14, 29, -8, 7, 66, 69, 12, -3, 54, 92,
    52, -6, -15, -2, 0, 0, 0, 0, 0, 0, 2, -28, -37, -17, 0, -9, -22, -3, 35, 52, 39, 20, 7, -6, 2,
    55, 121, 129, 67, 8, 1, 9, -6, -16, 16, 66, 96, 118, 130, 75, -47, -92, 43, 223, 239, 151,
    219, 440, 475, 226, 206, 940, 2100, 2663, 4980, 865, 49, -33, 186, 231, 103, 42, 114, 191,
    184, 116, 29, -47, -72, -21, 60, 96, 68, 31, 32, 63, 87, 76, 39, 7, 14, 55, 85, 67, 18, -12,
    -3, 21, 34, 29, 6, -27, -49, -37, -2, 16, 0, -21, -16, 0, 0, 0, 0, 0, 0, 48, 7, -22, -29, -10,
    24, 54, 59, 29, -36, -117, -185, -213, -185, -99, 13, 90, 83, 24, -5, 23, 53, 47, 38, 56, 67,
    57, 75, 107, 16, -242, -440, -355, -120, -33, -47, 152, 501, 472, -57, -292, 544, 1937, 2277,
    6145, 1240, 153, 47, 200, 152, 36, 64, 134, 74, -82, -208, -266, -268, -188, -42, 65, 74, 56,
    89, 133, 114, 44, -3, -1, 17, 29, 29, -2, -76, -156, -187, -151, -85, -31, -5, 7, 20, 32, 24,
    -5, -20, 6, 48, 62, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -371, -196, -268, -512, -303, -315, -184, -76, 276, -256,
    298, 196, 990, 236, 1114, -126, 4377, 6549, 791, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, -16384, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
};

// Change of the ADPCM step size, in 1/64, for nibbles -8 to 7.
inline constexpr std::array<int16_t, 16> kAdpcmStep{
    154, 154, 128, 102, 77, 58, 58, 58, 58, 58, 58, 58, 77, 102, 128, 154,
};

} // namespace emu::cps2::qsound_tables
