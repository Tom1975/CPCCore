#include "stdafx.h"
#include "VGA.h"
#include "CRTC.h"
//#include <math.h>
#include "DMA.h"

// MACRO de profilage

extern unsigned int Mode0ExtendedLut[0x100][0x8];
extern unsigned int Mode1ExtendedLut[0x100][0x8];
extern unsigned int Mode2ExtendedLut[0x100][0x8];

extern unsigned char Mode0Lut[0x100][0x10];
extern unsigned char Mode1Lut[0x100][0x10];
extern unsigned char Mode2Lut[0x100][0x10];


unsigned int ListeColorsIndexConvert[32] =
{
   0x54, 0x44, 0x55, 0x5c, 0x58, 0x5D, 0x4c, 0x45, 0x4d, 0x56, 0x46, 0x57, 0x5e, 0x40, 0x5f, 0x4e, 0x47, 0x4f, 0x52, 0x42, 0x53, 0x5a, 0x59,
   0x5b, 0x4a, 0x43, 0x4b, 0x41, 0x48, 0x49, 0x50, 0x51
};

unsigned int ListeColorsIndex[0x100];

unsigned int ListeColors[] =
{
   0x000201,
   0x00026B,
   0x0C02F4,
   0x6C0201,
   0x690268,
   0x6C02F2,
   0xF30506,
   0xF00268,
   0xF302F4,
   0x027801,
   0x007868,
   0x0C7BF4,
   0x6E7B01,
   0x6E7D6B,
   0x6E7BF6,
   0xF37D0D,
   0xF37D6B,
   0xFA80F9,
   0x02F001,
   0x00F36B,
   0x0FF3F2,
   0x71F504,
   0x71F36B,
   0x71F3F4,
   0xF3F30D,
   0xF3F36D,
   0xFFF3F9,
   0x6E7B6D,
   0xF30268,
   0xF3F36B,
   0x000268,
   0x02F36B
};


GateArray::GateArray(void) : unlocked_(false), plus_(false), prev_col_ (0), dma_list_(nullptr)
{
   dispen_buffered_ = false;
   dispen_buffered_h_ = false;
   half_border_ = false;
   last_block_ = nullptr;
   monitor_pending_ = false;
   cblack_hsync_ = false;
   hsync_pin_last_ = false;
   nb_black_edges_ = 0;
   chsync_countdown_ = -1;
   chsync_ = false;
   chsync_length_ = 0;
   chsync_mask_ = 0;
   vsync_rise_in_block_ = false;
   vsync_rise_pending_ = false;
   cblack_vsync_ = false;
   v26_ = 0;
   vsync_black_end_in_ = -1;
   memory_ram_buffer_ = 0;
   scanline_type_ = 0;

   // Init index of colors
   int i;
   buffered_ink_available_ = false;
   buffered_ink_reg_ = 0;
   buffered_pen_ = 0;
   r52_reset_held_ = false;
   dma_request_in_ = 0;
   dma_ticked_ = dma_ask_ = 0;
   mode_window_ = false;
   sr_ = 0;
   sr_div_ = 0;
   sr_mode_ = sr_div_mode_ = 0;
   sr_shown_ = false;
   border_reg_ = 0;
   memset(ink_regs_, 0, sizeof(ink_regs_));
   for (i = 0; i < 32; i++)
   {
      ListeColorsIndex[ListeColorsIndexConvert[i]] = ListeColors[i];
   }


   // Look up table
   for (i = 0; i < 0x100; i++)
   {
      byte_to_pixel00_[i] = ((i & 0x80) ? 1 : 0) + ((i & 0x8) ? 2 : 0) + ((i & 0x20) ? 4 : 0) + ((i & 0x2) ? 8 : 0);
      byte_to_pixel01_[i] = ((i & 0x40) ? 1 : 0) + ((i & 0x4) ? 2 : 0) + ((i & 0x10) ? 4 : 0) + ((i & 0x1) ? 8 : 0);
      byte_to_pixel03_[i] = ((i & 0x80) ? 1 : 0) + ((i & 0x8) ? 2 : 0);
      byte_to_pixel03_b_[i] = ((i & 0x40) ? 1 : 0) + ((i & 0x4) ? 2 : 0);
      byte_to_pixel_mode01[i] = ((i & 0x80) ? 0x40 : 0) + ((i & 0x8) ? 0x80 : 0) + ((i & 0x40) ? 0x10 : 0) + ((i & 0x4) ? 0x20 : 0)
                              + ((i & 0x20) ? 0x4 : 0) + ((i & 0x2) ? 0x8 : 0)+ ((i & 0x10) ? 0x1 : 0) + ((i & 0x1) ? 0x2 : 0);
   }

   monitor_ = NULL;

   Reset();
   type_gate_array_ = GA_40010;

}



GateArray::~GateArray(void)
{
}

void GateArray::SetMonitor(Monitor* monitor) 
{
   monitor_ = monitor; 
 
   for (int i = 0; i < 32; i++)
   {
      ListeColorsIndex[ListeColorsIndexConvert[i]] = monitor_->screen_->ConvertRGB(ListeColors[i]);
   }
   
}

void GateArray::Reset()
{
   ssa_new_ = ssa_new_counter_ = ssa_ = 0;

   // todo :  check this ?
   unlocked_ = false;

   clock_count_ = 0;
   interrupt_raised_ = false;
   interrupt_counter_ = 0;
   wait_for_hsync_ = 0;

   prev_col_ = 0;
   screen_mode_ = 0; // TODO : Check this
   buffered_screen_mode_ = screen_mode_;
   sr_mode_ = sr_div_mode_ = screen_mode_;

   hsync_counter_ = 0;
   h_old_sync_ = false;
   hsync_ = false;
   vsync_ = false;
   c_vsync_ = false;

   last_block_ = nullptr;
   monitor_pending_ = false;
   cblack_hsync_ = false;
   hsync_pin_last_ = false;
   nb_black_edges_ = 0;
   chsync_countdown_ = -1;
   chsync_ = false;
   chsync_length_ = 0;
   chsync_mask_ = 0;
   vsync_rise_in_block_ = false;
   vsync_rise_pending_ = false;
   cblack_vsync_ = false;
   v26_ = 0;
   vsync_black_end_in_ = -1;
}

