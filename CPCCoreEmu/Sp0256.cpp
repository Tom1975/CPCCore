#include "stdafx.h"
#include "Sp0256.h"

#include <algorithm>
#include <cstring>

#include "CRC.h"
#include "StateStream.h"

// The tables and the coding of the instructions come from the SP0256 model of Joe Zbiciak, as in MAME
// src/devices/sound/sp0256.cpp :
//
//    license:BSD-3-Clause
//    copyright-holders:Joseph Zbiciak,Tim Lindner
//
//    Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
//    following conditions are met : redistributions of source code must retain the above copyright notice, this list
//    of conditions and the following disclaimer ; redistributions in binary form must reproduce the above copyright
//    notice, this list of conditions and the following disclaimer in the documentation and/or other materials provided
//    with the distribution ; neither the name of the copyright holder nor the names of its contributors may be used to
//    endorse or promote products derived from this software without specific prior written permission.
//    THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED
//    WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
//    PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT,
//    INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
//    SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
//    THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING
//    IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

namespace
{
   constexpr int kPerPause = 64;   // equivalent period of a pause
   constexpr int kPerNoise = 64;   // the filter memory is cleared every 64 samples of noise

   // Coefficient quantisation table (SP0250 data sheet)
   constexpr int16_t kQuant[128] =
{
            0,      9,      17,     25,     33,     41,     49,     57,
            65,     73,     81,     89,     97,     105,    113,    121,
            129,    137,    145,    153,    161,    169,    177,    185,
            193,    201,    209,    217,    225,    233,    241,    249,
            257,    265,    273,    281,    289,    297,    301,    305,
            309,    313,    317,    321,    325,    329,    333,    337,
            341,    345,    349,    353,    357,    361,    365,    369,
            373,    377,    381,    385,    389,    393,    397,    401,
            405,    409,    413,    417,    421,    425,    427,    429,
            431,    433,    435,    437,    439,    441,    443,    445,
            447,    449,    451,    453,    455,    457,    459,    461,
            463,    465,    467,    469,    471,    473,    475,    477,
            479,    481,    482,    483,    484,    485,    486,    487,
            488,    489,    490,    491,    492,    493,    494,    495,
            496,    497,    498,    499,    500,    501,    502,    503,
            504,    505,    506,    507,    508,    509,    510,    511
        };

   // Data format of the instructions that load the filter (Zbiciak) : length 4 bits, left shift 4 bits, register
   // 4 bits, delta (sign extended and added), field (replaces the high bits), clear B5 / F5, clear all
   constexpr uint16_t CR(int l, int s, int p, int d, int f, int c5, int ca)
   {
      return static_cast<uint16_t>((l & 15) | ((s & 15) << 4) | ((p & 15) << 8) | ((d & 1) << 12) | ((f & 1) << 13)
                                   | ((c5 & 1) << 14) | ((ca & 1) << 15));
   }
   constexpr uint16_t CR_DELTA = 1 << 12;
   constexpr uint16_t CR_FIELD = 1 << 13;
   constexpr uint16_t CR_CLR5 = 1 << 14;
   constexpr uint16_t CR_CLRA = 1 << 15;
   enum { AM = 0, PR, B0, F0, B1, F1, B2, F2, B3, F3, B4, F4, B5, F5, IA, IP };

