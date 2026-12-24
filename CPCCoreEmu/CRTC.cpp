#include "stdafx.h"
#include "CRTC.h"
#include "VGA.h"


// Type of register /
#define N      0x0
#define R      0x1
#define W      0x2
#define RW     0x3

#ifdef _LogCRC
#define LOG(str) \
   if (log_) log_->WriteLog (str);
#define LOGEOL if (log_) log_->EndOfLine ();
#define LOGB(str) \
   if (log_) log_->WriteLogByte (str);
#else
#define LOG(str)
#define LOGB(str)
#define LOGEOL
#endif


typedef  unsigned char  CRTCRegistersAcces[CRTC::MAX_CRTC] ;

CRTCRegistersAcces CRTCAccess[32] = {

//   TYPE 0                TYPE 1            TYPE 2               TYPE 3            TYPE4
{ W,                       W,                W,                   W,                W     },     // 0
{ W,                       W,                W,                   W,                W     },     // 1
{ W,                       W,                W,                   W,                W     },     // 2
{ W,                       W,                W,                   W,                W     },     // 3
{ W,                       W,                W,                   W,                W     },     // 4
{ W,                       W,                W,                   W,                W     },     // 5
{ W,                       W,                W,                   W,                W     },     // 6
{ W,                       W,                W,                   W,                W     },     // 7
{ W,                       W,                W,                   W,                W     },     // 8
{ W,                       W,                W,                   W,                W     },     // 9
{ W,                       W,                W,                   W,                W     },     // 10
{ W,                       W,                W,                   W,                W     },     // 11
{ RW,                      W,                W,                   RW,               RW     },     // 12
{ RW,                      W,                W,                   RW,               RW     },     // 13
{ RW,                      RW,               RW,                  RW,               RW     },     // 14
{ RW,                      RW,               RW,                  RW,               RW     },     // 15
{ R,                       R,                R,                   R,                R     },     // 16
{ R,                       R,                R,                   R,                R     },     // 17
{ N,                       N,                N,                   N,                N     },     // 18
{ N,                       N,                N,                   N,                N     },     // 19
{ N,                       N,                N,                   N,                N     },     // 20
{ N,                       N,                N,                   N,                N     },     // 21
{ N,                       N,                N,                   N,                N     },     // 22
{ N,                       N,                N,                   N,                N     },     // 23
{ N,                       N,                N,                   N,                N     },     // 24
{ N,                       N,                N,                   N,                N     },     // 25
{ N,                       N,                N,                   N,                N     },     // 26
{ N,                       N,                N,                   N,                N     },     // 27
{ N,                       N,                N,                   N,                N     },     // 28
{ N,                       N,                N,                   N,                N     },     // 29
{ N,                       N,                N,                   N,                N     },     // 30
{ N,                       N,                N,                   N,                N     },     // 31
};


// R8 bits kept on write, per CRTC type (Compendium 19.1/19.2) : bits 0-1 = interlace on all types,
// bits 4-5 = SKEW-DISPTMG (BORDER delay / force) on CRTC 0/3/4, bits 6-7 = cursor skew on CRTC 0 only.
// R3 bits kept on write (Compendium 4.3) : the VSYNC width (bits 7-4) only exists on CRTC 0/3/4, CRTC 1/2
// have a fixed 16 line VSYNC.
static unsigned char R3Mask(CRTC::TypeCRTC type_crtc)
{
   return (type_crtc == CRTC::UM6845R || type_crtc == CRTC::MC6845) ? 0x0F : 0xFF;
}

static unsigned char R8Mask(CRTC::TypeCRTC type_crtc)
{
   switch (type_crtc)
   {
   case CRTC::HD6845S:
      return 0xF3;
   case CRTC::AMS40489:
   case CRTC::AMS40226:
      return 0x33;
   default:
      return 0x03;
   }
}

CRTC::CRTC(void) : signals_(nullptr), gate_array_(nullptr), ppi_(nullptr), edge_pending_(0), edge_cycle_(0), play_back_(nullptr),
   log_(nullptr), cursor_line_(nullptr)
{
   DefinirTypeCRTC(UM6845R);

   Reset();
}

CRTC::~CRTC(void)
{
}

/*void CCRTC::SetBus (Bus* address_bus, Bus* data_bus)
{
   address_bus_ = address_bus;
   data_bus_ = data_bus;
}*/