// T-state of this microsecond from which the Z80A sees INT after the end of the HSYNC, the GATE ARRAY handling it at the
// start of the microsecond (TickSignals).
// - INT : the HSYNC pin clocks the ripple counter R52 (40010-simplified, sheet VSync, U801, U815 to U835) ; its clear at
//   52 (U807, U816, U831) or the bit 5 going down clocks U836, which pulls INT_n down. No clock samples this path :
//   INT_n falls after the propagation through the counter, the comparator of 52, its clear and U836 : 3 to 4 pixels
//   (190 to 250 ns) after the HSYNC pin on the 40010, which takes the pin of a CRTC 0, 1, 2 from another package
//   (kIntPathDelay). The black follows the pin without this path. On the ASIC and the pre-ASIC (CRTC 3, 4), the
//   counter is in the chip of the CRTC : the 2 pixels of HSyncPinEdge are the whole delay.
// - The pin falls on the pixel given by the CRTC (HSyncPinEdge) : in this microsecond for an end on the clock (0 to 3
//   for the CRTC 0, 1, 2 ; ASIC : the register of 1 us, then 2 pixels), in the previous one for an end by an R3 write.
// - The Z80A samples INT on the rising edge of its clock that starts the last T-state of an instruction (Zilog UM0080,
//   27.7.2). The T-state t of the microsecond spans the pixels 4t-4 to 4t (an I/O on the T-state t acts on the pixel
//   4t, see HSyncPinEdge) : it sees INT if it starts strictly after the pin edge.
// CRTC 0, 2 : INT_n on the pixel 7 (4 + 3), the T-state 3 (start 8) sees it, the T-state 2 misses it : the last T-state
// of DEC DE misses it, the one of ADD HL,DE or CP (HL) sees it (27.7.2, SHAKER #02E3, INTREP on CRTC 2).
// CRTC 1 : INT_n on the pixel 8 (5 + 3), the T-state 3 starts on it and misses it : an instruction that ends with a
// memory read (last T-state 3 : LD A,(HL), CP (HL), LD A,(nn), ADD A,(IX+d)) takes INT one instruction later than on
// CRTC 0, 2, at one alignment (RealCpc README part 0, INT CRTC 1 : intack, 2 runs ; INTREP ; SHAKER #02E5 #0759). The
// delay is set by these two : CRTC 1 needs 5 + d >= 8, CRTC 2 (and #02E3) 4 + d < 8.
// CRTC 3, 4 (pixel 2), DEC DE sees it.
unsigned char GateArray::InterruptVisibleTState() const
{
   // Pixels from the HSYNC pin to INT_n at the Z80A (see above)
   const int kIntPathDelay = crtc_->InTheGateArrayChip() ? 0 : 3;
   int pixel = crtc_->HSyncPinEdge(false, 0) + kIntPathDelay;
   const unsigned char quarters = crtc_->hsync_quarters_previous_;
   for (unsigned int q = 1; q < 4; ++q)
   {
      // Pin high on the quarter q-1 and low on the quarter q of the previous microsecond : ended by an R3 write
      if (((quarters >> (q - 1)) & 1) != 0 && ((quarters >> q) & 1) == 0)
      {
         pixel = static_cast<int>(crtc_->HSyncPinEdge(false, q)) + kIntPathDelay - 16;
         break;
      }
   }
   // First T-state t whose start 4t-4 is strictly after the edge. The edge of an R3 write is handled at the start of
   // the next microsecond : INT is not seen before its T-state 1.
   const int t = (pixel >= 0) ? (pixel / 4 + 2) : ((pixel - 3) / 4 + 2);
   return static_cast<unsigned char>(t < 1 ? 1 : t);
}

void GateArray::RequestRasterInterrupt()
{
   if (unlocked_)
   {
      sig_handler_->interrupt_io_data_ = (memory_->GetIVR() & 0xF8) | 0x6;
   }
   else
   {
      sig_handler_->interrupt_io_data_ = (plus_ ? 0x00 : 0xFF);
   }
   // Taken on the character edge, edge_cycle_ cycles after the start of the microsecond (CRTC::Tick)
   const int t = static_cast<int>(InterruptVisibleTState()) - crtc_->edge_cycle_;
   sig_handler_->InterruptRaster(static_cast<unsigned char>(t < 1 ? 1 : t));
   sig_handler_->int_is_gate_array_ = true;
   interrupt_raised_ = true;
}

void GateArray::PowerOn()
{
   pen_r_ = 0;
   buffered_ink_available_ = false;
   buffered_ink_reg_ = 0;
   buffered_pen_ = 0;
   border_reg_ = 0;
   memset(ink_regs_, 0, sizeof(ink_regs_));
   for (int i = 0; i < 16; i++) ink_list_[i] = ListeColorsIndex[0];
   for (int i = 0; i < NB_BYTE_BORDER; i++) video_border_[i] = ListeColorsIndex[0];
   // The shift register and the HSYNC timing start empty
   sr_ = 0;
   sr_div_ = 0;
   sr_shown_ = false;
   mode_window_ = false;
   r52_reset_held_ = false;
   Reset();
}

void GateArray::SetBus(Bus* address, Bus* data)
{
   address_bus_ = address;
   data_bus_ = data;

}

//////////////////////////////////////////
//
void GateArray::PreciseTick()
{
   // Up
   // Clock divisions
   clock_count_++;
   if ((clock_count_ & 0x01) == 0x0)
   {
      // 4 Mhz Clock inversion
      clock_4_mhz_.Tick();

      if ((clock_count_ & 0x07) == 0)
      {
         // 1 Mhz Clock inversion
         clock_1_mhz_.Tick();
      }
   }

   // Standard Gate array behaviour


   // Down

}

// Border on the byte of the character whose DISPEN half is off
// ASIC 40489 (CPC Plus) : a block of border. An ink written by OUT is taken on the Mode 2 pixel 5 of the block of
// the microsecond, 3 pixels before the 2nd byte where the GATE ARRAY 40010 takes it, whatever the mode (9.2.2,
// schematics CRTC 3 / ASIC 40489 : Mode 2 pixel 117 instead of 120 ; measured on a real 6128 Plus : RealCpc P40,
// P41). The latch and the clock edge inside the ASIC that give this position are not known.
void GateArray::PlusBorderBlock(int* buffer)
{
   const unsigned int before = video_border_[0];
   for (int i = 0; i < 5; ++i) buffer[i] = before;
   if (buffered_ink_available_) { monitor_->RecomputeColors(); }
   const unsigned int after = video_border_[0];
   for (int i = 5; i < 16; ++i) buffer[i] = after;
}

void GateArray::ApplyHalfBorder(int* buffer)
{
   if (!half_border_ || buffer == nullptr) return;
   half_border_ = false;
   const int first = dispen_buffered_ ? 8 : 0;
   for (int i = first; i < first + 8; ++i)
      buffer[i] = video_border_[0];
}