   const uint16_t kDataFormat[] =
{
    /* -------------------------------------------------------------------- */
    /*  OPCODE 1111: PAUSE                                                  */
    /* -------------------------------------------------------------------- */
    /*    0 */  CR( 0,  0,  0,  0,  0,  0,  1),     /*  Clear all   */

    /* -------------------------------------------------------------------- */
    /*  Opcode 0001: LOADALL                                                */
    /* -------------------------------------------------------------------- */
                /* All modes                */
    /*    1 */  CR( 8,  0,  AM, 0,  0,  0,  1),     /*  Amplitude   */
    /*    2 */  CR( 8,  0,  PR, 0,  0,  0,  0),     /*  Period      */
    /*    3 */  CR( 8,  0,  B0, 0,  0,  0,  0),     /*  B0          */
    /*    4 */  CR( 8,  0,  F0, 0,  0,  0,  0),     /*  F0          */
    /*    5 */  CR( 8,  0,  B1, 0,  0,  0,  0),     /*  B1          */
    /*    6 */  CR( 8,  0,  F1, 0,  0,  0,  0),     /*  F1          */
    /*    7 */  CR( 8,  0,  B2, 0,  0,  0,  0),     /*  B2          */
    /*    8 */  CR( 8,  0,  F2, 0,  0,  0,  0),     /*  F2          */
    /*    9 */  CR( 8,  0,  B3, 0,  0,  0,  0),     /*  B3          */
    /*   10 */  CR( 8,  0,  F3, 0,  0,  0,  0),     /*  F3          */
    /*   11 */  CR( 8,  0,  B4, 0,  0,  0,  0),     /*  B4          */
    /*   12 */  CR( 8,  0,  F4, 0,  0,  0,  0),     /*  F4          */
    /*   13 */  CR( 8,  0,  B5, 0,  0,  0,  0),     /*  B5          */
    /*   14 */  CR( 8,  0,  F5, 0,  0,  0,  0),     /*  F5          */
                /* Mode 01 and 11 only      */
    /*   15 */  CR( 8,  0,  IA, 0,  0,  0,  0),     /*  Amp Interp  */
    /*   16 */  CR( 8,  0,  IP, 0,  0,  0,  0),     /*  Pit Interp  */

    /* -------------------------------------------------------------------- */
    /*  Opcode 0100: LOAD_4                                                 */
    /* -------------------------------------------------------------------- */
                /* Mode 00 and 01           */
    /*   17 */  CR( 6,  2,  AM, 0,  0,  0,  1),     /*  Amplitude   */
    /*   18 */  CR( 8,  0,  PR, 0,  0,  0,  0),     /*  Period      */
    /*   19 */  CR( 4,  3,  B3, 0,  0,  0,  0),     /*  B3 (S=0)    */
    /*   20 */  CR( 6,  2,  F3, 0,  0,  0,  0),     /*  F3          */
    /*   21 */  CR( 7,  1,  B4, 0,  0,  0,  0),     /*  B4          */
    /*   22 */  CR( 6,  2,  F4, 0,  0,  0,  0),     /*  F4          */
                /* Mode 01 only             */
    /*   23 */  CR( 8,  0,  B5, 0,  0,  0,  0),     /*  B5          */
    /*   24 */  CR( 8,  0,  F5, 0,  0,  0,  0),     /*  F5          */

                /* Mode 10 and 11           */
    /*   25 */  CR( 6,  2,  AM, 0,  0,  0,  1),     /*  Amplitude   */
    /*   26 */  CR( 8,  0,  PR, 0,  0,  0,  0),     /*  Period      */
    /*   27 */  CR( 6,  1,  B3, 0,  0,  0,  0),     /*  B3 (S=0)    */
    /*   28 */  CR( 7,  1,  F3, 0,  0,  0,  0),     /*  F3          */
    /*   29 */  CR( 8,  0,  B4, 0,  0,  0,  0),     /*  B4          */
    /*   30 */  CR( 8,  0,  F4, 0,  0,  0,  0),     /*  F4          */
                /* Mode 11 only             */
    /*   31 */  CR( 8,  0,  B5, 0,  0,  0,  0),     /*  B5          */
    /*   32 */  CR( 8,  0,  F5, 0,  0,  0,  0),     /*  F5          */

    /* -------------------------------------------------------------------- */
    /*  Opcode 0110: SETMSB_6                                               */
    /* -------------------------------------------------------------------- */
                /* Mode 00 only             */
    /*   33 */  CR( 0,  0,  0,  0,  0,  1,  0),     /*  Clear 5     */
                /* Mode 00 and 01           */
    /*   34 */  CR( 6,  2,  AM, 0,  0,  0,  0),     /*  Amplitude   */
    /*   35 */  CR( 6,  2,  F3, 0,  1,  0,  0),     /*  F3 (5 MSBs) */
    /*   36 */  CR( 6,  2,  F4, 0,  1,  0,  0),     /*  F4 (5 MSBs) */
                /* Mode 01 only             */
    /*   37 */  CR( 8,  0,  F5, 0,  1,  0,  0),     /*  F5 (5 MSBs) */

                /* Mode 10 only             */
    /*   38 */  CR( 0,  0,  0,  0,  0,  1,  0),     /*  Clear 5     */
                /* Mode 10 and 11           */
    /*   39 */  CR( 6,  2,  AM, 0,  0,  0,  0),     /*  Amplitude   */
    /*   40 */  CR( 7,  1,  F3, 0,  1,  0,  0),     /*  F3 (6 MSBs) */
    /*   41 */  CR( 8,  0,  F4, 0,  1,  0,  0),     /*  F4 (6 MSBs) */
                /* Mode 11 only             */
    /*   42 */  CR( 8,  0,  F5, 0,  1,  0,  0),     /*  F5 (6 MSBs) */

    /*   43 */  0,  /* unused */
    /*   44 */  0,  /* unused */

    /* -------------------------------------------------------------------- */
    /*  Opcode 1001: DELTA_9                                                */
    /* -------------------------------------------------------------------- */
                /* Mode 00 and 01           */
    /*   45 */  CR( 4,  2,  AM, 1,  0,  0,  0),     /*  Amplitude   */
    /*   46 */  CR( 5,  0,  PR, 1,  0,  0,  0),     /*  Period      */
    /*   47 */  CR( 3,  4,  B0, 1,  0,  0,  0),     /*  B0 4 MSBs   */
    /*   48 */  CR( 3,  3,  F0, 1,  0,  0,  0),     /*  F0 5 MSBs   */
    /*   49 */  CR( 3,  4,  B1, 1,  0,  0,  0),     /*  B1 4 MSBs   */
    /*   50 */  CR( 3,  3,  F1, 1,  0,  0,  0),     /*  F1 5 MSBs   */
    /*   51 */  CR( 3,  4,  B2, 1,  0,  0,  0),     /*  B2 4 MSBs   */
    /*   52 */  CR( 3,  3,  F2, 1,  0,  0,  0),     /*  F2 5 MSBs   */
    /*   53 */  CR( 3,  3,  B3, 1,  0,  0,  0),     /*  B3 5 MSBs   */
    /*   54 */  CR( 4,  2,  F3, 1,  0,  0,  0),     /*  F3 6 MSBs   */
    /*   55 */  CR( 4,  1,  B4, 1,  0,  0,  0),     /*  B4 7 MSBs   */
    /*   56 */  CR( 4,  2,  F4, 1,  0,  0,  0),     /*  F4 6 MSBs   */
                /* Mode 01 only             */
    /*   57 */  CR( 5,  0,  B5, 1,  0,  0,  0),     /*  B5 8 MSBs   */
    /*   58 */  CR( 5,  0,  F5, 1,  0,  0,  0),     /*  F5 8 MSBs   */

                /* Mode 10 and 11           */
    /*   59 */  CR( 4,  2,  AM, 1,  0,  0,  0),     /*  Amplitude   */
    /*   60 */  CR( 5,  0,  PR, 1,  0,  0,  0),     /*  Period      */
    /*   61 */  CR( 4,  1,  B0, 1,  0,  0,  0),     /*  B0 7 MSBs   */
    /*   62 */  CR( 4,  2,  F0, 1,  0,  0,  0),     /*  F0 6 MSBs   */
    /*   63 */  CR( 4,  1,  B1, 1,  0,  0,  0),     /*  B1 7 MSBs   */
    /*   64 */  CR( 4,  2,  F1, 1,  0,  0,  0),     /*  F1 6 MSBs   */
    /*   65 */  CR( 4,  1,  B2, 1,  0,  0,  0),     /*  B2 7 MSBs   */
    /*   66 */  CR( 4,  2,  F2, 1,  0,  0,  0),     /*  F2 6 MSBs   */
    /*   67 */  CR( 4,  1,  B3, 1,  0,  0,  0),     /*  B3 7 MSBs   */
    /*   68 */  CR( 5,  1,  F3, 1,  0,  0,  0),     /*  F3 7 MSBs   */
    /*   69 */  CR( 5,  0,  B4, 1,  0,  0,  0),     /*  B4 8 MSBs   */
    /*   70 */  CR( 5,  0,  F4, 1,  0,  0,  0),     /*  F4 8 MSBs   */
                /* Mode 11 only             */
    /*   71 */  CR( 5,  0,  B5, 1,  0,  0,  0),     /*  B5 8 MSBs   */
    /*   72 */  CR( 5,  0,  F5, 1,  0,  0,  0),     /*  F5 8 MSBs   */

    /* -------------------------------------------------------------------- */
    /*  Opcode 1010: SETMSB_A                                               */
    /* -------------------------------------------------------------------- */
                /* Mode 00 only             */
    /*   73 */  CR( 0,  0,  0,  0,  0,  1,  0),     /*  Clear 5     */
                /* Mode 00 and 01           */
    /*   74 */  CR( 6,  2,  AM, 0,  0,  0,  0),     /*  Amplitude   */
    /*   75 */  CR( 5,  3,  F0, 0,  1,  0,  0),     /*  F0 (5 MSBs) */
    /*   76 */  CR( 5,  3,  F1, 0,  1,  0,  0),     /*  F1 (5 MSBs) */
    /*   77 */  CR( 5,  3,  F2, 0,  1,  0,  0),     /*  F2 (5 MSBs) */

                /* Mode 10 only             */
    /*   78 */  CR( 0,  0,  0,  0,  0,  1,  0),     /*  Clear 5     */
                /* Mode 10 and 11           */
    /*   79 */  CR( 6,  2,  AM, 0,  0,  0,  0),     /*  Amplitude   */
    /*   80 */  CR( 6,  2,  F0, 0,  1,  0,  0),     /*  F0 (6 MSBs) */
    /*   81 */  CR( 6,  2,  F1, 0,  1,  0,  0),     /*  F1 (6 MSBs) */
    /*   82 */  CR( 6,  2,  F2, 0,  1,  0,  0),     /*  F2 (6 MSBs) */

    /* -------------------------------------------------------------------- */
    /*  Opcode 0010: LOAD_2  Mode 00 and 10                                 */
    /*  Opcode 1100: LOAD_C  Mode 00 and 10                                 */
    /* -------------------------------------------------------------------- */
                /* LOAD_2, LOAD_C  Mode 00  */
    /*   83 */  CR( 6,  2,  AM, 0,  0,  0,  1),     /*  Amplitude   */
    /*   84 */  CR( 8,  0,  PR, 0,  0,  0,  0),     /*  Period      */
    /*   85 */  CR( 3,  4,  B0, 0,  0,  0,  0),     /*  B0 (S=0)    */
    /*   86 */  CR( 5,  3,  F0, 0,  0,  0,  0),     /*  F0          */
    /*   87 */  CR( 3,  4,  B1, 0,  0,  0,  0),     /*  B1 (S=0)    */
    /*   88 */  CR( 5,  3,  F1, 0,  0,  0,  0),     /*  F1          */
    /*   89 */  CR( 3,  4,  B2, 0,  0,  0,  0),     /*  B2 (S=0)    */
    /*   90 */  CR( 5,  3,  F2, 0,  0,  0,  0),     /*  F2          */
    /*   91 */  CR( 4,  3,  B3, 0,  0,  0,  0),     /*  B3 (S=0)    */
    /*   92 */  CR( 6,  2,  F3, 0,  0,  0,  0),     /*  F3          */
    /*   93 */  CR( 7,  1,  B4, 0,  0,  0,  0),     /*  B4          */
    /*   94 */  CR( 6,  2,  F4, 0,  0,  0,  0),     /*  F4          */
                /* LOAD_2 only              */
    /*   95 */  CR( 5,  0,  IA, 0,  0,  0,  0),     /*  Ampl. Intr. */
    /*   96 */  CR( 5,  0,  IP, 0,  0,  0,  0),     /*  Per. Intr.  */

                /* LOAD_2, LOAD_C  Mode 10  */
    /*   97 */  CR( 6,  2,  AM, 0,  0,  0,  1),     /*  Amplitude   */
    /*   98 */  CR( 8,  0,  PR, 0,  0,  0,  0),     /*  Period      */
    /*   99 */  CR( 6,  1,  B0, 0,  0,  0,  0),     /*  B0 (S=0)    */
    /*  100 */  CR( 6,  2,  F0, 0,  0,  0,  0),     /*  F0          */
    /*  101 */  CR( 6,  1,  B1, 0,  0,  0,  0),     /*  B1 (S=0)    */
    /*  102 */  CR( 6,  2,  F1, 0,  0,  0,  0),     /*  F1          */
    /*  103 */  CR( 6,  1,  B2, 0,  0,  0,  0),     /*  B2 (S=0)    */
    /*  104 */  CR( 6,  2,  F2, 0,  0,  0,  0),     /*  F2          */
    /*  105 */  CR( 6,  1,  B3, 0,  0,  0,  0),     /*  B3 (S=0)    */
    /*  106 */  CR( 7,  1,  F3, 0,  0,  0,  0),     /*  F3          */
    /*  107 */  CR( 8,  0,  B4, 0,  0,  0,  0),     /*  B4          */
    /*  108 */  CR( 8,  0,  F4, 0,  0,  0,  0),     /*  F4          */
                /* LOAD_2 only              */
    /*  109 */  CR( 5,  0,  IA, 0,  0,  0,  0),     /*  Ampl. Intr. */
    /*  110 */  CR( 5,  0,  IP, 0,  0,  0,  0),     /*  Per. Intr.  */

    /* -------------------------------------------------------------------- */
    /*  OPCODE 1101: DELTA_D                                                */
    /* -------------------------------------------------------------------- */
                /* Mode 00 and 01           */
    /*  111 */  CR( 4,  2,  AM, 1,  0,  0,  0),     /*  Amplitude   */
    /*  112 */  CR( 5,  0,  PR, 1,  0,  0,  0),     /*  Period      */
    /*  113 */  CR( 3,  3,  B3, 1,  0,  0,  0),     /*  B3 5 MSBs   */
    /*  114 */  CR( 4,  2,  F3, 1,  0,  0,  0),     /*  F3 6 MSBs   */
    /*  115 */  CR( 4,  1,  B4, 1,  0,  0,  0),     /*  B4 7 MSBs   */
    /*  116 */  CR( 4,  2,  F4, 1,  0,  0,  0),     /*  F4 6 MSBs   */
                /* Mode 01 only             */
    /*  117 */  CR( 5,  0,  B5, 1,  0,  0,  0),     /*  B5 8 MSBs   */
    /*  118 */  CR( 5,  0,  F5, 1,  0,  0,  0),     /*  F5 8 MSBs   */

                /* Mode 10 and 11           */
    /*  119 */  CR( 4,  2,  AM, 1,  0,  0,  0),     /*  Amplitude   */
    /*  120 */  CR( 5,  0,  PR, 1,  0,  0,  0),     /*  Period      */
    /*  121 */  CR( 4,  1,  B3, 1,  0,  0,  0),     /*  B3 7 MSBs   */
    /*  122 */  CR( 5,  1,  F3, 1,  0,  0,  0),     /*  F3 7 MSBs   */
    /*  123 */  CR( 5,  0,  B4, 1,  0,  0,  0),     /*  B4 8 MSBs   */
    /*  124 */  CR( 5,  0,  F4, 1,  0,  0,  0),     /*  F4 8 MSBs   */
                /* Mode 11 only             */
    /*  125 */  CR( 5,  0,  B5, 1,  0,  0,  0),     /*  B5 8 MSBs   */
    /*  126 */  CR( 5,  0,  F5, 1,  0,  0,  0),     /*  F5 8 MSBs   */

    /* -------------------------------------------------------------------- */
    /*  OPCODE 1110: LOAD_E                                                 */
    /* -------------------------------------------------------------------- */
    /*  127 */  CR( 6,  2,  AM, 0,  0,  0,  0),     /*  Amplitude   */
    /*  128 */  CR( 8,  0,  PR, 0,  0,  0,  0),     /*  Period      */

    /* -------------------------------------------------------------------- */
    /*  Opcode 0010: LOAD_2  Mode 01 and 11                                 */
    /*  Opcode 1100: LOAD_C  Mode 01 and 11                                 */
    /* -------------------------------------------------------------------- */
                /* LOAD_2, LOAD_C  Mode 01  */
    /*  129 */  CR( 6,  2,  AM, 0,  0,  0,  1),     /*  Amplitude   */
    /*  130 */  CR( 8,  0,  PR, 0,  0,  0,  0),     /*  Period      */
    /*  131 */  CR( 3,  4,  B0, 0,  0,  0,  0),     /*  B0 (S=0)    */
    /*  132 */  CR( 5,  3,  F0, 0,  0,  0,  0),     /*  F0          */
    /*  133 */  CR( 3,  4,  B1, 0,  0,  0,  0),     /*  B1 (S=0)    */
    /*  134 */  CR( 5,  3,  F1, 0,  0,  0,  0),     /*  F1          */
    /*  135 */  CR( 3,  4,  B2, 0,  0,  0,  0),     /*  B2 (S=0)    */
    /*  136 */  CR( 5,  3,  F2, 0,  0,  0,  0),     /*  F2          */
    /*  137 */  CR( 4,  3,  B3, 0,  0,  0,  0),     /*  B3 (S=0)    */
    /*  138 */  CR( 6,  2,  F3, 0,  0,  0,  0),     /*  F3          */
    /*  139 */  CR( 7,  1,  B4, 0,  0,  0,  0),     /*  B4          */
    /*  140 */  CR( 6,  2,  F4, 0,  0,  0,  0),     /*  F4          */
    /*  141 */  CR( 8,  0,  B5, 0,  0,  0,  0),     /*  B5          */
    /*  142 */  CR( 8,  0,  F5, 0,  0,  0,  0),     /*  F5          */
                /* LOAD_2 only              */
    /*  143 */  CR( 5,  0,  IA, 0,  0,  0,  0),     /*  Ampl. Intr. */
    /*  144 */  CR( 5,  0,  IP, 0,  0,  0,  0),     /*  Per. Intr.  */

                /* LOAD_2, LOAD_C  Mode 11  */
    /*  145 */  CR( 6,  2,  AM, 0,  0,  0,  1),     /*  Amplitude   */
    /*  146 */  CR( 8,  0,  PR, 0,  0,  0,  0),     /*  Period      */
    /*  147 */  CR( 6,  1,  B0, 0,  0,  0,  0),     /*  B0 (S=0)    */
    /*  148 */  CR( 6,  2,  F0, 0,  0,  0,  0),     /*  F0          */
    /*  149 */  CR( 6,  1,  B1, 0,  0,  0,  0),     /*  B1 (S=0)    */
    /*  150 */  CR( 6,  2,  F1, 0,  0,  0,  0),     /*  F1          */
    /*  151 */  CR( 6,  1,  B2, 0,  0,  0,  0),     /*  B2 (S=0)    */
    /*  152 */  CR( 6,  2,  F2, 0,  0,  0,  0),     /*  F2          */
    /*  153 */  CR( 6,  1,  B3, 0,  0,  0,  0),     /*  B3 (S=0)    */
    /*  154 */  CR( 7,  1,  F3, 0,  0,  0,  0),     /*  F3          */
    /*  155 */  CR( 8,  0,  B4, 0,  0,  0,  0),     /*  B4          */
    /*  156 */  CR( 8,  0,  F4, 0,  0,  0,  0),     /*  F4          */
    /*  157 */  CR( 8,  0,  B5, 0,  0,  0,  0),     /*  B5          */
    /*  158 */  CR( 8,  0,  F5, 0,  0,  0,  0),     /*  F5          */
                /* LOAD_2 only              */
    /*  159 */  CR( 5,  0,  IA, 0,  0,  0,  0),     /*  Ampl. Intr. */
    /*  160 */  CR( 5,  0,  IP, 0,  0,  0,  0),     /*  Per. Intr.  */

    /* -------------------------------------------------------------------- */
    /*  Opcode 0011: SETMSB_3                                               */
    /*  Opcode 0101: SETMSB_5                                               */
    /* -------------------------------------------------------------------- */
                /* Mode 00 only             */
    /*  161 */  CR( 0,  0,  0,  0,  0,  1,  0),     /*  Clear 5     */
                /* Mode 00 and 01           */
    /*  162 */  CR( 6,  2,  AM, 0,  0,  0,  0),     /*  Amplitude   */
    /*  163 */  CR( 8,  0,  PR, 0,  0,  0,  0),     /*  Period      */
    /*  164 */  CR( 5,  3,  F0, 0,  1,  0,  0),     /*  F0 (5 MSBs) */
    /*  165 */  CR( 5,  3,  F1, 0,  1,  0,  0),     /*  F1 (5 MSBs) */
    /*  166 */  CR( 5,  3,  F2, 0,  1,  0,  0),     /*  F2 (5 MSBs) */
                /* SETMSB_3 only            */
    /*  167 */  CR( 5,  0,  IA, 0,  0,  0,  0),     /*  Ampl. Intr. */
    /*  168 */  CR( 5,  0,  IP, 0,  0,  0,  0),     /*  Per. Intr.  */

                /* Mode 10 only             */
    /*  169 */  CR( 0,  0,  0,  0,  0,  1,  0),     /*  Clear 5     */
                /* Mode 10 and 11           */
    /*  170 */  CR( 6,  2,  AM, 0,  0,  0,  0),     /*  Amplitude   */
    /*  171 */  CR( 8,  0,  PR, 0,  0,  0,  0),     /*  Period      */
    /*  172 */  CR( 6,  2,  F0, 0,  1,  0,  0),     /*  F0 (6 MSBs) */
    /*  173 */  CR( 6,  2,  F1, 0,  1,  0,  0),     /*  F1 (6 MSBs) */
    /*  174 */  CR( 6,  2,  F2, 0,  1,  0,  0),     /*  F2 (6 MSBs) */
                /* SETMSB_3 only            */
    /*  175 */  CR( 5,  0,  IA, 0,  0,  0,  0),     /*  Ampl. Intr. */
    /*  176 */  CR( 5,  0,  IP, 0,  0,  0,  0),     /*  Per. Intr.  */
};