void CRTC::Reset()
{
   status1_ = 0;
   status2_ = 0;


   memset(registers_mask_, 0xFF, 32);

   registers_list_[0] = 0x3F;   registers_mask_[0] = 0xFF;
   registers_list_[1] = 0x28;   registers_mask_[1] = 0xFF;
   registers_list_[2] = 0x2E;   registers_mask_[2] = 0xFF;
   registers_list_[3] = 0x8E & R3Mask(type_crtc_);   registers_mask_[3] = R3Mask(type_crtc_);
   registers_list_[4] = 0x26;   registers_mask_[4] = 0x7F;
   registers_list_[5] = 0x00;   registers_mask_[5] = 0x1F;
   registers_list_[6] = 0x19;   registers_mask_[6] = 0x7F;
   registers_list_[7] = 0x1E;   registers_mask_[7] = 0x7F;
   registers_list_[8] = 0x00;   registers_mask_[8] = R8Mask(type_crtc_);
   registers_list_[9] = 0x07;   registers_mask_[9] = 0x1F;

   registers_list_[10] = 0x0;   registers_mask_[10] =0x7F;
   registers_list_[11] = 0x0;   registers_mask_[11] =0x1F;
   registers_list_[12] = 0x20;  registers_mask_[12] =0x3F;
   registers_list_[13] = 0x0;   registers_mask_[13] =0xFF;
   registers_list_[14] = 0x0;   registers_mask_[14] =0x3F;
   registers_list_[15] = 0x0;   registers_mask_[15] =0xFF;
   registers_list_[16] = 0x0;   registers_mask_[16] =0x3F;
   registers_list_[17] = 0x0;   registers_mask_[17] =0xFF;

   

   // CRTC 1 status bit 6 : the "light pen register full" flip-flop, set by a rising edge on LPSTB (pin 3, expansion
   // port pin 47, 21.3.3), cleared by a read of R16 / R17. Nothing is connected to it on a bare CPC : it stays at 0
   // (SHAKER CRTC 1 - BE00 CHECK #0216 : bit 6 at 0 on every read of the status, photo)
   lightpen_input_ = false;

   adddress_register_ = 0;
   ComputeSyncWidths();

   hcc_ = 0;
   vcc_ = 0;
   vlc_ = 0;
   ma_ = 0;
   bu_ = 0;
   scanline_vbl_ = 0;
   horinzontal_pulse_ = 0;
   r4_reached_ = false;
   c9_managed_ = true;
   line_end_ = false;
   c4_increment_ = false;
   last_line_ = false;
   adjust_ = false;
   adjust_confirmed_ = false;
   adjust_end_ = false;
   r5_mode_reg_ = false;
   adjust_end_pending_ = false;
   frame_load_pending_ = false;
   vsync_allowed_ = false;
   c3h_load_ = false;
   frame_counter_ = 0;
   parity_r6_ = false;
   r6_eq_prev_ = false;
   vsync_mid_pending_ = false;
   interlace_line_ = false;
   parity_c9_ = false;
   rfd_parity_ = false;
   ivm_latched_ = false;
   c9_match_delayed_ = false;
   vsync_line_delay_ = false;
   c9_ivm_ = 0;
   io_pending_ = false;
   io_pending_address_ = 0;
   io_pending_data_ = 0;
   hsync_quarters_ = 0;
   hsync_quarters_previous_ = 0;
   hsync_ended_on_r2_ = false;
   hsync_end_c3l_ = 0;
   hsync_ended_ = false;
   hsync_pin_restart_previous_ = false;
   hsync_ = false;
   hsync_rise_ = false;
   hsync_fall_ = false;
   hsync_pin_stage_ = false;
   vma_reload_ = true;
   vma_reload_clear_ = false;
   rfd_ = false;
   last_line_sampled_ = false;
   hsync_prev_ = false;
   hsync_restart_ = false;
   vsync_end_pending_ = false;
   status_border_r6_ = false;
   c9_eq_r9_at_start_ = false;
   hsync_on_line_start_ = false;
   c0_from_reset_ = true;
   line_start_pending_ = false;
   r1_load_at_start_ = false;
   interlace_add_line_ = false;
   c3h_status_ = 0;
   frame_started_ = true;
   last_line_eq_ = false;
   dlp_ = false;
   gdl_reenabled_ = false;
   frame_end_no_extra_ = false;
   r8_parity_pending_ = 0;
   vsync_ghost_ = false;
   vertical_adjust_counter_ = 0;
   sscr_bit_8_ = 1;
//   m_LineCounter = 0;

   if ( signals_ != NULL)
   {
      signals_->h_sync_ = false;
      signals_->v_sync_ = false;
      signals_->hsync_fall_ = false;
      signals_->hsync_raise_ = false;

   }
   status_register_ = 0;

   r9_triggered_ = false;
   r4_triggered_ = false;

   even_field_ = true;
   v_no_sync_ = true;
   h_no_sync_ = true;
   mux_ = false;
   mux_set_ = false;
   mux_reset_ = false;
   // RESET forces DISPEN and VSYNC inactive
   ff1_ = false;
   ff3_ = false;
   ff4_ = false;
//   m_bResetVLC = false;

//   m_bTrickR4 = false;
   inc_vcc_ = false;
   dispen_history_ = 0;
   dispen_half0_ = false;
   dispen_half1_ = false;

   shifted_ssa_ = false;
   ssa_ready_ = false;

}

void CRTC::ComputeSyncWidths()
{
   horizontal_sync_width_ = (registers_list_ [3] & 0x0F);
   switch (type_crtc_)
   {
   case 0:  // R3 = vvvvhhhh, VSYNC 0 = 16 lines, HSYNC 0 = no HSYNC
      vertical_sync_width_ = registers_list_ [3] >> 4;
      if (vertical_sync_width_ == 0)vertical_sync_width_ = 16;
      break;
   case 1:  // R3 = xxxxhhhh, VSYNC always 16 lines, HSYNC 0 = no HSYNC
      vertical_sync_width_ = 16;
      break;
   case 2:  // R3 = xxxxhhhh, VSYNC always 16 lines, HSYNC 0 = 16 us
      vertical_sync_width_ = 16;
      if (horizontal_sync_width_ == 0) horizontal_sync_width_ = 16;
      break;
   case 3:
   case 4:
      vertical_sync_width_ = registers_list_ [3] >> 4;
      if (vertical_sync_width_ == 0)vertical_sync_width_ = 16;
      if (horizontal_sync_width_ == 0) horizontal_sync_width_ = 16;
      break;
   case MAX_CRTC:
   default:
      break;
   }
}

// HSYNC generation, once per CRTC character, after C0 has been updated (Compendium 14 & 15).
// C3l (horinzontal_pulse_) is a 4-bit counter, reset when the HSYNC starts on C0=R2 : the
// HSYNC ends when C3l reaches R3l (R3l=0 : 16 us on CRTC 2, 3, 4 - no HSYNC at all on CRTC 0, 1).
// C0=R2 is ignored while the HSYNC is active.
void CRTC::ClockHSync(bool& started, bool& ended)
{
   started = ended = false;
   const bool c0_is_r2 = (hcc_ == registers_list_[2]);
   hsync_ended_on_r2_ = false;
   hsync_ended_ = false;

   if (hsync_)
   {
      horinzontal_pulse_ = (horinzontal_pulse_ + 1) & 0x0F;

      if (type_crtc_ == UM6845R && horizontal_sync_width_ == 0)
      {
         // CRTC 1 keeps handling R3l=0 (no HSYNC) during the HSYNC : it is cancelled (14.5.2)
         ended = true;
      }
      else if (horinzontal_pulse_ == (horizontal_sync_width_ & 0x0F))
      {
         if (c0_is_r2 && type_crtc_ != HD6845S)
         {
            // CRTC 1, 2, 3, 4 : C0=R2 on the last HSYNC position prevents the HSYNC from ending,
            // and C3l, which is not reset, overflows (15.3). CRTC 1 drops and raises the signal
            // again fast enough to be invisible, but the GATE ARRAY sees a new HSYNC (15.3.4).
            if (type_crtc_ == UM6845R)
            {
               hsync_fall_ = true;
               hsync_rise_ = true;
               hsync_restart_ = true;   // end strobe without a falling edge of hsync_
            }
         }
         else
         {
            // CRTC 0 is protected : the HSYNC ends, and cannot restart on this position (15.3) as long as
            // C3l==R3l holds (see HSyncEndComparatorChanged)
            ended = true;
            hsync_ended_on_r2_ = c0_is_r2;
            hsync_ended_ = true;
            hsync_end_c3l_ = horinzontal_pulse_;
         }
      }

      if (ended)
      {
         hsync_ = false;
         hsync_fall_ = true;
         horinzontal_pulse_ = 0;
      }
   }
   else if (c0_is_r2 && horizontal_sync_width_ == 0 && type_crtc_ == UM6845R)
   {
      // CRTC 1, R3l = 0 : the HSYNC flip-flop is set by C0 = R2 and reset at once by C3l == R3l (0) : no HSYNC on
      // the pin (14.5.2), but the end strobe of the HSYNC is there (C3h clock, ClockTick1)
      hsync_restart_ = true;
   }
   else if (c0_is_r2 && horizontal_sync_width_ != 0)
   {
      hsync_ = true;
      hsync_rise_ = true;
      horinzontal_pulse_ = 0;
      started = true;
   }
}