// The HSYNC pin of the character drawn on the previous tick is final. The GATE ARRAY samples it on each
// Mode 2 pixel (16 MHz) : CBLACK_HSYNC follows the pin, whatever the CRTC (the instant of each edge is
// given by the CRTC, CRTC::HSyncPinEdge()). Edges beyond the 16 pixels of the block are kept for the next one.
void GateArray::FinalizeBlock()
{
   const unsigned char quarters = crtc_->hsync_quarters_previous_;
   bool pin = hsync_pin_last_;
   // The 4 quarters at the level of the pin : no edge in this character
   const unsigned char steady = pin ? 0x0F : 0x00;
   for (unsigned int q = ((quarters & 0x0F) == steady) ? 4 : 0; q < 4; ++q)
   {
      const bool level = ((quarters >> q) & 1) != 0;
      if (level != pin && nb_black_edges_ < 8)
      {
         // Sorted on the pixel : the edges of a character come after the ones kept from the previous one
         BlackEdge edge = { (unsigned char)crtc_->HSyncPinEdge(level, q), level };
         int i = nb_black_edges_++;
         while (i > 0 && black_edges_[i - 1].pixel > edge.pixel)
         {
            black_edges_[i] = black_edges_[i - 1];
            --i;
         }
         black_edges_[i] = edge;
      }
      pin = level;
   }
   hsync_pin_last_ = pin;

   // CRTC 1, C0 == R2 where the HSYNC ends (15.3.4) : the pin falls and rises again on the same pixel. The black goes on
   // but H06 is reset : the C-HSYNC in progress is cut and another one starts 2 us later (SHAKER D #030E, band leaning
   // on the CRTC 1 only)
   if (crtc_->hsync_pin_restart_previous_ && nb_black_edges_ + 2 <= 8)
   {
      const unsigned char pixel = (unsigned char)crtc_->HSyncPinEdge(true, 0);
      int at = nb_black_edges_;
      while (at > 0 && black_edges_[at - 1].pixel > pixel)
      {
         black_edges_[at + 1] = black_edges_[at - 1];
         --at;
      }
      black_edges_[at] = { pixel, false };
      black_edges_[at + 1] = { pixel, true };
      nb_black_edges_ += 2;
   }

   // C-HSYNC (16.2.2, 16.2.3) : H06 counts the characters of the GATE ARRAY while the HSYNC pin is high ;
   // SIG_GA_HSYNC goes high when H06 reaches 2, 1 pixel before the end of the 2nd microsecond (pixel 3 of
   // the 2nd block after the one of the rising edge), and low 1 pixel after the end of the HSYNC, or when
   // H06 reaches 6 (64 pixels). An HSYNC started late in its block (R2.JIT) does not move the C-HSYNC.
   const int kChsyncStart = 2 * 16 + 3;
   const int kChsyncMaxLength = 4 * 16;
   chsync_mask_ = 0;
   // CBLACK_VSYNC : set by the rising edge of the CRTC VSYNC (VSyncPinEdge in the block), cleared on the
   // end of the 26th HSYNC counted by V26 (VSyncBlackEndDelay pixels later), whatever the length of the
   // CRTC VSYNC
   const int vsync_rise = vsync_rise_in_block_ ? (int)crtc_->VSyncPinEdge() : -1;
   vsync_rise_in_block_ = false;
   // Most blocks have no edge, no VSYNC rise, no count running : every pixel keeps the same black level
   if (nb_black_edges_ == 0 && vsync_rise < 0 && vsync_black_end_in_ < 0 && chsync_countdown_ < 0 && !chsync_)
   {
      if ((cblack_hsync_ || cblack_vsync_) && last_block_ != nullptr)
         for (int p = 0; p < 16; ++p) last_block_[p] = 0xFF000000;
      return;
   }
   if (nb_black_edges_ == 0 && vsync_rise < 0 && (vsync_black_end_in_ < 0 || vsync_black_end_in_ >= 16))
   {
      // No edge and no VSYNC event in these pixels : one black level for all of them, only H06 counts. The steps of
      // the loop below, in one go : the countdown to SIG_GA_HSYNC, its rise on the pixel where the countdown is 0, its
      // fall when its length reaches 64 pixels
      if ((cblack_hsync_ || cblack_vsync_) && last_block_ != nullptr)
         for (int p = 0; p < 16; ++p) last_block_[p] = 0xFF000000;
      if (vsync_black_end_in_ > 0)
         vsync_black_end_in_ -= 16;
      const int rise = (cblack_hsync_ && chsync_countdown_ >= 0 && chsync_countdown_ < 16) ? chsync_countdown_ : 16;
      if (chsync_countdown_ >= 0)
         chsync_countdown_ = (chsync_countdown_ >= 16) ? chsync_countdown_ - 16 : -1;
      if (chsync_)
      {
         // High from the pixel 0, until the rise (it restarts there) or the end of its 64 pixels
         const int left = kChsyncMaxLength - chsync_length_;
         const int run = (rise < left) ? rise : left;
         chsync_mask_ |= (unsigned short)((1u << run) - 1);
         chsync_length_ += run;
         if (chsync_length_ == kChsyncMaxLength)
            chsync_ = false;
      }
      if (rise < 16)
      {
         chsync_ = true;
         chsync_mask_ |= (unsigned short)(0xFFFFu << rise);
         chsync_length_ = 16 - rise;
      }
      return;
   }
   unsigned char next = 0;
   for (int p = 0; p < 16; ++p)
   {
      bool fall = false;
      if (vsync_black_end_in_ == 0)
      {
         cblack_vsync_ = false;
         vsync_black_end_in_ = -1;
      }
      if (p == vsync_rise)
      {
         // HCNT (40010 sheet 8) : the rising edge (U810) clears U814-U829, not U809, its bit 0. A VSYNC
         // restarted before the 26th HSYNC, after an odd number of them, counts from 1 (see TickSignals)
         v26_ = (cblack_vsync_ && v26_ < 26) ? (v26_ & 1) : 0;
         cblack_vsync_ = true;
         vsync_black_end_in_ = -1;
      }
      while (next < nb_black_edges_ && black_edges_[next].pixel == p)
      {
         cblack_hsync_ = black_edges_[next++].level;
         if (cblack_hsync_)
            chsync_countdown_ = kChsyncStart - p;
         else
         {
            chsync_countdown_ = -1;
            fall = true;
            if (cblack_vsync_ && ++v26_ == 26)
            {
               vsync_black_end_in_ = (int)crtc_->VSyncBlackEndDelay();
               if (vsync_black_end_in_ == 0)
               {
                  cblack_vsync_ = false;
                  vsync_black_end_in_ = -1;
               }
            }
         }
      }
      if ((cblack_hsync_ || cblack_vsync_) && last_block_ != nullptr)
         last_block_[p] = 0xFF000000;
      if (vsync_black_end_in_ > 0)
         --vsync_black_end_in_;

      if (chsync_countdown_ == 0 && cblack_hsync_)
      {
         chsync_ = true;
         chsync_length_ = 0;
      }
      if (chsync_countdown_ >= 0)
         --chsync_countdown_;
      if (chsync_)
      {
         chsync_mask_ |= (1 << p);
         if (++chsync_length_ == kChsyncMaxLength || fall)
            chsync_ = false;
      }
   }
   unsigned char kept = 0;
   for (unsigned char i = next; i < nb_black_edges_; ++i)
   {
      black_edges_[kept] = black_edges_[i];
      black_edges_[kept++].pixel -= 16;
   }
   nb_black_edges_ = kept;
}

namespace
{
// Pen decoded from the shift register in each mode (bit 7 is the next to come out)
unsigned char PenOfRegister(unsigned char mode, unsigned char r)
{
   const unsigned char b7 = (r >> 7) & 1, b5 = (r >> 5) & 1, b3 = (r >> 3) & 1, b1 = (r >> 1) & 1;
   switch (mode)
   {
   case 0:  return (b1 << 3) | (b5 << 2) | (b3 << 1) | b7;
   case 2:  return b7;
   default: return (b3 << 1) | b7;     // modes 1 and 3
   }
}
const unsigned char kShiftPeriod[4] = { 4, 2, 1, 4 };

// The decoder of each mode as a table : pen of each value of the register
struct PenDecoder
{
   unsigned char pen[4][256];
   PenDecoder()
   {
      for (unsigned int m = 0; m < 4; ++m)
         for (unsigned int r = 0; r < 256; ++r)
            pen[m][r] = PenOfRegister((unsigned char)m, (unsigned char)r);
   }
};
const PenDecoder kPenDecoder;
}

// ShiftRegisterBlock with the mode of the decoder and of the divider both equal to the one taken by
// the latch, no ink pending, on a GATE ARRAY : the same register, loads and shifts, with no change to
// look for during the block.
template<unsigned char mode>
void GateArray::ShiftRegisterBlockSettled(int* buffer)
{
   const unsigned char bytes[2] = { display_short_.byte.l, display_short_.byte.h };
   const bool shown[2] = { dispen_buffered_, dispen_buffered_h_ };
   const unsigned char* pens = kPenDecoder.pen[mode];
   const unsigned int* inks = ink_list_;
   const int border = video_border_[0];
   int* __restrict out = buffer;
   // The register in locals : the pixels written cannot change it
   unsigned char sr = sr_, div = sr_div_;
   bool sr_shown = sr_shown_;
   for (int half = 0; half < 2; ++half)
   {
      for (int q = 0; q < 8; ++q)
      {
         if ((mode == 2) ? (q == 0) : (q == 1))
         {
            sr = bytes[half];
            div = 0;
            sr_shown = shown[half];
         }
         else if (++div >= kShiftPeriod[mode])
         {
            sr <<= 1;
            div = 0;
         }
         if (out != nullptr)
            out[half * 8 + q] = sr_shown ? inks[pens[sr]] : border;
      }
   }
   sr_ = sr;
   sr_div_ = div;
   sr_shown_ = sr_shown;
}