   // First and last entry of kDataFormat for each opcode (rows in the order of the opcode value ; the comments give
   // the opcode bits in the order they are read) and each mode (00, 01, 10, 11)
   const int16_t kDataIndex[16 * 8] =
{
    /*  OPCODE 0000 */      -1, -1,     -1, -1,     -1, -1,     -1, -1,
    /*  OPCODE 1000 */      -1, -1,     -1, -1,     -1, -1,     -1, -1,
    /*  OPCODE 0100 */      17, 22,     17, 24,     25, 30,     25, 32,
    /*  OPCODE 1100 */      83, 94,     129,142,    97, 108,    145,158,
    /*  OPCODE 0010 */      83, 96,     129,144,    97, 110,    145,160,
    /*  OPCODE 1010 */      73, 77,     74, 77,     78, 82,     79, 82,
    /*  OPCODE 0110 */      33, 36,     34, 37,     38, 41,     39, 42,
    /*  OPCODE 1110 */      127,128,    127,128,    127,128,    127,128,
    /*  OPCODE 0001 */      1,  14,     1,  16,     1,  14,     1,  16,
    /*  OPCODE 1001 */      45, 56,     45, 58,     59, 70,     59, 72,
    /*  OPCODE 0101 */      161,166,    162,166,    169,174,    170,174,
    /*  OPCODE 1101 */      111,116,    111,118,    119,124,    119,126,
    /*  OPCODE 0011 */      161,168,    162,168,    169,176,    170,176,
    /*  OPCODE 1011 */      -1, -1,     -1, -1,     -1, -1,     -1, -1,
    /*  OPCODE 0111 */      -1, -1,     -1, -1,     -1, -1,     -1, -1,
    /*  OPCODE 1111 */      0,  0,      0,  0,      0,  0,      0,  0
};