// CRTC 0, 1, 2 : the HSYNC pin follows the C0==R2 and C3l==R3l comparators as soon as their inputs
// change, not only on the clock edge. A register written during the character (the latch follows the
// bus from the T-state where IORQ is seen, see CRTC::Out) moves the edge inside the character :
// - R2.JIT (14.7.1) : R2 written with the current C0 starts the HSYNC on that T-state (OUT(C),r8 :
//   0.25 us late ; OUTI : on the character start, as if R2 had been written before). C3l starts at 0 on
//   this character, the length is unchanged.
// - R3.JIT (14.5.4) : R3l written with the current C3l ends the HSYNC on that T-state (OUT(C),r8 :
//   0.25 us after the end it would have had ; OUTI : on the character start). On CRTC 0, 1 the first
//   microsecond (C3l=0) with R3l=0 cuts the HSYNC (OUTI : it never starts) ; CRTC 2 R3l=0 is 16 us.
//   CRTC 1 handles R3l=0 (no HSYNC) during the whole HSYNC : it is cut (14.5.2).
// CRTC 3, 4 synchronise the HSYNC with the display : no JIT (14.5.4.4, 14.7.2).
// CRTC 0 : a restart on the position where the HSYNC has just ended, R3l rewritten there (15.3.3).
bool CRTC::HSyncPinFollowsComparators() const
{
   return type_crtc_ == HD6845S || type_crtc_ == UM6845R || type_crtc_ == MC6845;
}

// Instant of an HSYNC pin edge, in 1/16 us (Mode 2 pixels of the GATE ARRAY) from the start of the
// microsecond of the character where it happens : clock edge (t_state 0, or I/O on T-state 0) or I/O on
// T-state q, plus the propagation delay of the circuit, which depends on the CRTC (16.2.2 : 1 or 2 pixels
// around the clock, type and tolerance of the circuit). Measured through the black of the GATE ARRAY,
// which follows the pin (9.3.4.2, 14.5.4, 14.7 ; R3l = 2 : 32 / 32 / 33 pixels, 28 / 29 / 29 in R2.JIT) :
// - CRTC 0 : 4 pixels after the clock or the I/O ;
// - CRTC 1 : 5 pixels after the clock, 4 after an I/O ;
// - CRTC 2 : rising edge 3 pixels after the clock or the I/O, falling edge 4 ;
// - CRTC 3, 4 : the pin is one microsecond late (ClockHSyncPin), then 2 pixels (CRTC 4 : 19th pixel after
//   the start of the character R2-1 displayed ; CRTC 3, not measured : like the CRTC 4).
unsigned int CRTC::HSyncPinEdge(bool rise, unsigned int t_state) const
{
   switch (type_crtc_)
   {
   case HD6845S:
      return 4 * t_state + 4;
   case UM6845R:
      return (t_state == 0) ? 5 : 4 * t_state + 4;
   case MC6845:
      return 4 * t_state + (rise ? 3 : 4);
   default:
      return 2;
   }
}

// Pixel of the block of the microsecond where the GATE ARRAY sees the VSYNC pin rise, on the clock edge
// that brings C4 to R7 (16.2.1, R7 programmed before) : the black starts on the 5th pixel (CRTC 0, 2),
// the 6th (CRTC 1) or the 2nd (CRTC 4) of the character displayed then. Not delayed by a microsecond on
// the ASIC, unlike the HSYNC. CRTC 3 : not measured, like the CRTC 4.
unsigned int CRTC::VSyncPinEdge() const
{
   switch (type_crtc_)
   {
   case HD6845S:
   case MC6845:
      return 4;
   case UM6845R:
      return 5;
   default:
      return 1;
   }
}

// Pixels the VSYNC black of the GATE ARRAY lasts after the end of the 26th HSYNC (14.9) : 1 pixel Mode 2
// on CRTC 0 and 1, none on CRTC 2, 3 and 4 (the black ends with the HSYNC).
unsigned int CRTC::VSyncBlackEndDelay() const
{
   return (type_crtc_ == HD6845S || type_crtc_ == UM6845R) ? 1 : 0;
}

// R2 written : C0==R2 starts the HSYNC
void CRTC::HSyncStartComparatorChanged(unsigned int t_state)
{
   if (type_crtc_ == AMS40489 || type_crtc_ == AMS40226)
   {
      // CRTC 3, 4 : the start comparator (C0vs==R2) acts as soon as R2 changes, but the pin goes through the
      // register that synchronises it with the display (ClockHSyncPin) : R2 written with C0 starts the internal
      // HSYNC during this character, the register samples it on the edge that ends the character. The black zone
      // is not later than with R2 written before, the HSYNC is deferred (14.7.2, R2.JIT ; SHAKER #00B5, #00B6)
      if (!hsync_ && hcc_ == registers_list_[2] && horizontal_sync_width_ != 0)
      {
         hsync_ = true;
         horinzontal_pulse_ = 0;
         hsync_pin_stage_ = true;
      }
      return;
   }
   if (!HSyncPinFollowsComparators() || hsync_) return;
   if (hcc_ == registers_list_[2] && horizontal_sync_width_ != 0 && (hsync_quarters_previous_ & 0x08) == 0)
   {
      hsync_quarters_ |= (0x0F << t_state) & 0x0F;
      hsync_ = true;
      signals_->h_sync_ = true;
      signals_->hsync_raise_ = true;
      horinzontal_pulse_ = 0;
   }
}