// GATE ARRAY 40007, 40008, 40010 and ASIC 40226 (9.1, 9.2.2, 9.3.4) : one block of 16 Mode 2 pixels
// out of the shift register. 'buffer' is nullptr out of the screen : the register runs all the same.
// - Mode 2 is one pixel early (9.1) : its bytes are loaded one pixel earlier than in the other modes ;
// - a mode changed during the HSYNC reaches the decoder on the pixel 5, the divider on the pixel 6 :
//   the rest of the byte is decoded in the new mode, with the bits already shifted (9.3.4.3) ; the ASIC
//   40226 has no divider : its shifts follow the position in the byte, its mode changes on the pixel 3
//   (9.3.4.5) ;
// - a written ink is taken on the pixel 8 of the output whatever the mode ; on the ASIC 40226, the
//   pixel 7 in Mode 2 (9.2.2).
void GateArray::ShiftRegisterBlock(int* buffer)
{
   const unsigned char bytes[2] = { display_short_.byte.l, display_short_.byte.h };
   const bool shown[2] = { dispen_buffered_, dispen_buffered_h_ };
   const unsigned char target = buffered_screen_mode_ & 3;
   const bool asic_40226 = (crtc_->type_crtc_ == CRTC::AMS40226);
   if (!asic_40226 && !buffered_ink_available_ && sr_mode_ == target && sr_div_mode_ == target)
   {
      switch (target)
      {
      case 0: ShiftRegisterBlockSettled<0>(buffer); return;
      case 1: ShiftRegisterBlockSettled<1>(buffer); return;
      case 2: ShiftRegisterBlockSettled<2>(buffer); return;
      default: ShiftRegisterBlockSettled<3>(buffer); return;
      }
   }
   bool loaded = false;
   for (int p = 0; p < 16; ++p)
   {
      const int q = p & 7;
      if (q == 0) loaded = false;
      if (asic_40226)
      {
         // ASIC 40226 (9.3.4.5) : no divider of its own, the shift follows the position c in the byte of the
         // modes 0, 1, 3 (c = 0 on its load) : the register shifts before each pixel whose c is a multiple of
         // the period of the mode of the pixel that ends. One mode for the decoder and the shift, taken after
         // the shift on the pixel 3 of the block (4th Mode 2 pixel, c = 2 ; 9.3.4.1)
         const int c = (q + 7) & 7;
         if (!loaded && ((q == 0 && sr_mode_ == 2) || q == 1))
         {
            sr_ = bytes[p >> 3];
            sr_shown_ = shown[p >> 3];
            loaded = true;
         }
         else if (c % kShiftPeriod[sr_mode_] == 0)
         {
            sr_ <<= 1;
         }
         if (p == 3) sr_mode_ = sr_div_mode_ = target;
      }
      else
      {
         if (p == 5) sr_mode_ = target;
         if (p == 6) sr_div_mode_ = target;
         if (!loaded && ((q == 0 && sr_div_mode_ == 2) || q == 1))
         {
            sr_ = bytes[p >> 3];
            sr_div_ = 0;
            sr_shown_ = shown[p >> 3];
            loaded = true;
         }
         else if (++sr_div_ >= kShiftPeriod[sr_div_mode_])
         {
            sr_ <<= 1;
            sr_div_ = 0;
         }
      }
      if (buffered_ink_available_ && p >= ((asic_40226 && sr_mode_ == 2) ? 7 : 8))
         monitor_->RecomputeColors();
      if (buffer != nullptr)
         buffer[p] = sr_shown_ ? ink_list_[PenOfRegister(sr_mode_, sr_)] : video_border_[0];
   }
}

unsigned int GateArray::Tick()
{
   TickVideo();
   TickSignals();
   return 4;
}