   uint32_t BitReverse32(uint32_t value)
   {
      value = ((value & 0xFFFF0000) >> 16) | ((value & 0x0000FFFF) << 16);
      value = ((value & 0xFF00FF00) >> 8) | ((value & 0x00FF00FF) << 8);
      value = ((value & 0xF0F0F0F0) >> 4) | ((value & 0x0F0F0F0F) << 4);
      value = ((value & 0xCCCCCCCC) >> 2) | ((value & 0x33333333) << 2);
      value = ((value & 0xAAAAAAAA) >> 1) | ((value & 0x55555555) << 1);
      return value;
   }
}

Sp0256::Sp0256() : rom_(0x10000, 0)
{
   Reset();
}

bool Sp0256::SetRom(const unsigned char* data, size_t size)
{
   std::fill(rom_.begin(), rom_.end(), 0);
   has_rom_ = data != nullptr && size == kRomSize;
   rom_crc_ = 0;
   if (!has_rom_)
      return false;
   memcpy(rom_.data() + kRomBase, data, kRomSize);
   rom_crc_ = CRC::ComputeCrc32(0xEDB88320, data, static_cast<unsigned int>(size));
   return true;
}

void Sp0256::Reset()
{
   pending_ = false;
   sby_ = true;
   buffer_ = 0;
   ald_ = 0;
   taken_ = false;
   phase_ = 0;
   take_at_ = -1;
   halted_ = true;
   pc_ = 0;
   stack_ = 0;
   mode_ = 0;
   page_ = kRomBase << 3;
   silent_ = true;
   repeat_ = -1;
   count_ = 0;
   period_ = 0;
   lfsr_ = 1;
   amplitude_ = 0;
   memset(f_coef_, 0, sizeof f_coef_);
   memset(b_coef_, 0, sizeof b_coef_);
   memset(z_, 0, sizeof z_);
   memset(r_, 0, sizeof r_);
   interpolate_ = false;
   output_ = 0;
}

