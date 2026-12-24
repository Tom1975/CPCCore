#include "stdafx.h"
#include "CRTC.h"
#include "VGA.h"

///////////////////////////////////////////////////////////////
//
// CRTC 0 (HD6845S / UM6845) - Compendium 10.3.1, 11.2.2, 11.3.1, 12.2, 13.2, 13.7.2, 16.3, 16.4.1
//
// One call is one character clock edge : it ends the character C0 = prev and starts the next one.
// Register writes done since the previous call landed during the character prev.
//
// This CRTC does not evaluate its vertical counters continuously : comparators are sampled by
// latches at fixed positions of C0, and the latches drive the counters on the next line end.
// - line_end_         registered C0==R0, sampled at the start of a character. It drives C4 and the frame
//                     logic on the next edge, while C0 itself is reset by the live C0==R0 comparator :
//                     R0 written during the last character resets C0 with its new value, but the line end
//                     has already been registered (13.7.2).
// - c4_increment_     registered C9==R9, sampled at the start of each character while C9 is handled : the
//                     value seen at the start of the last character increments C4. C9 itself is compared
//                     with R9 on the C0 reset : R9 written on C0==R0 increments both C4 and C9 (10.3.1).
//                     At the line end the latch is ORed with the comparator of the character that ends :
//                     R9 written with the value of C9 during the last character (C9 != R9 before) still
//                     increments C4 (SHAKER E, C4/C9 COUNTER LOGIC, #0405), R9 moved away from C9 during
//                     it does not prevent the increment (10.3.1). Set, not cleared, as adjust_end_.
// - c9_managed_       C9 handling, enabled when C0 reaches 1, disabled when C0 restarts at 0. With R0=0
//                     C0 never reaches 1 : C9, C3h and the C4 increment latch freeze (13.2.4, 13.2.6).
// - c9_match_delayed_ Interlace Video Mode : C9==R9 (bit 0 = ParitéC9) of the line before, clocked and reset with C9.
//                     With R9 odd it replaces the comparator on even lines : one line more (19.5.2, C9EqualsR9).
// - last_line_        C4==R4 && C9==R9, sampled at the end of characters 0 and 1 only (12.2).
// - adjust_           additional management, armed as soon as last_line_ is sampled true. At the end of
//                     character 2 it is cancelled if it is the last line and no line is to be added
//                     (R5=0), confirmed otherwise (13.2.1). With R0<2 it is never cancelled (13.2.5).
//                     R4 or R9 written on C0 = 1 of a last line : armed by the C0 = 0 sample, confirmed
//                     on C0 = 2, the line becomes the first additional line (C4 kept, C9 counts on :
//                     10.3.1.2, 12.2, table p80 R9 0 -> n), as R4 or R9 written after C0 = 2 on a last
//                     line with R5 > 0 (11.2.2, examples 2 and 3). The note (***) of table p79 case 8
//                     (C9 = 0, C4 + 1) disagrees with these : not followed.
// - adjust_confirmed_ C9 no longer returns to 0 on R9 (11.2.2). Once C4 differs from R4, C9 is compared
//                     with R5 instead of R9 and C4 is kept. With C4 == R4, a line end without C9 == R9 still
//                     ends the frame when the next C9 is R5 (real CRTC 0, cpc-crtc-lab job 8).
//                     Line end with C4 == R4 while confirmed : C9 == R9 increments C4, C4 then differs from
//                     R4 and the C9 computed for the next line (0) is compared with R5 in the same line end
//                     (cascade of 11.2.2). With R5 = 0 the frame ends there (SHAKER E #03FA, #0407 line 04).
// - adjust_end_       next C9 == R5 : the latch follows the comparator at the end of characters 0 to 2 ;
//                     later on the line the comparator can still set it, not clear it. R5 written after
//                     C0 = 2 on the line where C9 + 1 == R5 does not prevent the frame end (11.3.1), and
//                     R5 = 0 written anywhere on a last line whose additional management is confirmed ends
//                     the frame on that line : the next C9 (0) is R5 (SHAKER E, R5 STORIES 2, #03FA :
//                     C0 = 0 to 3 and #3D to #3F = R0). PROVISIONAL : the set-only part is deduced from
//                     these two cases (RealCpc/README.md, P4).
// - r5_mode_reg_      C4 != R4 during an additional management, registered at the start of each character
//                     as c4_increment_ : R4 written during the last character of a last line (C0 = R0) does
//                     not switch C9 to the R5 comparison for this line end, C4 is incremented and C9 returns
//                     to 0 (SHAKER E, R5 STORIES 2 PG 2, #03FB : R4 = 50 written on C0 = #3F, C4 = #27 one
//                     line later, C4 = 0 after the 20 lines of R5 ; written on #3D or #3E, C9 counts on to R5).
// - adjust_end_pending_ end of an adjustment never confirmed, decided when C0 restarts at 0 at the end of its last
//                     line (C4 == R4, C9 == R9) : the C9 loaded for the next line (0) equals R5. The frame ends on
//                     the next line end, also when C0 reaches 2 on that line and confirms the adjustment (13.2.5,
//                     SHAKER B RVNI LTD). Not set while C9 is frozen (R0 = 0, 13.2.6) nor without the C0 reset
//                     (R0 enlarged on C0 = 1, 13.7.2.2) : C9 is not loaded.
// - frame_load_pending_ the frame ended without the C0 reset (R0 enlarged on C0 = R0 of its last line) : C4 returns to 0
//                     at once, C9 and VMA go on until the next C0 reset, which loads them (HD6845S netlist, UnitTests/tools/
//                     hd6845_sim ; same split of C4 and C0/C9 as 13.7.2, not checked on a real CPC).
// - vsync_allowed_    set at the end of character 2, cleared on the C0 reset : C4==R7 starts a VSYNC only
//                     if C0 reached 2 since (13.2.2, 16.4.1).
// - v_no_sync_        a VSYNC is possible : cleared when C4==R7 is taken, with or without a VSYNC (blocked, 16.4.1.1).
//                     Set again by C4!=R7 sampled at each line start only : a blocked VSYNC stays blocked if R7 is
//                     changed then set back to C4 within the line (SHAKER A LOST & DEAD VSYNC #0091 : R7 = 16 on
//                     C0 = 17, R7 = C4 on C0 = 25, no VSYNC), and R7 changed over a line start allows a new VSYNC on
//                     the same C4 (SHAKER D VSYNC GATE ARRAY PG 3 #02F2, VSYNC PROTECTION #02EA).
// - frame_started_    first line of a frame : loaded with the frame end on each C0 reset. It lifts the R6 border
//                     (ClockDispEnHalvesCrtc02, 18.3.2, SHAKER B #021B).
//
///////////////////////////////////////////////////////////////