// Start of the microsecond, the CRTC has moved to its character : SSA, end of HSYNC (R52, interrupts),
// raster interrupt and DMA of the ASIC, HSYNC and VSYNC of the GATE ARRAY
void GateArray::TickSignals()
{
   // MAJ SPLT ?
   if (ssa_new_counter_ > 0)
   {
      --ssa_new_counter_;
      if (ssa_new_counter_ == 0)
         ssa_ = ssa_new_;
   }

   // Falling edge of HSync
   if (sig_handler_->hsync_fall_)
   {
      // A reset of R52 through RMR holds during the microsecond of its write : on the last microsecond
      // of the HSYNC, it wins over the increment of its end (27.2)
      if (!r52_reset_held_)
         interrupt_counter_ = (interrupt_counter_ + 1) & 0x3F;
      // Interrupt acknowledge in progress (IRQACK_RST, see CSig::irq_ack_hold_) : bit 5 stays at 0 (27.7.1)
      if (sig_handler_->irq_ack_hold_ != 0)
         interrupt_counter_ &= 0x1F;

      // Plus ?
      if (plus_ && memory_->GetPRI() != 0)
      {
         if (interrupt_counter_ == 52)interrupt_counter_ = 0;

         if (wait_for_hsync_ > 0)
         {
            wait_for_hsync_--;
            if (wait_for_hsync_ == 0)
               interrupt_counter_ = 0;
         }
      }
      else
      {
         // Two independent mechanisms at each end of HSYNC (compendium 27.2) :
         // - R52 goes back to 0 when it reaches 52, and requests an interrupt ;
         // - at the end of the 2nd HSYNC after the start of the VSYNC, an interrupt is
         //   requested if bit 5 of R52 is set, and R52 goes back to 0.
         // The first one also runs while the second waits for its 2 HSYNC.
         if (interrupt_counter_ == 52)
         {
            RequestRasterInterrupt();
            interrupt_counter_ = 0;
         }
         if (wait_for_hsync_ > 0)
         {
            wait_for_hsync_--;
            if (wait_for_hsync_ == 0)
            {
               if (interrupt_counter_ >= 32)
               {
                  RequestRasterInterrupt();
               }
               interrupt_counter_ = 0;
            }
         }
      }

      if (vsync_)
      {
         vsync_counter_++;
         // SIG_GA_VSYNC (compendium 16.2.3) : the same HSYNC counter (HCNT) decoded on 2 sets it, on 6 clears it
         if (vsync_counter_ == 2) c_vsync_ = true;
         if (vsync_counter_ == 6) c_vsync_ = false;
      }

      if (vsync_ && (vsync_counter_ == 26))
      {
         vsync_ = false;
      }
      sig_handler_->hsync_fall_ = false;
   }
   r52_reset_held_ = false;

   // Seems that it should occur either on HSync fall or when Monitor hsync is falling (ie 6us after hsync start at most)
   if ((sig_handler_->hsync_raise_)
      || (sig_handler_->h_sync_on_begining_of_line_)
      || (sig_handler_->pri_changed_ && sig_handler_->h_sync_ == true))
   {
      if (plus_ /*&& (m_HSyncCounter == 10)*/) // 10 us after HSYNC start
      {
         if (/*unlocked_ && */memory_->GetPRI() != 0)
         {
            // Raster interrupt ?
            unsigned char pri = memory_->GetPRI();

            if ((crtc_->vcc_ & 0x3F) == (pri >> 3)
               && (crtc_->vlc_ & 07) == (pri & 0x7))

            {
               // Set interrupt vector
               // IVR ( top 5 bits) + source : raster interrupt
               if (unlocked_)
               {
                  sig_handler_->interrupt_io_data_ = (memory_->GetIVR() & 0xF8) | 0x6;
               }
               else
               {
                  sig_handler_->interrupt_io_data_ = 0x00;
               }

               // Update DCSR
               unsigned char dcsr = memory_->GetDCSR();
               dcsr |= 0x80;
               memory_->SetDCSR(dcsr);


               sig_handler_->InterruptRaster();
               interrupt_raised_ = true;

               // todo : sort this out
               //m_Interruptcounter = 0; // with this, it seems to be ok
                                       //m_Interruptcounter &= 0x1F;

            }
         }

      }
   }
   sig_handler_->pri_changed_ = false;
   // Begin of HSYNC
   if (h_old_sync_ && sig_handler_->h_sync_ && crtc_->hsync_restart_)
   {
      // CRTC 1 : the pin fell and rose again on the start of this character (15.3.4), H06 restarts from 0
      hsync_ = true;
      hsync_counter_ = 0;
      mode_window_ = false;
   }
   else if ((h_old_sync_ == false && sig_handler_->h_sync_ == true))
   {
      hsync_ = true;
      // HSYNC started during the previous character (R2 written on C0=R2, 14.7.1) : H06 counts it,
      // the monitor synchronisation is unchanged
      hsync_counter_ = (crtc_->hsync_quarters_previous_ != 0) ? 1 : 0;
   }
   else
   {
      hsync_counter_++;
   }

   // The mode is taken during the HSYNC of the GATE ARRAY (at most 6 us), from its 2nd microsecond : an
   // HSYNC of 1 us does not change it (9.3.1). A write during such a microsecond is taken at its end.
   // (An older note said that taking it after the 1st microsecond broke "Imperial Mahjong".)
   // The mode latch is enabled from H06 = 2, at the end of the 2nd character of the HSYNC (like SIG_GA_HSYNC,
   // 16.2.2) : the pin low resets H06, so a fall anywhere in that character resets it before, the mode is not taken :
   // R3.JIT (OUT (C),r8, 1.25 us, 9.3.4.1), or R3 = 1 written by an OUTI on its first T-state, where the pin falls
   // with the start of the character (1 us, 14.5.4.1, 14.5.4.2, SHAKER B #01E3)
   const unsigned char quarters = crtc_->hsync_quarters_previous_;
   if (hsync_counter_ == 2 && (quarters & 0x8) == 0)
   {
      mode_window_ = false;
   }
   // Mode latch (40010-simplified, sheet VideoControl, U1003, U1004), open while SIG_GA_HSYNC is high. The sheet
   // draws an edge triggered flip-flop on the end of SIG_GA_HSYNC : it gives the same windows (9.3.1 to 9.3.3)
   // and the same pixels with a R3.NJIT, but moves the change 4 pixels later with a R3.JIT, when the schematics
   // say it does not move (9.3.4.4). A latch that lets the mode through agrees with both : to measure.
   if (mode_window_)
   {
      buffered_screen_mode_ = screen_mode_;
   }
   if (hsync_)
   {
      if ((sig_handler_->h_sync_ == false || hsync_counter_ == 6))
      {
         hsync_ = false;
      }
   }
   mode_window_ = hsync_ && hsync_counter_ >= 1;
   // End of HSYNC period

   // Ack of ctrl_int : bit 5 of interrupt counter reset
   /*if (m_InterruptRaised && m_Sig->ctrl_int == false ) // Cleared interrupt
   {
      m_InterruptRaised = false;
      m_Interruptcounter &= 0x1F; // Bit 5 reset
   }*/

   if (v_old_sync_ == false && sig_handler_->v_sync_ == true)
   {
      // HCNT (40010 sheet 8, U809 U814 U820 U825 U829) : ripple counter of the HSYNC falling edges, held
      // by U805 once it reaches 26 HSYNC (HCNTLT28). The VSYNC rising edge (U803/U810, sampled by CCLK)
      // clears U814 to U829 but not U809, its bit 0 : a VSYNC restarted before the 26th HSYNC, after an
      // odd number of them, keeps the bit 0 at 1. HCNT then reaches 2 (U806, INTCNTCLR_4 : R52 back to 0)
      // after 1 HSYNC instead of 2, and 26 (end of the VSYNC of the GATE ARRAY) after 25.
      // Measured on a real CPC (RealCpc T2, 2026-11-18) : 17 HSYNC 334 or 346, 18 HSYNC 340.
      const unsigned char hcnt_bit0 = (vsync_ && vsync_counter_ < 26) ? (vsync_counter_ & 1) : 0;
      wait_for_hsync_ = 2 - hcnt_bit0;
      vsync_ = true;
      vsync_counter_ = hcnt_bit0;
      vsync_rise_pending_ = true;

   }

   v_old_sync_ = sig_handler_->v_sync_;
   h_old_sync_ = sig_handler_->h_sync_;

   if (plus_)
   {
      // DMA sequencer : the request latch, 2 us after the HSYNC rise, then the fetches and executions it scheduled
      if (dma_request_in_ != 0 && --dma_request_in_ == 0)
         LatchDMARequests();
      for (int c = 0; c < 3; ++c)
         if (dma_list_[c].Scheduled())
            dma_list_[c].Clock();
   }
   if (sig_handler_->hsync_raise_)
   {
      // DMA ?
      if(plus_)
         HandleDMA();
      sig_handler_->hsync_raise_ = false;
   }


}