void Sp0256::Load(unsigned char address)
{
   // The load buffer holds one address : a load while LRQ is high is lost
   if (pending_)
      return;
   pending_ = true;
   buffer_ = address << 4;   // 2 bytes per entry, in bits
   sby_ = false;
}

uint32_t Sp0256::Bits(int length)
{
   // Two bytes around the bit pointer, read from bit 0 of each byte
   const uint32_t d0 = rom_[(pc_ >> 3) & 0xFFFF];
   const uint32_t d1 = rom_[((pc_ + 8) >> 3) & 0xFFFF];
   const uint32_t data = ((d1 << 8) | d0) >> (pc_ & 7);
   pc_ += length;
   return data & ((1u << length) - 1);
}

void Sp0256::Decode()
{
   // Amplitude : 5-bit mantissa, 3-bit exponent ; period ; the 12 coefficients through the quantisation table
   amplitude_ = (r_[AM] & 0x1F) << ((r_[AM] & 0xE0) >> 5);
   count_ = 0;
   period_ = r_[PR];
   auto quant = [](uint8_t x) { return static_cast<int16_t>((x & 0x80) ? kQuant[0x7F & -x] : -kQuant[x]); };
   for (int i = 0; i < 6; i++)
   {
      b_coef_[i] = quant(r_[B0 + 2 * i]);
      f_coef_[i] = quant(r_[F0 + 2 * i]);
   }
   interpolate_ = r_[IA] != 0 || r_[IP] != 0;
}