// R3 written : C3l==R3l ends the HSYNC
void CRTC::HSyncEndComparatorChanged(unsigned int t_state)
{
   const unsigned char r3l = registers_list_[3] & 0x0F;
   if (type_crtc_ == AMS40489 || type_crtc_ == AMS40226)
   {
      // CRTC 3, 4 : the end comparator acts as soon as R3l changes, but the pin goes through the register
      // that synchronises it with the display (ClockHSyncPin) : R3l written with C3l ends the HSYNC on the
      // next character edge, as if programmed before, no R3.JIT (14.5.4.4). R3l = 0 is 16 us
      if (hsync_ && horinzontal_pulse_ != 0 && horinzontal_pulse_ == r3l)
      {
         hsync_ = false;
         horinzontal_pulse_ = 0;
         // The register samples the internal HSYNC on the edge that ends the character
         hsync_pin_stage_ = false;
      }
      // The other way : C3l has just reached R3l, R3l written with another value during this character releases the
      // comparator before that edge. The HSYNC goes on, C3l too. SHAKER D #030E (R0 = 1, R2 = 0, R3 1 -> 6 on the
      // character where the HSYNC of 1 us ends) : the C-HSYNC is not moved, the band is straight on the photos of
      // CRTC 3 and 4 ; also #0306 to #030D and #0381. PROVISIONAL (RealCpc README, P42) : one write position only
      else if (hsync_ended_ && !hsync_ && r3l != hsync_end_c3l_)
      {
         hsync_ended_ = false;
         hsync_ = true;
         horinzontal_pulse_ = hsync_end_c3l_;
         hsync_pin_stage_ = true;
      }
      return;
   }
   if (!HSyncPinFollowsComparators()) return;
   // CRTC 0 (15.3.3) : on C0=R2+R3l with C0==R2 again, the end comparator (C3l==R3l) inhibits the start.
   // R3l rewritten on this character releases it : the HSYNC starts again on the T-state of the I/O (as
   // an R2.JIT), C3l is not reset and goes on counting (overflow up to the new R3l).
   if (type_crtc_ == HD6845S && !hsync_ && hsync_ended_on_r2_ && r3l != 0 && r3l != hsync_end_c3l_)
   {
      hsync_ended_on_r2_ = false;
      hsync_quarters_ |= (0x0F << t_state) & 0x0F;
      hsync_ = true;
      signals_->h_sync_ = true;
      signals_->hsync_raise_ = true;
      horinzontal_pulse_ = hsync_end_c3l_;
      return;
   }
   if (!hsync_) return;
   bool end;
   if (type_crtc_ == UM6845R && r3l == 0)
      end = true;
   else if (type_crtc_ == MC6845)
      end = (horinzontal_pulse_ != 0 && horinzontal_pulse_ == r3l);
   else
      end = (horinzontal_pulse_ == r3l);
   if (end)
   {
      hsync_quarters_ &= ~((0x0F << t_state) & 0x0F);
      hsync_ = false;
      signals_->h_sync_ = false;
      horinzontal_pulse_ = 0;
      // Cut on the T-state where it started : there was no HSYNC at all
      if (hsync_quarters_ != 0)
         signals_->hsync_fall_ = true;
   }
}

// DISPTMG output, after the SKEW-DISPTMG function of R8 (bits 5-4, CRTC 0/3/4 only - Compendium 19.2) :
// 00 : no delay, 01/10 : the border is handled 1/2 characters later, 11 : BORDER ON (no display).
// A change of R8 is taken into account immediately within the line.
bool CRTC::DispEn(int half) const
{
   const int skew = (registers_list_[8] >> 4) & 0x03;
   switch (skew)
   {
   case 0:
      // CRTC 1 : R6=0 forces the border as long as it stays 0 (18.3.3)
      return (half ? dispen_half1_ : dispen_half0_) && !(type_crtc_ == UM6845R && registers_list_[6] == 0) && !R1BorderNow();
   case 3:
      return false;
   default:
      // The SKEW delay line keeps one value per character (ClockDispTmg)
      return ((dispen_history_ >> (2 * (skew - 1) + (half ? 1 : 0))) & 1) != 0;
   }
}

// CRTC 0/2 : DISPEN over the two halves of a character. The outputs are latched on both edges of the
// character clock (17.6, 18.2.2, 18.3.2) :
// - phase A (character start) : C4==R6 sets the R6 border, else the first line of a frame (C4=C9=0) clears it while
//   the R1 border is not active ;
// - phase B (half character) : the first line clears the R6 border, else C4==R6 sets it ; C0==R0 sets the border for
//   the second half only (cleared by the next character) : when R1>R0 it replaces C0==R1.
// On the first line with R6=0 both happen on every character : one border byte, then one displayed byte. It is the
// order of the two steps of 18.3.2 (border set by C4 = R6, then cleared by the new frame) ; its sentence "ON at the
// start of the character, OFF 0.5 us later" says the opposite. SHAKER A R6 STORIES #009C, photos of CRTC 0 and 2 : in
// mode 2 the dashes show the odd characters of the title, the first one starts one byte after the edge of the window.
void CRTC::ClockDispEnHalvesCrtc02()
{
   // The first line is a latch loaded by the line end (frame_started_), not a decode of C4 = C9 = 0.
   // CRTC 0 : each C0 reset loads it with the end of the frame. With R0 = 0 on the first line, the next C0 reset clears
   // it although C4 and C9 stay frozen at 0 : R6 = 0 written then sets the border until the next frame, also when R6 and
   // R0 are set back (SHAKER B CRT000LL #021B, photo)
   // CRTC 2, PROVISIONAL (RealCpc/README.md, P3) : the R6 border is cleared by the first line of a frame that
   // really started (C4 returned to 0 by the last line), not by a C4 that overflowed back to 0 : 15.5.2 "as long
   // as C4 never reached R6", and the screens of 15.6 that stay border while C4 overflows
   const bool first_line = (vcc_ == 0 && vlc_ == 0 && ff1_ && !R1BorderNow() && frame_started_);
   const bool r6_eq = (vcc_ == registers_list_[6]);
   if (r6_eq)
      ff3_ = false;
   else if (first_line)
      ff3_ = true;
   dispen_half0_ = ff1_ && ff3_;

   if (first_line)
      ff3_ = true;
   dispen_half1_ = ff1_ && ff3_ && hcc_ != registers_list_[0];
}

// CRTC 0 ParitéC9 in Interlace Video Mode : ParitéFrame, alternated on each C4 when R9 is odd (19.5.2)
unsigned int CRTC::ParityC9Crtc0() const
{
   return (even_field_ ? 0 : 1) ^ (registers_list_[9] & vcc_ & 1);
}

// CRTC 0, Interlace Video Mode : 5-bit comparator between C9 and R9, the bit 0 of both sides being ParitéC9 (19.8.1).
// The IVM state of C9 is taken at the line start : C9 as it is on the line where R8 = 3 is written, C9 x 2 afterwards,
// its high bit lost : C9 = 3 and C9 = 19 both match R9 = 6
bool CRTC::C9MatchesR9Crtc0() const
{
   const unsigned int parity = ParityC9Crtc0();
   const unsigned int c9 = ivm_latched_ ? (((vlc_ << 1) | parity) & 0x1F) : vlc_;
   return c9 == ((registers_list_[9] & 0x1Eu) | parity);
}