// End of the microsecond, the CRTC moves to the next character after it : the block displayed during
// this microsecond is drawn, with the inks written by the Z80 during it (9.2.2), then the 2 bytes of
// the character are read from the RAM, after the writes of the Z80 during the microsecond (8)
unsigned int GateArray::TickVideo()
{
   // The previous block is complete : HSYNC black, then to the monitor
   if (monitor_pending_)
   {
      FinalizeBlock();
      monitor_->IncVideoBuffer();
      monitor_->Tick();
   }
   monitor_pending_ = true;
   // The CRTC VSYNC rose on the character of this block
   if (vsync_rise_pending_)
   {
      vsync_rise_pending_ = false;
      vsync_rise_in_block_ = true;
   }

#ifdef __NoOffset
   display_short_ = *(short*)(memory_->ram_buffer_[0] + ADDRESS);
   dispen_buffered_ = sig_handler_->DISPEN;
#endif

#define ADDRESS  ((((crtc_->ma_ )& 0x3FF)<<1) | ((crtc_->AddressC9()+((memory_->GetSSCR() & 0x7F) >> 4)) & 0x7) <<11| ((crtc_->ma_& 0x3000)<<2))

#define DISPEN_TEST {crtc_->DispEnBoth(dispen_buffered_, dispen_buffered_h_);}
#define END_OF_DISPLAY   {ApplyHalfBorder(line_buffer);last_block_ = line_buffer;display_short_.word = *(short*)(memory_->ram_buffer_[0] + ADDRESS); DISPEN_TEST;return 4;}


   // PLUS : Handle the SSCR register
   //unsigned char vertical_shift = 0;
   unsigned char horizontal_shift = 0;
   //unsigned char extended_border = 0;
   if (plus_)
   {
      //vertical_shift = (memory_->GetSSCR() & 0x7F) >> 4;
      //horizontal_shift = memory_->GetSSCR() & 0xF;
//      extended_border = (memory_->GetSSCR() & 0x80) ? 16 : 0;
   }

   if (!video_output_)
   {
      // No picture : the pending ink is taken, the character is read
      if (buffered_ink_available_) { monitor_->RecomputeColors(); }
      last_block_ = nullptr;
      display_short_.word = *(short*)(memory_->ram_buffer_[0] + ADDRESS);
      DISPEN_TEST;
      return 4;
   }

   // Fill the byte for the memory buffer
   // 16 pixels should be defined
   int* buffer_to_display = monitor_->GetVideoBufferForInc();
   int* const line_buffer = buffer_to_display;
   if (!plus_)
   {
      // GATE ARRAY 40007, 40008, 40010, ASIC 40226 : the shift register (in or out of the screen)
      ShiftRegisterBlock(line_buffer);
      last_block_ = line_buffer;
      display_short_.word = *(short*)(memory_->ram_buffer_[0] + ADDRESS);
      DISPEN_TEST;
      return 4;
   }
   if (buffer_to_display == 0)
   {
      // Out of the screen : the pending ink is taken now
      if (buffered_ink_available_) { monitor_->RecomputeColors(); }
      END_OF_DISPLAY
   }
   else
   {
      // The HSYNC and VSYNC black is applied by FinalizeBlock()
      {
         if (dispen_buffered_ || dispen_buffered_h_)
         {
            // The GATE ARRAY takes DISPEN for each of the 2 bytes of the character (17.6, 18.3.2)
            half_border_ = (dispen_buffered_ != dispen_buffered_h_);
            // Mode 3 is decoded as mode 0 with the 2 upper bits of the pen forced to 0 (9.1 : 0 0 A1 A0)
            const unsigned int pen_mask = (buffered_screen_mode_ == 3) ? 0x3 : 0xF;
            switch ((plus_ && buffered_screen_mode_ == 3) ? 0 : buffered_screen_mode_)
            {
            case 0:
            {
               if (plus_)
               {
                  horizontal_shift = memory_->GetSSCR() & 0xF;

                  // get color palette number from pixels
                  unsigned int c1 = prev_col_;
                  c1 <<= 4;
                  c1 |= byte_to_pixel00_[display_short_.byte.l];
                  c1 <<= 4;
                  c1 |= byte_to_pixel01_[display_short_.byte.l];
                  c1 <<= 4;
                  c1 |= byte_to_pixel00_[display_short_.byte.h];
                  c1 <<= 4;
                  c1 |= byte_to_pixel01_[display_short_.byte.h];
                  // Shift it
                  //unsigned short oldcol = c1;
                  prev_col_ = c1;
                  c1 >>= horizontal_shift;

                  // Add left remaining
                  //c1 |= (prev_col_ << (16 - horizontal_shift));
                  //prev_col_ = oldcol;
                  
                  if (crtc_->sscr_bit_8_)
                  {
                     int col;
                     #define PUTPIXEL(i)\
                        col = ink_list_[(c1 >> (16 - (i * 4 + 4))) & pen_mask];\
                        buffer_to_display[i*4] = col;\
                        buffer_to_display[i*4+1] = col;\
                        buffer_to_display[i*4+2] = col;\
                        buffer_to_display[i*4+3] = col;

                     PUTPIXEL(0);
                     // Mode 0 pixel 1 (Mode 2 pixels 4-7) : the written ink is taken on the Mode 2 pixel 5
                     {
                        const unsigned int pen = (c1 >> (16 - 8)) & pen_mask;
                        buffer_to_display[4] = ink_list_[pen];
                        if (buffered_ink_available_) { monitor_->RecomputeColors(); }
                        col = ink_list_[pen];
                        buffer_to_display[5] = col;
                        buffer_to_display[6] = col;
                        buffer_to_display[7] = col;
                     }
                     PUTPIXEL(2);
                     PUTPIXEL(3);
                     // Sprite
                     if ((sprite_lines_[((crtc_->vcc_) << 3) + crtc_->vlc_] & sprite_column_[crtc_->hcc_ - 1]) != 0)
                        DrawSprites(buffer_to_display);
                  }
                  else
                  {
                     PlusBorderBlock(buffer_to_display);

                  }
                  // next byte

                  END_OF_DISPLAY
               }
            }
            [[fallthrough]];
            case 1:

               if (plus_)
               {
                  // get color palette number from pixels
                  unsigned int c1 = prev_col_;
                  c1 <<= 8;
                  /*
                  c1 |= ((display_short_.byte.l & 0x80) ? 0x80 : 0) + ((display_short_.byte.l & 0x8) ? 0x40 : 0)
                     + ((display_short_.byte.l & 0x40) ? 0x20 : 0) + ((display_short_.byte.l & 0x4) ? 0x10 : 0)
                     + ((display_short_.byte.l & 0x20) ? 0x8 : 0) + ((display_short_.byte.l & 0x2) ? 0x4 : 0)
                     + ((display_short_.byte.l & 0x10) ? 0x2 : 0) + ((display_short_.byte.l & 0x1) ? 0x1 : 0);
                     */
                  c1 |= byte_to_pixel_mode01[display_short_.byte.l];
                  c1 <<= 8;
                  /*c1 += ((display_short_.byte.h & 0x80) ? 0x80 : 0) + ((display_short_.byte.h & 0x8) ? 0x40 : 0)
                     + ((display_short_.byte.h & 0x40) ? 0x20 : 0) + ((display_short_.byte.h & 0x4) ? 0x10 : 0)
                     + ((display_short_.byte.h & 0x20) ? 0x8 : 0) + ((display_short_.byte.h & 0x2) ? 0x4 : 0)
                     + ((display_short_.byte.h & 0x10) ? 0x2 : 0) + ((display_short_.byte.h & 0x1) ? 0x1 : 0);*/
                  c1 |= byte_to_pixel_mode01[display_short_.byte.h];
                  // Shift it
                  //unsigned short oldcol = c1;
                  prev_col_ = c1;
                  horizontal_shift = memory_->GetSSCR() & 0xF;
                  c1 >>= horizontal_shift;

                  // Add left remaining
                  //c1 |= (prev_col_ << (16 - horizontal_shift));
                  //prev_col_ = oldcol;

                  if (crtc_->sscr_bit_8_)
                  {
                     for (int i = 0; i < 8; i++)
                     {
                        // todo : optimize this awfull fix !!!
                        unsigned char c =  (c1 >> (16 - ((i + 1) * 2))) & 0x3;
                        /*unsigned char c01 = c & 1;
                        unsigned char c02 = c & 2;
                        c = (c02 >> 1) + (c01 << 1);*/

                        buffer_to_display[i * 2] = ink_list_[c];
                        // The written ink is taken on the Mode 2 pixel 5 : 2nd half of the Mode 1 pixel 2
                        if (i == 2 && buffered_ink_available_)
                        {
                           monitor_->RecomputeColors();
                        }
                        buffer_to_display[i * 2 + 1] = ink_list_[c];
                     }
                     // Sprite
                     if ((sprite_lines_[((crtc_->vcc_) << 3) + crtc_->vlc_] & sprite_column_[crtc_->hcc_ - 1]) != 0)
                     DrawSprites(buffer_to_display);

                  }
                  else
                  {
                     PlusBorderBlock(buffer_to_display);

                  }
                  // next byte
                  END_OF_DISPLAY
               }
            [[fallthrough]];

            case 2:
            {
               if (plus_)
               {
                  unsigned short c1 = display_short_.word;
                  c1 = 0;
                  for (int i = 0; i < 8; ++i)
                  {
                     c1 += (((display_short_.byte.l &(0x80 >> i)) ? 0x80 : 0) >> i);
                  }
                  c1 <<= 8;
                  for (int i = 0; i < 8; ++i)
                  {
                     c1 += (((display_short_.byte.h &(0x80 >> i)) ? 0x80 : 0) >> i);
                  }

                  // Shift it
                  unsigned short oldcol = c1;
                  horizontal_shift = memory_->GetSSCR() & 0xF;
                  c1 >>= horizontal_shift;

                  // Add left remaining
                  c1 |= (prev_col_ << (16 - horizontal_shift));
                  prev_col_ = oldcol;

                  if (crtc_->sscr_bit_8_)
                  {
                     buffer_to_display[0] = ink_list_[(c1 >> (16 - (0 + 1))) & 0x1];
                     buffer_to_display[1] = ink_list_[(c1 >> (16 - (1 + 1))) & 0x1];
                     buffer_to_display[2] = ink_list_[(c1 >> (16 - (2 + 1))) & 0x1];
                     buffer_to_display[3] = ink_list_[(c1 >> (16 - (3 + 1))) & 0x1];
                     buffer_to_display[4] = ink_list_[(c1 >> (16 - (4 + 1))) & 0x1];
                     // The written ink is taken on the Mode 2 pixel 5
                     if (buffered_ink_available_) { monitor_->RecomputeColors(); }
                     buffer_to_display[5] = ink_list_[(c1 >> (16 - (5 + 1))) & 0x1];
                     buffer_to_display[6] = ink_list_[(c1 >> (16 - (6 + 1))) & 0x1];
                     buffer_to_display[7] = ink_list_[(c1 >> (16 - (7 + 1))) & 0x1];
                     buffer_to_display[0 + 8] = ink_list_[(c1 >> (8 - (0 + 1))) & 0x1];
                     buffer_to_display[1 + 8] = ink_list_[(c1 >> (8 - (1 + 1))) & 0x1];
                     buffer_to_display[2 + 8] = ink_list_[(c1 >> (8 - (2 + 1))) & 0x1];
                     buffer_to_display[3 + 8] = ink_list_[(c1 >> (8 - (3 + 1))) & 0x1];
                     buffer_to_display[4 + 8] = ink_list_[(c1 >> (8 - (4 + 1))) & 0x1];
                     buffer_to_display[5 + 8] = ink_list_[(c1 >> (8 - (5 + 1))) & 0x1];
                     buffer_to_display[6 + 8] = ink_list_[(c1 >> (8 - (6 + 1))) & 0x1];
                     buffer_to_display[7 + 8] = ink_list_[(c1 >> (8 - (7 + 1))) & 0x1];
                     
                     // Sprite
                     if ((sprite_lines_[((crtc_->vcc_) << 3) + crtc_->vlc_] & sprite_column_[crtc_->hcc_ - 1]) != 0)
                     DrawSprites(buffer_to_display);
                  }
                  else
                  {
                     PlusBorderBlock(buffer_to_display);

                  }

                  // next byte
                  END_OF_DISPLAY
               }

            }
            }
         }
         else
         {
            PlusBorderBlock(buffer_to_display);
            END_OF_DISPLAY
         }
      }
      //monitor_->IncVideoBuffer();
   }
   END_OF_DISPLAY
}