void Sp0256::Micro()
{
   while (repeat_ <= 0)
   {
      // Halted : the address the sequencer took from the load buffer starts the allophone
      if (halted_ && taken_)
      {
         pc_ = ald_ | (kRomBase << 3);
         halted_ = false;
         taken_ = false;
         ald_ = 0;
         memset(r_, 0, sizeof r_);
      }
      if (halted_)
      {
         // Nothing to say ; SBY unless an address waits in the load buffer. The halted sequencer looks at it at the
         // quarter packet boundaries ; no excitation meanwhile (P27) : the filter rings out
         repeat_ = 0;
         memset(r_, 0, sizeof r_);
         amplitude_ = 0;
         period_ = 0;
         sby_ = !pending_;
         return;
      }

      const uint8_t immediate = static_cast<uint8_t>(Bits(4));
      const uint8_t opcode = static_cast<uint8_t>(Bits(4));
      int repeat = 0;
      bool transfer = false;
      switch (opcode)
      {
      case 0x0:
         if (immediate != 0)
         {
            page_ = BitReverse32(immediate) >> 13;   // SETPAGE
         }
         else
         {
            // RTS, or HLT when nothing was pushed
            const int target = stack_;
            stack_ = 0;
            halted_ = target == 0;
            pc_ = target;
            transfer = true;
         }
         break;
      case 0xE:   // JMP
      case 0xD:   // JSR
      {
         const uint32_t target = page_ | (BitReverse32(immediate) >> 17) | (BitReverse32(Bits(8)) >> 21);
         if (opcode == 0xD) stack_ = (pc_ + 7) & ~7;
         pc_ = static_cast<int>(target);
         transfer = true;
         break;
      }
      case 0x1:   // SETMODE : the mode and the 2 MSBs of the next repeat count
         mode_ = ((immediate & 8) >> 2) | (immediate & 4) | ((immediate & 3) << 4);
         break;
      default:
         repeat = immediate | (mode_ & 0x30);
         break;
      }
      if (opcode != 1) mode_ &= 0xF;
      if (transfer || repeat == 0)
         continue;

      repeat_ = repeat + 1;
      int i = (opcode << 3) | (mode_ & 6);
      const int first = kDataIndex[i];
      const int last = kDataIndex[i + 1];
      for (i = first; first >= 0 && i <= last; i++)
      {
         const uint16_t cr = kDataFormat[i];
         const int length = cr & 15;
         const int shift = (cr >> 4) & 15;
         const int reg = (cr >> 8) & 15;
         if (cr & CR_CLRA)
         {
            memset(r_, 0, sizeof r_);
            silent_ = true;
         }
         if (cr & CR_CLR5)
            r_[B5] = r_[F5] = 0;
         if (length == 0)
            continue;
         // The field, sign extended for a delta, shifted to its place in the 8-bit register (modulo 256)
         uint32_t field = Bits(length);
         if ((cr & CR_DELTA) && (field & (1u << (length - 1))))
            field |= ~0u << length;
         const uint8_t value = static_cast<uint8_t>(field << shift);
         silent_ = false;
         if (cr & CR_FIELD)
         {
            r_[reg] = static_cast<uint8_t>((r_[reg] & ~(~0u << shift)) | value);
         }
         else if (cr & CR_DELTA)
         {
            r_[reg] = static_cast<uint8_t>(r_[reg] + value);
         }
         else
         {
            r_[reg] = static_cast<uint8_t>(value);
         }
      }
      if (opcode == 0xF)
      {
         silent_ = true;
         r_[PR] = kPerPause;
      }
      Decode();
      return;
   }
}