// End of character comparator (C9==R9), Interlace Video Mode included (19.8)
bool CRTC::C9EqualsR9() const
{
   const unsigned char r9 = registers_list_[9];
   if (type_crtc_ == HD6845S)
   {
      // R9 odd, even line : the match of the line before, registered at the line start
      const bool delayed_line = (r9 & 1) != 0 && ParityC9Crtc0() == 0;
      // CRTC 0 : the IVM state of the address is taken at the line start, the parity in the R9 test at once.
      // IVM left during the line, C9.VMA is compared with R9 without the parity (19.8.1). The registered match does
      // not depend on R8 any more : R8 = 0 written on the additional line of an even row (R9 = 5, C9 = 3) still ends
      // the row (SHAKER B #013A, 4 lines less on the photo, and its AUTOSYNC R5 = #05 on #03ED)
      if (!InterlaceVideo())
         return AddressC9() == r9 || (delayed_line && c9_match_delayed_);
      // R9 odd, even lines : one line more than the comparator gives (R9 = 7 : 0 2 4 6 8, 19.5.2). It comes from a
      // stage that delays the match by one line, clocked with C9 : R9 = 5 and R8 = 3 written on C9 = 4 end the
      // character on the next line, on C9 = 5 they miss it and C9 overflows, on C9 = 2 it ends on C9 = 19 and not
      // on 3 (SHAKER B #0180, #0184, #0186, bands measured on the photos)
      if (delayed_line)
         return c9_match_delayed_;
      return C9MatchesR9Crtc0();
   }
   else if (!InterlaceVideo())
   {
      return vlc_ == r9;
   }

   switch (type_crtc_)
   {
   case UM6845R:
      // C9 carries the parity and counts by 2 : compared without its bit 0, after adding !R9.0 (19.8.2)
      return ((vlc_ + ((r9 & 1) ? 0 : 1)) & 0x1E) == (r9 & 0x1E);
   default:
      // CRTC 2 : C9 is compared with R9 normally, the address uses the C9.IVM counter (19.8.3)
      return vlc_ == r9;
   }
}

// C9 used by the GATE ARRAY to build the address : C9.VMA = 2 x C9 | ParitéC9 on CRTC 0 in Interlace Video Mode
unsigned char CRTC::AddressC9() const
{
   if (type_crtc_ == HD6845S && ivm_latched_)
      return ((vlc_ << 1) | ParityC9Crtc0()) & 0x1F;
   // CRTC 2 : C9.VMA = 2 x C9.IVM | ParitéFrame, taken at once when R8 changes (19.8.3)
   if (type_crtc_ == MC6845 && InterlaceVideo())
      return ((c9_ivm_ << 1) | (even_field_ ? 0 : 1)) & 0x1F;
   return vlc_;
}

// CRTC 0/2 : ParitéR6 is loaded with the opposite of ParitéFrame on the rising edge of the C4==R6
// comparator (the one that sets the R6 border). With R6 > R4 it is never loaded : the parity freezes (19.5.2)
void CRTC::ClockParityR6()
{
   const bool eq = (vcc_ == registers_list_[6]);
   if (eq && !r6_eq_prev_)
   {
      parity_r6_ = even_field_;
   }
   r6_eq_prev_ = eq;
}

// MID-VSYNC : a VSYNC condition met on an even frame in interlace starts the VSYNC when C0 reaches R0/2 (19.7)
bool CRTC::ClockMidVSync()
{
   if (vsync_mid_pending_ && hcc_ == registers_list_[0] / 2)
   {
      vsync_mid_pending_ = false;
      return true;
   }
   return false;
}

// LPSTB rising edge (pin 3, expansion connector pin 47). The 6845 latches its refresh address (MA0-MA13) in the light
// pen register R16 (bits 13-8) / R17 (bits 7-0) ; the CRTC 1 also sets its "light pen register full" status bit,
// cleared when R16 / R17 is read. The compendium does not describe it (22).
// PROVISIONAL (RealCpc README, 1 bis, P19) : the address of the character the CRTC is on when the beam lights the pen,
// without the delays of the chip (the datasheets give one to three characters depending on the type, the software
// calibrates them) ; the same on every CRTC type, the Plus ASIC included.
void CRTC::LightPenStrobe()
{
   registers_list_[16] = static_cast<unsigned char>((ma_ >> 8) & 0x3F);
   registers_list_[17] = static_cast<unsigned char>(ma_ & 0xFF);
   lightpen_input_ = true;
}