unsigned int GateArray::InkColour(unsigned char entry, unsigned char hardware_colour)
{
   const unsigned int asic_colour = memory_->UpdateAsicPalette(entry, hardware_colour & 0x1F, false);
   return plus_ ? asic_colour : ListeColorsIndex[(hardware_colour & 0x1F) | 0x40];
}

void GateArray::TickIO()
{
   // Something on IO Port ?
   // IORQ = 1 and Adress = 7F00 (01 for adress bit 15-14)
   unsigned char data = data_bus_->GetByteBus();
   if ((address_bus_->GetShortBus() & 0xC000) == 0x4000)
   {
      // Decodage
      switch (data & 0xE0)
      {

      case 0x00:  // PENR
      case 0x20:  // PENR
         pen_r_ = data & 0x1F;
         /*if ( m_bSpeed)
         {
            monitor_->RecomputeColors ();
         }*/

         break;
      case 0x40:  // INKR
      case 0x60:  // INKR
         // The border and the 16 inks are written by the same strobe (40010-simplified, sheet Registers, U401) and
         // reach the colour register through the same path : same position on the screen (9.2)
         if (monitor_->screen_->IsDisplayed())
         {
            // The new colour is displayed from the 2nd byte of the character of this microsecond
            // (9.2.2) : the colours are changed when the block is drawn, the palette of the ASIC now. On the ASIC
            // 40489, from the Mode 2 pixel 5 of the block (9.2.2, RealCpc P41 : see PlusBorderBlock)
            // A colour still pending (written out of the screen, or twice in the microsecond) first
            if (buffered_ink_available_) { monitor_->RecomputeColors(); }
            const bool border = (pen_r_ & 0x10) == 0x10;
            buffered_pen_     = border ? 0x10 : pen_r_;
            buffered_ink_     = InkColour(border ? 16 : pen_r_, data & 0x1F);
            buffered_ink_reg_ = data & 0x5F;
            buffered_ink_available_ = true;
         }
         else if ((pen_r_ & 0x10) == 0x10)
         {
            const unsigned int colour = InkColour(16, data & 0x1F);
            for (int i = 0; i < NB_BYTE_BORDER; i++)video_border_[i] = colour;
            border_reg_ = data & 0x5F;
         }
         else
         {
            ink_list_[pen_r_] = InkColour(pen_r_, data & 0x1F);
            ink_regs_[pen_r_] = data & 0x5F;
         }

         break;

      case 0x80:  // RMR
      case 0xA0:  // RMR
         if ((data & 0x20) == 0x20 && unlocked_)
         {
            memory_->SetRmr2(data & 0x1F);
         }
         else
         {
            screen_mode_ = data & 0x3;

            // l'indiquer � la m�moire
            memory_->SetInfROMConnected((data & 0x4) ? false : true);
            memory_->SetSupROMConnected((data & 0x8) ? false : true);

            if (data & 0x10)
            {
               // Remise a zero diviseur d'interruption, until the end of this microsecond (27.2)
               interrupt_counter_ = 0;
               r52_reset_held_ = true;
               sig_handler_->req_int_ = false;
               sig_handler_->int_delay_ = 0;
               sig_handler_->int_ = false;
               // The raster request flip-flop is reset (Arnold V 2.7) ; a DMA request of the ASIC still drives /INT
               // (CSig::Propagate)
               sig_handler_->int_is_raster_ = false;
               //m_Sig->AcqInt ();

               interrupt_raised_ = false;
            }
         }

         break;
      case 0xC0:
      case 0xE0:
         // MMR
      {
      }
      break;

      }

   }
   // PAL

   // Selected by A15 = 0 alone, A14 = 0 or 1. Measured on 3 real CPC (CRTC 0, 1, 2 ; disquettes de test, PALA14,
   // 2026-11-19) : &01C4 selects the bank on all of them, &3FC4 on the CRTC 0 and 2. The compendium (5.1, note *) finds
   // A14 = 0 selecting the PAL "on some CPC only" : on &3Fxx / &3Exx the CRTC 1 drives the bus too (CSig::Out).
   const unsigned short pal_address = address_bus_->GetShortBus();
   if (pal_present_ && (pal_address & 0x8000) == 0x0000)
   {
      // todo
      switch (data & 0xE0)
      {
      case 0xC0:  // Memory management
      case 0xE0:  // Memory management
      {
         // Decode 64k page
         unsigned char p = data & 0x38;
         p = p >> 3;
         unsigned char b = data & 0x3;
         unsigned char s = data & 0x4;
         s = s >> 2;
         memory_->ConnectBank(p, s, b);

         break;
      }
      default:
      {
         break;
      }
      }
   }
   //m_Sig->IORW = false;

   if ((address_bus_->GetShortBus() & 0x2000) == 0x0000)
   {
      // Numero de ROM logique
      unsigned char data = data_bus_->GetByteBus();
      memory_->SetLogicalROM(data);
      // Already read
      //m_Sig->IORW = false;
   }
}