bool Sp0256::Filter(int16_t& out)
{
   // Excitation : an impulse every 'period' samples, or noise (LFSR x^15 + x + 1)
   bool interpolate = false;
   uint16_t sample = 0;
   if (period_ != 0)
   {
      if (count_ <= 0)
      {
         count_ += static_cast<int>(period_);
         sample = static_cast<uint16_t>(amplitude_);
         --repeat_;
         interpolate = interpolate_;
         memset(z_, 0, sizeof z_);
      }
      else
      {
         --count_;
      }
   }
   else
   {
      if (--count_ <= 0)
      {
         interpolate = interpolate_;
         count_ = kPerNoise;
         --repeat_;
         memset(z_, 0, sizeof z_);
      }
      const bool bit = (lfsr_ & 1) != 0;
      lfsr_ = (lfsr_ >> 1) ^ (bit ? 0x4001 : 0);
      sample = static_cast<uint16_t>(bit ? amplitude_ : -amplitude_);
   }
   if (interpolate)
   {
      r_[AM] = static_cast<uint8_t>(r_[AM] + r_[IA]);
      r_[PR] = static_cast<uint8_t>(r_[PR] + r_[IP]);
      amplitude_ = (r_[AM] & 0x1F) << ((r_[AM] & 0xE0) >> 5);
      period_ = r_[PR];
   }
   if (repeat_ <= 0)
      return false;
   out = Stages(sample);
   return true;
}

int16_t Sp0256::Stages(uint16_t sample)
{
   // Six second order stages (application manual form), 16-bit arithmetic
   for (int j = 0; j < 6; j++)
   {
      sample = static_cast<uint16_t>(sample + ((b_coef_[j] * z_[j][1]) >> 9));
      sample = static_cast<uint16_t>(sample + ((f_coef_[j] * z_[j][0]) >> 8));
      z_[j][1] = z_[j][0];
      z_[j][0] = static_cast<int16_t>(sample);
   }
   return static_cast<int16_t>(sample);
}