// Register read on &BF00 (and &BE00 on CRTC 3/4) - Compendium 21.2
unsigned char CRTC::ReadRegister()
{
   if (type_crtc_ == AMS40489 || type_crtc_ == AMS40226)
   {
      // Only the 3 low bits of the selected register are used (21.2.3)
      switch (adddress_register_ & 0x07)
      {
      case 0:
         lightpen_input_ = false;
         return registers_list_[16];
      case 1:
         lightpen_input_ = false;
         return registers_list_[17];
      case 2: // Status 1 (R10) - 21.3.4.1
      {
         // Bits 3, 4 (HSYNC start / end) are latched by the tick ; the others decode the counters and registers.
         // Bit 5 : the inverted output of the C3h == R3h comparator (4 bits) that ends the VSYNC (CRTC_3_4.cpp) : 0 on
         // the last VSYNC line (R3h = 1 .. 15). C3h runs past the VSYNC up to 0 : with R3h = 0 the bit is 1 on the
         // first 15 VSYNC lines and 0 elsewhere (21.3.4.1). PROVISIONAL (RealCpc/README.md, P6)
         const unsigned char r0 = registers_list_[0];
         unsigned char status = (status1_ & 0x18) | 0x40;
         if (c3h_status_ != ((registers_list_[3] >> 4) & 0x0F)) status |= 0x20;
         if (hcc_ == r0) status |= 0x01;
         if (hcc_ != r0 / 2) status |= 0x02;
         if (!(r0 >= registers_list_[1] && hcc_ == ((registers_list_[1] - 1) & 0xFF))) status |= 0x04;
         const bool vma_lsb_wraps = (hcc_ != r0) ? ((ma_ & 0xFF) == 0xFF) : ((bu_ & 0xFF) == 0x00);
         if (!vma_lsb_wraps) status |= 0x80;
         return status;
      }
      case 3: // Status 2 (R11) - 21.3.4.2
      {
         // "C9 = R9" is the output of the comparator that ends the character : a magnitude one, C9 >= R9 (10.3.4). In
         // IVM the odd frames end their characters on C9 = R9 + 1 when R9 is even : the output is set there too
         // (SHAKER D #03E2, R9 = 6 : bit 5 = 0 on C9 = 6 of the even frames and on C9 = 7 of the odd ones, photos)
         const bool c9_eq_r9 = (vlc_ >= registers_list_[9]);
         const bool last_char_of_line = c9_eq_r9 && hcc_ == registers_list_[0];
         // Bit 4 ("always 1", 21.3.4.2) : the output of the magnitude comparator that ends the lines added after
         // C4 = R4, "C9 >= number of lines to add" (11.2.6). C9 counts these lines ; the number is R5, plus the
         // interlace line of the even frames (19.6.4). It reads the input of the C9 register : on C0 = R0, the value
         // C9 is about to take. The bit is then 1 without R5 ; with R5 = 8 it is 0 but on the last character of the
         // frame ; in IVM without R5 it is 0 on C9 = 0 of the even frames only.
         // PROVISIONAL (RealCpc/README.md, P7), from SHAKER : STATUS FIESTA (SHAKE27D #9736, R4 = 37, R5 = 8) expects
         // a 0 on the microseconds 0 to #4DFE of the frame and a 1 on #4DFF ; the R5 search (#835A) counts, from
         // C4 = R4, C9 = R9, the lines up to that 1 ; photos D #03D7 (R5 = 0 : 1), #03DD (R5 = 8 : 0) and #03E1
         // (IVM, R5 = 0 : 0 where bit 7 of #03E4 shows C9 = 0)
         const bool last_char = hcc_ == registers_list_[0];
         const int c9_step = (!adjust_ && !interlace_line_ && InterlaceVideo()) ? 2 : 1;
         const int c9_next = !last_char ? vlc_ : (last_char_of_line && !adjust_ && !interlace_line_) ? 0 : vlc_ + c9_step;
         const int lines_to_add = registers_list_[5] + ((InterlaceOn() && even_field_) ? 1 : 0);
         unsigned char status = (c9_next >= lines_to_add) ? 0x10 : 0x00;
         // Bit 0 : the last character of the last line (C4 = R4, C9 = R9, C0 = R0). During the additional lines C9
         // is compared with R5, not R9 (11.2.6), and the additional interlace line is not a last line (19.6.4) :
         // STATUS FIESTA (SHAKE27D #9339 : R4 = 37, R5 = 8) expects 0 on #4BFF only, 1 on the 512 us of the
         // additional lines
         if (!(last_char_of_line && vcc_ == registers_list_[4] && !adjust_ && !interlace_line_)) status |= 0x01;
         if (!(last_char_of_line && vcc_ == ((registers_list_[6] - 1) & 0x7F))) status |= 0x02;
         if (!(last_char_of_line && vcc_ == ((registers_list_[7] - 1) & 0x7F))) status |= 0x04;
         if (frame_counter_ & 0x10) status |= 0x08;
         if (!c9_eq_r9) status |= 0x20;
         if (last_char_of_line || (vlc_ == 0 && hcc_ != registers_list_[0])) status |= 0x80;
         status2_ = status;
         return status;
      }
      case 4:
         return registers_list_[12];
      case 5:
         return registers_list_[13];
      case 6:
         return registers_list_[14];
      default:
         return registers_list_[15];
      }
   }

   if (adddress_register_ == 16 || adddress_register_ == 17)
   {
      lightpen_input_ = false;
   }

   if (adddress_register_ == 31 && type_crtc_ == UM6845R)
   {
      // Unused register on UM6845R, reads non-zero (21.2.2)
      status_register_ &= 0x7F;
      return 0xFF;
   }

   // Readable registers depend on the CRTC (21.2.1, 21.2.2) : any other one reads 0
   if ((CRTCAccess[adddress_register_][type_crtc_] & R) == R)
      return registers_list_[adddress_register_];
   return 0;
}

unsigned char CRTC::In ( unsigned short address )
{
   if (( address & 0x4300) == 0x0000)
   {
      //m_Sig->IORW = false;
      return adddress_register_;
   }

   else if (( address & 0x4300) == 0x0200)
   {
      // Adress = 0xBExx (Compendium 21.3)
      switch (type_crtc_ )
      {
      case UM6845R:
         // Status register : bit 6 = light pen, bit 5 = BORDER R6
         // Status register : bit 6 = light pen, bit 5 = BORDER R6 state, updated at the line end (21.3.3)
         return status_register_|(status_border_r6_?0x20:0x00)| (lightpen_input_?0x40:0);
      case AMS40489:
      case AMS40226:
         // Mirror of the read port
         return ReadRegister();
      default:
         // No status register on CRTC 0 and 2
         return 0xFF;
      }
   }
   else if (( address & 0x4300) == 0x0300)
   {
      // Adress = 0xBFxx
      return ReadRegister();
   }
   return signals_->data_bus_->GetByteBus();
}

// Bus interface (Compendium 4.4.3, 4.4.4, diagrams B and C).
// The CRTC is not wired to RD/WR : it samples its chip select (IORQ + address) while its clock
// window is open, and the register latch follows the data bus from that moment.
// The Z80 asserts IORQ on T2 of the I/O cycle, whose position in the microsecond depends on
// the instruction (wait states of the Gate Array) : T-state 0 for OUTI/OUTD/OUT(n),A,
// T-state 1 for OUT(C),r8 and OUT(C),0.
// - Gate Array (CRTC 0, 1, 2) : CLK is high during pixels 0..4 of the microsecond (16.2.2),
//   so an I/O asserted on T-state 0 or 1 is taken during the current character.
// - ASIC (CRTC 3, 4) : the window spans the end of the previous microsecond and the start
//   of the current one : only T-state 0 is taken now. OUT(C),r8 is missed and taken by the
//   next window, while IORQ is still asserted (wait states) : 4th microsecond instead of 3rd.
//   CRTC 3 only : with the ROM select active during the I/O (A13 = 0), it takes it 1 us earlier, on the
//   current window, as CRTC 0, 1, 2 (12.5 : the printer, PPI or FDC select do not change it ; not CRTC 4).
unsigned int CRTC::LastTStateInWindow(unsigned short address) const
{
   if (type_crtc_ == AMS40489)
      return ((address & 0x2000) == 0) ? 1 : 0;
   return (type_crtc_ == AMS40226) ? 0 : 1;
}

void CRTC::Out (unsigned short address, unsigned char data, unsigned int t_state)
{
   if (t_state > LastTStateInWindow(address))
   {
      io_pending_ = true;
      io_pending_address_ = address;
      io_pending_data_ = data;
      return;
   }
   WriteBus(address, data, t_state);
}