void GateArray::TickDisplays()
{
}


void GateArray::ComputeSpritePerLine(int sprite_number)
{
   //for (int i = 0; i < 0x10; i++)
   {
      int sprite_nb = sprite_number;
      //for (int i = 0; i < 16 && sprite_col_begin[sprite_nb] + i < 0x200; i++)
      for (int i = 0; i < 0x200; i++)
         sprite_lines_[i]/*sprite_col_begin[sprite_nb]+ i]*/ &= ~(1<<sprite_nb);
      Memory::TSpriteInfo* sprite = memory_->GetSpriteInfo(sprite_number);
      if (sprite->displayed )
      {
         sprite_line_begin[sprite_nb] = sprite->y;
         int magy = sprite->sizey;
         for (int col = sprite->y; col < sprite->y+magy ; col++)
         {
            if (col > 0 && col < 0x200)
               sprite_lines_[col] |= (1 << sprite_number);
         }
      }
   }
}

void GateArray::ComputeSpritePerColumn(int sprite_number)
{
   Memory::TSpriteInfo* sprite = memory_->GetSpriteInfo(sprite_number);
   for (int i = 0; i < 0x100; i++)
      sprite_column_[i] &= ~(1 << sprite_number);
   if (sprite->displayed)
   {
      int offset = sprite->x >> 4;
      int i;
      for (i = offset; i < offset + (1<<(sprite->zoomx )); i++)
      {
         if (i >= 0) sprite_column_[i] |= (1 << sprite_number);
      }
      if ((sprite->x & 0xF) != 0 && (sprite->x >> 4) < 0xFF)
      {
         if (i >= 0) sprite_column_[i] |= (1 << sprite_number);
      }
   }
}

void GateArray::DrawSprites(int * buffer_display)
{
   short y = (crtc_->vcc_);
   short sc = crtc_->vlc_;
   y = (y << 3) + sc;
   short x = (crtc_->hcc_ - 1) << 4;
   // Check every sprite
   unsigned short sprite_to_draw = (sprite_lines_[y])& sprite_column_[crtc_->hcc_ - 1];
   int i = 15;
   while (sprite_to_draw != 0)
   {
      while ((sprite_to_draw & 0x8000) == 0)
      {
         sprite_to_draw <<= 1;
         i--;
      } 
      
      Memory::TSpriteInfo* sprite = memory_->GetSpriteInfo(i);

      short disp_x = (x - sprite->x);
      unsigned char magnification_x = sprite->zoomx - 1;
      unsigned char* sprite_data = memory_->GetSprite(i) + ((y - sprite->y) >> (sprite->zoomy - 1)) * 16;

      int buff_x = (x > sprite->x) ? 0: (sprite->x-x);
      int buff_max_x = ((sprite->sizex - disp_x)>16)?16: sprite->sizex - disp_x;

      disp_x += buff_x;

      for (; buff_x < buff_max_x; buff_x++)
      {
         // Display colour
         int col = sprite_data[(disp_x >> magnification_x) ] & 0xF;

         if (col != 0)
         {
            buffer_display[buff_x] = sprite_ink_list_[col];
         }
         disp_x++;
      }
     
      sprite_to_draw <<= 1;
      i--;
   
   }
}

// DMA sequencer of the ASIC, started by the rise of the HSYNC. PROVISIONAL MODEL (no schematic : model of the
// measures of plusdma on a real 6128 Plus, 2026-11-20, RealCpc README "1 bis", P12, and of P35, 2026-12-14). A slot
// counter clocked by the microsecond, cleared by the HSYNC rise.
// - On the HSYNC rise, the pause logic of each channel enabled in DCSR is clocked (DMA::HsyncTick : prescaler and
//   pause counters).
// - On its 3rd microsecond (2 us after the rise), a request flip-flop per channel samples "enabled in DCSR and not in
//   PAUSE" (LatchDMARequests). P35 (plusp35.cpr) : a write of DCSR (LD (nn),A) up to 2 us after the last one the
//   rise could see still starts the channel on this HSYNC ; Sonic GX writes DCSR 1 us before the rise in its bonus
//   stage loop (Bonus.asm, Bonus_MainLoop).
// - From that microsecond, the RAM goes to the channels whose flip-flop is set, one microsecond each, channel 0 first
//   (priority encoder) : the 2 bytes of the instruction. The instructions are then executed in the same order, one
//   per microsecond, after the last fetch. Measured, section A (DCSR read after d us, synchro on the PRI) : one
//   channel alone, any of the three, sets its INT flag 3 us after the HSYNC rise ; the 3 channels set theirs 5, 6 and
//   7 us after it (channel 0, 1, 2). PLUSDMA2 : the INT of channel 0 alone comes 3 us after the PRI.
void GateArray::HandleDMA()
{
   const unsigned char dcsr = memory_->GetDCSR();
   dma_ticked_ = dma_ask_ = 0;
   for (int c = 0; c < 3; ++c)
   {
      if ((dcsr & (1 << c)) == 0)
      {
         dma_list_[c].ClearPrescalarWrite();
      }
      else
      {
         dma_ticked_ |= (1 << c);
         if (dma_list_[c].HsyncTick())
            dma_ask_ |= (1 << c);
      }
   }
   dma_request_in_ = 2;
}

// The request flip-flops of the channels, 2 us after the HSYNC rise (see HandleDMA). A channel enabled after the
// rise did not have its pause logic clocked : it asks if it is not in PAUSE.
void GateArray::LatchDMARequests()
{
   const unsigned char dcsr = memory_->GetDCSR();
   bool fetch[3] = { false, false, false };
   int requests = 0;
   for (int c = 0; c < 3; ++c)
   {
      if ((dcsr & (1 << c)) == 0)
         continue;
      const bool ask = (dma_ticked_ & (1 << c)) ? ((dma_ask_ & (1 << c)) != 0) : !dma_list_[c].Paused();
      if (ask)
      {
         fetch[c] = true;
         ++requests;
      }
   }
   // The fetch of the first channel is in this microsecond : Clock() runs after this latch
   int slot = 0;
   for (int c = 0; c < 3; ++c)
   {
      if (fetch[c])
      {
         dma_list_[c].Schedule(1 + slot, 1 + requests + slot);
         ++slot;
      }
   }
}

DMA* GateArray::GetDMAChannel(int channel)
{
   return &dma_list_[channel];
}