void CRTC::ClockTick0 ()
{
   ClockDispTmg();

   bool ff1_set = false;
   bool ff1_reset = false;

   bool ff4_set = false;
   bool ff4_reset = false;

   const unsigned char prev = hcc_;
   const unsigned char prev_c4 = vcc_;

   // Comparators on the character that ends
   const bool c9_eq_r9 = C9EqualsR9();
   const bool c9_match = InterlaceVideo() && C9MatchesR9Crtc0();

   // C0 == R1 on the character that ends, with the R1 written during it : the register is latched in the bus
   // window at the start of the character, the comparator is sampled by this edge (17.3, 17.5.1 : OUT R1,0
   // taken on C0 = 0 still borders the line ; R1.JIT, 17.4.2 : R1 moved away from C0 during C0 == R1 misses it).
   // It resets DISPTMG and loads VMA' with VMA on the last line of a character, before VMA is reloaded on a
   // line end (R1 = R0)
   const bool r1_end = (prev == registers_list_[1]);
   if (r1_end && c9_eq_r9)
   {
      bu_ = ma_;
   }
   // Additional management, once C4 differs from R4 : C9 is compared with R5 (11.2.2)
   // On the character that ends the line it is the value registered at its start : R4 written during the
   // last character comes too late for this line end (r5_mode_reg_)
   const bool r5_mode = (line_end_ || hcc_ == registers_list_[0]) ? r5_mode_reg_ : (adjust_ && (vcc_ != registers_list_[4]));

   // End of the additional management, as the comparator gives it on the character that ends (R5 written
   // during it) : the next C9 is R5
   bool end_live;
   {
      unsigned char next_c9 = (c9_eq_r9 && !(r5_mode && adjust_confirmed_)) ? 0 : ((vlc_ + 1) & 0x1F);
      if (adjust_ && !adjust_confirmed_ && vcc_ != registers_list_[4])
         next_c9 = vlc_;
      end_live = (next_c9 == ((registers_list_[5] + ((InterlaceOn() && parity_r6_) ? 1 : 0)) & 0x1F));
   }
   const bool adjust_end = adjust_end_ || (prev > 2 && end_live);

   ///////////////////////////////
   // Line end : C4 and frame
   // Returning C4 and C9 to 0 is part of the C9 handling : with R0=0 it is frozen (13.2.3)
   bool new_frame = false;
   // C4 increment : the registered C9 == R9, which the comparator of the character that ends can still set
   // (R9 written with C9 during the last character, SHAKER E #0405), not clear (10.3.1)
   const bool c4_increment = c4_increment_ || (c9_managed_ && c9_eq_r9);
   // C4 is already at 0 : the C0 reset only loads C9 and VMA
   const bool frame_load = frame_load_pending_ && hcc_ == registers_list_[0];
   if (frame_load)
   {
      c4_increment_ = false;
   }
   else if (line_end_)
   {
      // End of an unconfirmed adjustment decided on the line end before (adjust_end_pending_) : taken now, even if
      // C0 reached 2 on this line and confirmed the adjustment (SHAKER B RVNI LTD #01CB)
      const bool pending_end = adjust_end_pending_ && c9_managed_;
      // The last line of an adjustment not confirmed (R0 < 2, 13.2.5) ends with C9 == R9 : the C9 computed for the next
      // line (0) is compared with R5 when C0 restarts at 0 and loads it, and the adjustment stops one line later.
      // Only while C9 is handled : with R0 = 0 C9 is frozen, nothing is computed and R5 must be C9 + 1 once R0 > 1
      // again (13.2.6). Nor without the C0 reset : R0 enlarged on C0 = 1 of the last line, C9 is not loaded and the
      // adjustment goes on (13.7.2.2)
      adjust_end_pending_ = c9_managed_ && adjust_ && !adjust_confirmed_ && vcc_ == registers_list_[4] && c4_increment
                            && hcc_ == registers_list_[0]
                            && ((registers_list_[5] + ((InterlaceOn() && parity_r6_) ? 1 : 0)) & 0x1F) == 0;
      if (pending_end)
      {
         new_frame = true;
      }
      else if (last_line_ && !adjust_)
      {
         new_frame = c9_managed_;
      }
      else if (r5_mode)
      {
         // C4 is kept : the adjustment ends when the next C9 reaches R5
         new_frame = c9_managed_ && adjust_end;
      }
      else if (c4_increment)
      {
         if (adjust_confirmed_ && adjust_end && !(InterlaceOn() && parity_r6_))
         {
            // Additional management confirmed with C4 == R4 : C9 == R9 increments C4, C4 then differs from R4
            // and the C9 computed for the next line (0) is compared with R5 in the same line end (the cascade
            // of 11.2.2, "R9 written exactly on C0 == R0"). With R5 = 0 the adjustment ends before its first
            // line : R5 = 0 written on a last line (SHAKER E #03FA), or R9 moved away from C9 on C0 = 1 of a
            // last line then set back to C9 (SHAKER E #0407, line 04)
            new_frame = c9_managed_;
         }
         else
         {
            vcc_ = (vcc_ + 1) & 0x7F;
         }
      }
      else if (adjust_confirmed_ && adjust_end)
      {
         // Additional management confirmed with C4 == R4 and C9 != R9 : the next C9 is still compared with R5.
         // Measured on a real CRTC 0 (cpc-crtc-lab, job 8) : R9 = 0 written on C0 = 1 of the last line (R5 = 0), then
         // R9 = 7 again : the frame ends when C9 wraps after 31 (24 lines, not 32) ; R4 = C4 written during an
         // adjustment of R5 = 16 lines once C9 > R9 : the frame still ends on C9 == R5 (16 lines, not 56)
         new_frame = c9_managed_;
      }
      c4_increment_ = false;
   }

   ///////////////////////////////
   // C0
   const bool c0_reset = (hcc_ == registers_list_[0]);
   if (c0_reset)
   {
      hcc_ = 0;
   }
   else
   {
      hcc_++;
      ma_++;
   }

   if (c0_reset)
   {
      if (c9_managed_)
      {
         // C3h counts the VSYNC lines on the C0 reset (14.2)
         if (ff4_)
         {
            if (c3h_load_)
            {
               // VSYNC started during the previous line : C3h starts here (16.4.1.1)
               scanline_vbl_ = 0;
               c3h_load_ = false;
            }
            else
            {
               // C3h is a 4-bit counter : R3h=0 ends the VSYNC after 16 lines
               scanline_vbl_ = (scanline_vbl_ + 1) & 0x0F;
               if (scanline_vbl_ == (vertical_sync_width_ & 0x0F))
               {
                  scanline_vbl_ = 0;
                  ff4_reset = true;
               }
            }
         }

         // Match of the line that ends, for the extra even line of an odd R9 in Interlace Video Mode : reset with C9
         c9_match_delayed_ = c9_match && !c9_eq_r9;

         // C9 : returns to 0 on R9, except in a confirmed additional management compared with R5
         if (c9_eq_r9 && !(r5_mode && adjust_confirmed_))
            vlc_ = 0;
         else
            vlc_ = (vlc_ + 1) & 0x1F;
      }

      // VMA is reloaded from VMA'
      ma_ = bu_;

      // The IVM state of the address is taken when C0 restarts at 0 (19.8.1)
      ivm_latched_ = InterlaceVideo();

      // IVM VSYNC delayed by one line (19.5.2)
      if (vsync_line_delay_)
      {
         vsync_line_delay_ = false;
         ff4_set = true;
      }
   }

   if (new_frame)
   {
      vcc_ = 0;
      adjust_ = false;
      adjust_confirmed_ = false;

      // Next frame : ParitéFrame = ParitéR6 (19.5.2)
      even_field_ = !parity_r6_;
      frame_load_pending_ = !c0_reset;
   }
   if (frame_load || (new_frame && c0_reset))
   {
      frame_load_pending_ = false;
      vlc_ = 0;
      ma_ = registers_list_[13] + ((registers_list_[12] & 0x3F) << 8);
      bu_ = ma_;
      frame_started_ = true;
   }
   else if (c0_reset)
   {
      frame_started_ = false;
   }

   ///////////////////////////////
   // Latches, sampled on the new counter values
   const bool c9_eq_r9_now = C9EqualsR9();

   if (prev == 0 || prev == 1)
   {
      last_line_ = (vcc_ == registers_list_[4]) && c9_eq_r9_now;
      if (last_line_)
      {
         adjust_ = true;
      }
   }

   // Additional interlace line at the end of the frame : interlace on and ParitéR6 odd (19.6.1)
   const bool interlace_line = InterlaceOn() && parity_r6_;

   if (prev == 2)
   {
      if (adjust_)
      {
         if (last_line_ && registers_list_[5] == 0 && !interlace_line)
            adjust_ = false;
         else
            adjust_confirmed_ = true;
      }
      vsync_allowed_ = true;
   }

   {
      const bool r5_mode_now = adjust_ && (vcc_ != registers_list_[4]);
      unsigned char next_c9 = (c9_eq_r9_now && !(r5_mode_now && adjust_confirmed_)) ? 0 : ((vlc_ + 1) & 0x1F);
      // Additional line of an adjustment never confirmed (R0<2) : it is compared with R5 with its own C9, so
      // with R5=0 it lasts one line and C4, C9 return to 0 whatever R9 (13.2.5, 13.2.7)
      if (adjust_ && !adjust_confirmed_ && vcc_ != registers_list_[4])
         next_c9 = vlc_;
      const bool end = (next_c9 == ((registers_list_[5] + (interlace_line ? 1 : 0)) & 0x1F));
      // The latch follows the comparator on characters 0 to 2, later it can only be set
      if (prev <= 2)
         adjust_end_ = end;
      else if (end)
         adjust_end_ = true;
   }

   if (c9_managed_)
   {
      c4_increment_ = c9_eq_r9_now;
   }
   r5_mode_reg_ = adjust_ && (vcc_ != registers_list_[4]);

   if (c0_reset)
   {
      c9_managed_ = false;
   }
   if (hcc_ == 1)
   {
      c9_managed_ = true;
   }

   line_end_ = (hcc_ == registers_list_[0]);

   ClockParityR6();

   ///////////////////////////////
   // VSYNC (16.3, 16.4.1)
   if (vcc_ == registers_list_[7])
   {
      // R7 is ignored during a VSYNC ; a new one needs the C4==R7 equality to change
      if (v_no_sync_ && (!ff4_ || ff4_reset))
      {
         if (vsync_allowed_)
         {
            // IVM, odd number of lines per character (R9 odd) : on an odd C4 of an odd frame the VSYNC is
            // delayed by one line to balance the two frames (19.5.2)
            if (InterlaceVideo() && (registers_list_[9] & 1) && (vcc_ & 1) && !even_field_ && c0_reset)
            {
               vsync_line_delay_ = true;
            }
            else if (InterlaceOn() && even_field_)
            {
               vsync_mid_pending_ = true;
            }
            else
            {
               ff4_set = true;
               if (!c0_reset)
               {
                  c3h_load_ = true;
               }
            }
         }
         // Without the C0=2 authorisation, the VSYNC is blocked as if it had happened (13.2.2)
         v_no_sync_ = false;
      }
   }
   else if (c0_reset || vcc_ != prev_c4)
   {
      // C4 != R7 sampled at the line start (C4 can also change without the C0 reset, 13.7.2)
      v_no_sync_ = true;
   }
   if (c0_reset)
   {
      vsync_allowed_ = false;
   }
   if (ClockMidVSync())
   {
      ff4_set = true;
      c3h_load_ = !c0_reset;
   }


   // DISPTMG is set by the C0 reset, not by C0 overflowing to 0 (17.1), and reset by C0 == R1 sampled at the
   // end of the character. The live comparator gates its output during the character itself (R1BorderNow) :
   // R1 = R0 borders the last character and displays the next line (17.6.1), R1 = 0 borders the whole line
   if (c0_reset)
   {
       ff1_set = true;
   }
   else if (r1_end)
   {
      ff1_reset = true;
   }

   bool hsync_started, hsync_ended;
   ClockHSync(hsync_started, hsync_ended);

   // Flip flop computation
   if (ff1_set)
   {
      ff1_ = true;
   }
   else if (ff1_reset)
   {
      ff1_ = false;
   }

   ClockDispEnHalvesCrtc02();

   if ( ff4_reset && !ff4_set)
   {
      ff4_ = false;
   }
   else if ( !ff4_reset && ff4_set)
   {
      ff4_ = true;
   }
}