void Sp0256::OutputSample()
{
   // The microsequencer runs when the repeat count of the filter is out ; a few rounds at most give a sample
   for (int round = 0; round < 64; round++)
   {
      if (repeat_ <= 0)
         Micro();
      int16_t sample;
      if (halted_)
      {
         output_ = std::clamp(Stages(0) >> 4, -128, 127);
         return;
      }
      if (Filter(sample))
      {
         output_ = std::clamp(sample >> 4, -128, 127);
         return;
      }
   }
   output_ = 0;
}

unsigned int Sp0256::Step()
{
   if (static_cast<int>(phase_) == take_at_)
   {
      // The sequencer has read the entry : the load buffer is free again, LRQ falls
      take_at_ = -1;
      ald_ = buffer_;
      taken_ = true;
      pending_ = false;
   }
   if (phase_ % kQuarterClocks == 0)
   {
      if (phase_ == 0)
         OutputSample();
      // Quarter packet boundary : the stopped sequencer looks at the load buffer
      if (halted_ && !taken_ && pending_ && take_at_ < 0)
         take_at_ = static_cast<int>(phase_ + kTakeClocks);
   }
   // The next event : the address taken, or the next quarter packet boundary
   unsigned int next = (phase_ / kQuarterClocks + 1) * kQuarterClocks;
   if (take_at_ > static_cast<int>(phase_) && static_cast<unsigned int>(take_at_) < next)
      next = static_cast<unsigned int>(take_at_);
   const unsigned int clocks = next - phase_;
   phase_ = next % kClockDivider;
   return clocks;
}

int Sp0256::Sample()
{
   do
   {
      Step();
   } while (phase_ != 0);
   return output_;
}

///////////////////////////////////////////////////
// State

void Sp0256::SaveState(StateWriter& state) const
{
   state.Bool(pending_);
   state.Bool(sby_);
   state.U32(static_cast<uint32_t>(ald_));
   state.Bool(taken_);
   state.U32(static_cast<uint32_t>(buffer_));
   state.U32(phase_);
   state.U32(static_cast<uint32_t>(take_at_));
   state.Bool(halted_);
   state.U32(static_cast<uint32_t>(pc_));
   state.U32(static_cast<uint32_t>(stack_));
   state.U32(mode_);
   state.U32(page_);
   state.Bool(silent_);
   state.U32(static_cast<uint32_t>(repeat_));
   state.U32(static_cast<uint32_t>(count_));
   state.U32(period_);
   state.U32(lfsr_);
   state.U32(static_cast<uint32_t>(amplitude_));
   for (int i = 0; i < 6; i++)
   {
      state.U32(static_cast<uint16_t>(f_coef_[i]));
      state.U32(static_cast<uint16_t>(b_coef_[i]));
      state.U32(static_cast<uint16_t>(z_[i][0]));
      state.U32(static_cast<uint16_t>(z_[i][1]));
   }
   state.Bytes(r_, sizeof r_);
   state.Bool(interpolate_);
   state.U32(static_cast<uint32_t>(output_ & 0xFF));
}

bool Sp0256::LoadState(StateReader& state)
{
   Sp0256 loaded;
   loaded.pending_ = state.Bool();
   loaded.sby_ = state.Bool();
   loaded.ald_ = static_cast<int>(state.U32() & 0xFFF);
   loaded.taken_ = state.Bool();
   loaded.buffer_ = static_cast<int>(state.U32() & 0xFFF);
   loaded.phase_ = state.U32();
   loaded.take_at_ = static_cast<int>(static_cast<int32_t>(state.U32()));
   loaded.halted_ = state.Bool();
   loaded.pc_ = static_cast<int>(state.U32() & 0x7FFFF);
   loaded.stack_ = static_cast<int>(state.U32() & 0x7FFFF);
   loaded.mode_ = static_cast<uint32_t>(state.U32() & 0x3F);
   loaded.page_ = static_cast<uint32_t>(state.U32() & 0x7FFFF);
   loaded.silent_ = state.Bool();
   loaded.repeat_ = static_cast<int>(static_cast<int32_t>(state.U32()));
   loaded.count_ = static_cast<int>(static_cast<int32_t>(state.U32()));
   loaded.period_ = static_cast<uint32_t>(state.U32() & 0xFF);
   loaded.lfsr_ = static_cast<uint32_t>(state.U32() & 0x7FFF);
   loaded.amplitude_ = static_cast<int>(state.U32() & 0xFFFF);
   for (int i = 0; i < 6; i++)
   {
      loaded.f_coef_[i] = static_cast<int16_t>(state.U32());
      loaded.b_coef_[i] = static_cast<int16_t>(state.U32());
      loaded.z_[i][0] = static_cast<int16_t>(state.U32());
      loaded.z_[i][1] = static_cast<int16_t>(state.U32());
   }
   const std::vector<unsigned char> r = state.Bytes();
   loaded.interpolate_ = state.Bool();
   loaded.output_ = static_cast<int8_t>(state.U32());
   if (!state.Ok() || r.size() != sizeof r_ || loaded.repeat_ > 64 || loaded.count_ > 256 || loaded.lfsr_ == 0
       || loaded.phase_ >= kClockDivider || loaded.take_at_ < -1 || loaded.take_at_ >= static_cast<int>(kClockDivider))
      return false;
   memcpy(loaded.r_, r.data(), sizeof r_);
   loaded.rom_ = std::move(rom_);
   loaded.has_rom_ = has_rom_;
   loaded.rom_crc_ = rom_crc_;
   *this = std::move(loaded);
   return true;
}