// Next window : a pending I/O is taken at the start of the next character
void CRTC::ClockBusInterface()
{
   // CRTC 1, 4th microsecond of an OUT on R8 that switched the Interlace Video Mode (19.5.3, tables p211-212) :
   // - on : with ParitéFrame even, ParitéC9 = C4.0 and not R9.0 ; ParitéFrame = ParitéFrame and (ParitéC9 xor
   //   (C4.0 and not R9.0)) ;
   // - off : ParitéFrame = ParitéC9.
   if (r8_parity_pending_ != 0)
   {
      const unsigned int c4_odd_r9_even = (vcc_ & 1) & ((registers_list_[9] & 1) ^ 1);
      unsigned int parity_frame = even_field_ ? 0 : 1;
      // During the parity state of a R.F.D. the value of the 3rd microsecond is in C9.0 only (see WriteBus, R8)
      unsigned int parity_c9 = rfd_parity_ ? (vlc_ & 1) : (parity_c9_ ? 1 : 0);
      if (r8_parity_pending_ == 1)
      {
         if (parity_frame == 0)
            parity_c9 = c4_odd_r9_even;
         parity_frame = parity_frame & (parity_c9 ^ c4_odd_r9_even);
      }
      else
      {
         parity_frame = parity_c9;
      }
      if (!rfd_parity_)
         parity_c9_ = (parity_c9 != 0);
      vlc_ = (vlc_ & 0x1E) | parity_c9;
      even_field_ = (parity_frame == 0);
      r8_parity_pending_ = 0;
   }
   if (io_pending_)
   {
      io_pending_ = false;
      WriteBus(io_pending_address_, io_pending_data_, 0);
   }
}

void CRTC::WriteBus (unsigned short address, unsigned char data, unsigned int t_state)
{
   // Something to decode from Adress ?
   // Conditions are :
   // EN = 1
//   if ( m_Sig->IORW == true)
   {
      //unsigned char data = data_bus_->GetByteBus ();
      // Adress = 0xBCxx
      if ((address & 0x4300) == 0x0000) // x0xxxx00
      {
         // Select Register
         adddress_register_ = data & 0x1F ;
         //m_Sig->IORW = false;
      }
      else if ((address & 0x4300) == 0x0100) // x0xxxx01
      {
         // Adress = 0xBDxx
         // Ecriture
         if ( (CRTCAccess[adddress_register_][type_crtc_] & W) == W )
         {
            // LOG : Only if change occurs
#ifdef _LogCRC
            if (m_Register[m_AdressRegister] != (data & (m_RegisterMask[m_AdressRegister])))
            {
               LOG(_T("CRTC CHANGE : Reg "));
               LOG(m_AdressRegister);
               LOG(_T(" = "));
               LOG(data & (m_RegisterMask[m_AdressRegister]));
               LOGEOL
            }
#endif
            const unsigned char previous_value = registers_list_[adddress_register_];
            registers_list_[adddress_register_] = (data & (registers_mask_[adddress_register_]));

            // Case of some type of CRTC - TODO
            switch ( adddress_register_)
            {
            case 0:

               // R0=0 is a valid value on every CRTC (Compendium 13.2.6 for CRTC 0)
               // CRTC 1 : R0 written with the current C0, the C0 == R0 comparator output rises (11.2.4)
               if (type_crtc_ == UM6845R && previous_value != hcc_ && registers_list_[0] == hcc_)
               {
                  SampleLastLine1();
               }
               break;
            case 2:
               HSyncStartComparatorChanged(t_state);
               break;
            case 3:  // VSync width depends on the CRTC type*
               // A new VSYNC width is only compared when C3h is incremented (Compendium 14.2)
               ComputeSyncWidths();
               HSyncEndComparatorChanged(t_state);
               break;
            case 5:
               {
                  // CRTC 1 : R5 going from 0 to another value while C0==R0 changes the R5 comparator while the
                  // line end is being processed : R.F.D., VMA is reloaded from R12/R13 whatever C4 (11.6)
                  if (type_crtc_ == UM6845R && previous_value == 0 && registers_list_[5] != 0 && hcc_ == registers_list_[0])
                  {
                     rfd_ = true;
                  }
                  break;
               }
            case 8:
               {
                  // The interlace parity flip-flops are clocked by the R8 write (19.5.3, 19.5.5)
                  const bool ivm_before = ((previous_value & 0x03) == 0x03);
                  const bool ivm_after = InterlaceVideo();
                  if (type_crtc_ == UM6845R && ivm_before != ivm_after)
                  {
                     // CRTC 1, 3rd microsecond of the OUT (the I/O) : ParitéC9 = C9.0 xor (C4.0 and not R9.0). The bit 0
                     // of C9 is the ParitéC9 flip-flop (C9 carries the parity, 19.8.2) : it changes with it, in the middle
                     // of the line. The 4th microsecond is clocked on the next character (ClockBusInterface)
                     const unsigned int c4_odd_r9_even = (vcc_ & 1) & ((registers_list_[9] & 1) ^ 1);
                     // Once a R.F.D. has set the parity state (11.6), the ParitéC9 its C9 == R9 test uses is held to
                     // the frame end : the R8 write gives its value to C9.0 and, on the 4th microsecond, to ParitéFrame
                     // (so to the next frame) only. SHAKER D RFD ROUND 2, "IVM ON/OFF AFTER RFD" (#0399 to #039B,
                     // videos of a real CRTC 1, 2026-11-18) : the rows after the IVM ON/OFF follow VMA', and the R.F.D.
                     // of the next frame passes ; "BEFORE RFD" (#0396 to #0398) : R12/R13 on every row (PROVISIONAL,
                     // RealCpc README P9).
                     const unsigned int parity_c9 = (vlc_ & 1) ^ c4_odd_r9_even;
                     if (!rfd_parity_)
                        parity_c9_ = (parity_c9 != 0);
                     vlc_ = (vlc_ & 0x1E) | parity_c9;
                     r8_parity_pending_ = ivm_after ? 1 : 2;
                  }
                  else if ((type_crtc_ == AMS40489 || type_crtc_ == AMS40226) && (previous_value & 0x01) == 0 && InterlaceOn())
                  {
                     parity_c9_ = (vlc_ & 1) != 0;
                  }
                  break;
               }
            case 9:
               {
                  r9_triggered_ = vlc_ == registers_list_[9];
                  break;
               }

            case 12:
            case 13:
               {
               // The VMA (CRTC 1) and VMA' (CRTC 2) load latches are transparent while their enable is active :
               // R12/R13 written then reach their output at once (20.3.2, 20.3.3). CRTC 0, 3, 4 load on the edge.
               const unsigned short offset = registers_list_[13] + ((registers_list_[12] & 0x3F) << 8);
               if (type_crtc_ == UM6845R && hcc_ == 0 && vma_reload_)
               {
                  // CRTC 1 : C0=0 of a line that starts from R12/R13
                  ma_ = offset;
               }
               else if (type_crtc_ == MC6845 && hcc_ == registers_list_[1] && registers_list_[1] != 0 && last_line_)
               {
                  // CRTC 2 : C0=R1 of the last line (with R1=0, the last line state falls during C0=0, 17.4.3)
                  bu_ = offset;
               }
               break;
               }
            }

#ifdef _LogCRC
            // LOG :
            char buf [256];
            _stprintf_s ( buf, 256, _T("OUT : R%i <- %i; HCC = %i, VCC = %i, VLC = %i, X = %i, Y = %i"),
               m_AdressRegister, m_Register[m_AdressRegister], m_HCC, m_VCC, m_VLC, vga_->monitor_->m_X, vga_->monitor_->m_Y);

            LOG (buf);
            LOGEOL;
#endif
         }
      }
   }

}

void CRTC::DefinirTypeCRTC(TypeCRTC type_crtc)
{
   type_crtc_ = type_crtc;
   hsync_restart_ = false;     // only cleared by the CRTC 1
   switch (type_crtc_)
   {
   case 0:
      TickFunction = &CRTC::ClockTick0;
      break;
   case 1:
      TickFunction = &CRTC::ClockTick1;
      break;
   case 2:
      TickFunction = &CRTC::ClockTick2;
      break;
   default:
      TickFunction = &CRTC::ClockTick34;
   }
   registers_mask_[3] = R3Mask(type_crtc_);
   registers_mask_[8] = R8Mask(type_crtc_);
}

// HSYNC pin. CRTC 0, 1, 2 : the internal HSYNC. CRTC 3, 4 : the ASIC tests C0==R2 like the others, but
// sends the HSYNC aligned with the display of the character, one microsecond later (14.7.2) : a stage
// clocked by the character. The interrupts of the GATE ARRAY come 1 us later (27 : R3l=14 -> 16 us
// after C0=R2 instead of 15 us).
void CRTC::ClockHSyncPin()
{
   const bool pin_before = signals_->h_sync_;
   bool pin = hsync_;
   bool rise = hsync_rise_;
   bool fall = hsync_fall_;
   const bool asic = (type_crtc_ == AMS40489 || type_crtc_ == AMS40226);
   if (asic)
   {
      pin = hsync_pin_stage_;
      hsync_pin_stage_ = hsync_;
      rise = !pin_before && pin;
      fall = pin_before && !pin;
   }
   signals_->h_sync_ = pin;
   if (rise) signals_->hsync_raise_ = true;
   if (fall) signals_->hsync_fall_ = true;
   hsync_rise_ = hsync_fall_ = false;
   // ASIC raster interrupt (GateArray::TickSignals) : the request is the rising edge of (HSYNC pin AND line
   // comparator C4/C9 == PRI). At C0=0 the comparator takes the new line : it gives an edge only if the pin is
   // still high on this character (HSYNC across the end of the line). A pin that falls on this same character
   // (R2 + R3 = R0 + 1 with the stage of the ASIC) is already low : no request. Roudoudou sprites.cpr (R2=49,
   // R3=14, photo of a real 6128 Plus) : the only interrupt of the PRI line is the one of the HSYNC rise.
   if (asic)
      signals_->h_sync_on_begining_of_line_ = (hcc_ == 0) && pin;
}

void CRTC::ClockCharacter()
{
   hsync_quarters_previous_ = hsync_quarters_;
   hsync_pin_restart_previous_ = hsync_restart_ && (hsync_quarters_ & 0x1) != 0;
   (this->*(TickFunction))();
   ClockHSyncPin();
   hsync_quarters_ = signals_->h_sync_ ? 0x0F : 0x00;
   ClockBusInterface();

   /////////////////////////
   // VSYNC
   signals_->v_sync_ = VSyncPin();
}

// Character clock edge, in Z80 clock cycles after the start of the microsecond of the GATE ARRAY (TickVideo). An I/O
// on the T-state t of the microsecond reaches the CRTC on the cycle t + 1 (pixel 4t, see HSyncPinEdge).
// - CRTC 0, 2, 3, 4 : 0. An I/O of the microsecond is taken by the next edge : the decisions of the line end are
//   registered on the previous edge (CRTC 0 : C0==R0, 13.7.2), or the bus is taken by the edge after the window (ASIC,
//   4.4.4).
// - CRTC 1 : 2. It compares C0 with R0 on the edge itself (CRTC_1.cpp), the falling edge of CLK, which ends the window
//   where CLK is high (pixels 0 to 4, 16.2.2) : its HSYNC pin moves 1 pixel later, on pixel 5 (HSyncPinEdge). The
//   register written by an I/O on the T-state 0 (OUTI, OUT (n),A : pixel 0) is there before that edge, the one of an
//   I/O on the T-state 1 (OUT (C),r8 : pixel 4) after it. So OUTI writing R0 on the microsecond where C0 restarts at 0
//   is compared with C0 = old R0 : C0 overflows to the new R0 (13.3 remark 3, 13.7.1.1, SHAKER #019D OUTI STORY).
// The GATE ARRAY takes the pins of the character on the edge (TickSignals).
unsigned int CRTC::Tick (/*unsigned int nbTicks*/)
{
   if (edge_pending_ == 0)
   {
      // End of the microsecond for the GATE ARRAY
      gate_array_->TickVideo();
      const unsigned int edge = CharacterEdgeCycle();
      if (edge != 0)
      {
         edge_pending_ = static_cast<unsigned char>(edge);
         return edge;
      }
   }
   if ((edge_pending_ & 0x80) != 0)
   {
      const unsigned int rest = 4 - (edge_pending_ & 0x7F);
      edge_pending_ = 0;
      return rest;
   }
   // The next character
   edge_cycle_ = edge_pending_;
   edge_pending_ = 0;
   ClockCharacter();
   gate_array_->TickSignals();

   // Cursor
   if ( vlc_ >= registers_list_[10] && vlc_ <= registers_list_[11]
      && ma_ == registers_list_[15] + ((registers_list_[14] & 0x3F) << 8))
   {
      // Set CURSOR
      if (cursor_line_) cursor_line_->Tick();
   }

   // R16 / R17 : only latched by a LPSTB rising edge (LightPenStrobe)


   /////////////////////////
   // CUDISP
   // TODO
   return 4 - edge_cycle_;
}
