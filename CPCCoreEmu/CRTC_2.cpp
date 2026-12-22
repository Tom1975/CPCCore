#include "stdafx.h"
#include "CRTC.h"
#include "VGA.h"

///////////////////////////////////////////////////////////////
//
// CRTC 2 (MC6845) - Compendium 11.2.5, 12.4, 13.4, 15.4.4, 15.5, 15.6, 16.4.3, 17.4.3, 18.2.2
//
// One call is one character clock edge. The frame end is driven by a "Dernière Ligne" (DL) state :
// - last_line_ (DL)         evaluated at the end of character 0 of a line start (C0 returned to 0 by the C0==R0
//                           reset ; C0 overflowing 255 -> 0 does not clock it, PROVISIONAL, RealCpc README P11) :
//                           C4==R4 with the current R4, but C9==R9
//                           sampled at the start of the character (c9_eq_r9_at_start_ : a R9 written on
//                           C0=0 is seen too late). Refused if the previous line was already a last line
//                           (DLP) or if the HSYNC output is active on C0=0. During the line it is also set by a rising
//                           edge of C4==R4 && C9==R9 (register write) if GDL is active, outside the HSYNC ;
//                           the comparator sees the new R9 of a write on C0=0 from the next character, which
//                           gives that edge there.
//                           Once true, it cannot be cancelled in the line.
// - dlp_ (DLP)              C4==R4 && C9==R9 during the last character of the HSYNC.
// - gdl_reenabled_          set on the last HSYNC character when C4!=R4 || C9!=R9 : GDL ("Gestion Dernière
//                           Ligne") is active except on the first line of a frame (C4=C9=0), unless re-enabled.
// - VMA'                    loaded on C0==R1 with R12/R13 if DL, else with VMA at the end of a displayed row
//                           (RowEnd2 : C9==R9, or C9.IVM==R9/2 in IVM, 19.4.3) ; a DL line followed by
//                           additional lines is not the last one of the frame (AdditionalLineNext2). VMA is loaded with
//                           VMA' at each line start, the first line of a frame included (17.4.3). R12/R13
//                           reach VMA' by an AND strobe then an OR strobe : with R1=0 on a frame start, DL
//                           falls between them and only the AND is done (17.4.3, AND bug).
// - vsync_ghost_            a VSYNC condition met during a character on which the HSYNC output is active (a
//                           condition reached on C0=0 is seen on the edge that ends the previous character, so a
//                           HSYNC spanning C0=0 hides it) starts a GHOST VSYNC : C3h counts the lines,
//                           no new VSYNC is accepted, but the pin stays low (15.4.4).
// - VSYNC flip-flop          set by the C4==R7 comparator output at any time of a character (16.4.3) : during the
//                           character that ends (R7 = C4 written on the last character of a row) or with the C4
//                           of the character that starts.
// - the border is not lifted on C0=0 while a HSYNC is active (15.5).
// - frame_end_no_extra_ (FE) the frame ended without additional line on the previous line end. During the next
//                           line, interlace && ParitéR6 decodes it as the additional line : IVM switched on
//                           during the first line of an odd frame gives a new line 0 (19.6.3 bug).
//
///////////////////////////////////////////////////////////////

void CRTC::ClockTick2 ()
{
   bool ff1_set = false;
   bool ff1_reset = false;


   bool ff4_set = false;
   bool ff4_reset = false;

   const unsigned char prev = hcc_;
   const bool hsync_in_previous_char = hsync_;
   // C4==R7 comparator output during the character that ends (see VSYNC below)
   const bool vsync_eq_in_previous_char = (vcc_ == registers_list_[7]);

   // VMA' : C0 == R1 met only after the start of the character, by a R1 written during it (R1 = C0) : only the OR
   // strobe of the load is done, at the end of the character (17.4.3 : VMA' is loaded by an AND then an OR).
   // PROVISIONAL (RealCpc/README.md, P5) : SHAKER R1 STORIES #009A (R1 = 63 written on C0 = 63 on each line, then
   // R1 = 64) shows identical character rows of an address far from the text : VMA' |= VMA reaches a fixed value.
   // A full load gives different rows, the AND alone repeats the title row. R1 moved away during C0 == R1 keeps
   // the load of the start of the character (17.4.3, p186)
   if (prev == registers_list_[1] && !r1_load_at_start_)
   {
      // Same source selection as the strobe of the start of the character (DL, or the last additional line)
      if ((last_line_ && !AdditionalLineNext2()) || LastAdditionalLine2())
         bu_ |= registers_list_[13] + ((registers_list_[12] & 0x3F) << 8);
      else if (RowEnd2())
         bu_ |= ma_;
   }

   // The character C0 = 0 that ends is a line start (C0 returned to 0 by the C0 == R0 reset) or C0 overflowing
   // 255 -> 0 in a line whose R0 was written below C0. DL is clocked by the line start only. PROVISIONAL (RealCpc
   // README P11) : R0ZTEST on a real CRTC 2, R0 = 0 written on C0 = 29 of the last line, R0 = 63 512 or 1024 us later :
   // the frame ends (1429, 2496 steps of 12 us) although DLP sampled this last line during its HSYNC ; a DL clocked
   // again on the overflow refuses it (3562, 832)
   const bool char0_is_line_start = c0_from_reset_;

   // Clock tick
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
   c0_from_reset_ = c0_reset;

   if (c0_reset && prev == 0 && char0_is_line_start)
   {
      // A line of one character (R0 = 0) : its C0==0 position is also its end. The "Derniere Ligne"
      // state is evaluated with the counters of this line, before those of the next one (13.4 : R0 = 0
      // does not disturb the counting of C9 and C4)
      last_line_ = (vcc_ == registers_list_[4]) && c9_eq_r9_at_start_ && !dlp_ && !hsync_on_line_start_;
   }

   if (c0_reset && prev != 0 && !last_line_ && !last_line_eq_ && !hsync_in_previous_char
      && (vcc_ == registers_list_[4]) && C9EqualsR9() && ((vcc_ != 0 || vlc_ != 0) || gdl_reenabled_))
   {
      // DL is set by the C4==R4 && C9==R9 comparator outside the HSYNC on every character (15.6, 12.4.1), C0 = R0
      // included : R4 or R9 written with its I/O on C0 = R0 makes it before the edge that ends the line. SHAKER A
      // R4 & R9 CHECK #00C3 (R4 = 38 -> 1 on C4 = 1, C9 = 7, C0 = 63 : "3F=00" on the photo, the frame ends)
      last_line_ = true;
   }

   if (c0_reset)
   {
      // Vertical sync width counter
      if (ff4_)    // CE
      {
         // C3h is a 4-bit counter : R3h=0 (or a fixed 16) ends the VSYNC after 16 lines
         scanline_vbl_ ++;
         scanline_vbl_ &= 0x0F;

         if (scanline_vbl_ == (vertical_sync_width_ & 0x0F))
         {
            scanline_vbl_ = 0;
            ff4_reset = true;
         }
      }

      const bool c9_eq_r9 = C9EqualsR9();
      // Additional interlace line when ParitéR6 is odd : one more line after the R5 lines (19.6.3)
      const bool interlace_pending = InterlaceOn() && parity_r6_;

      // FE : the line that ends follows a frame end that produced no additional line. The additional line
      // condition (interlace && ParitéR6) is decoded during it : met there (IVM switched on during the first
      // line of an odd frame), this line was the additional line and the frame restarts (19.6.3 bug)
      const bool decoded_as_additional = frame_end_no_extra_ && InterlaceOn() && parity_r6_;
      frame_end_no_extra_ = false;

      bool new_frame = false;
      if (decoded_as_additional)
      {
         new_frame = true;
      }
      else if (adjust_)
      {
         if (interlace_add_line_)
         {
            // The interlace line ends the frame whatever R5 (SHAKER C ADD LINE R8 #02CB : R5 = 0 written on it).
            // It is no longer one when the interlace is switched off during it : the additional management ends,
            // C9 and C4 count as usual and C4 == R4 can make a last line again (11.9)
            interlace_add_line_ = false;
            if (InterlaceOn())
               new_frame = true;
            else
               adjust_ = false;
         }
         else
         {
            // C5 counts the additional lines ; the C5 + 1 == R5 comparator ends them (11.2.5), so a R5 written
            // below C5 + 1 makes C5 overflow (11.3.1, SHAKER C ADD LINE R5 ON LAST LINE #02C9, "#0080 expected").
            // The interlace line follows the R5 lines (SHAKER #02CB : R5 3 -> 1 on the 2nd additional line with
            // R8 = 3, "#0084 expected" : the overflow, then the interlace line)
            vertical_adjust_counter_ = (vertical_adjust_counter_ + 1) & 0x1F;
            if (vertical_adjust_counter_ == registers_list_[5])
            {
               if (interlace_pending)
                  interlace_add_line_ = true;
               else
               {
                  new_frame = true;
                  frame_end_no_extra_ = true;
               }
            }
         }
      }
      else if (last_line_)
      {
         if (registers_list_[5] != 0 || interlace_pending)
         {
            // The additional lines are displayed before C4 and C9 return to 0 ; with R5 = 0 the interlace line
            // comes at once
            adjust_ = true;
            vertical_adjust_counter_ = 0;
            interlace_add_line_ = (registers_list_[5] == 0);
         }
         else
         {
            new_frame = true;
            frame_end_no_extra_ = true;
         }
      }

      // The vertical border is lifted by the start of a frame only (frame_started_, ClockDispEnHalvesCrtc02)
      if (new_frame) frame_started_ = true;
      if (!new_frame)
      {
         // C9 returns to 0 on R9 and increments C4, whatever R4 : only DL returns C4 to 0
         // C9.IVM counts all the time, whatever R8 : reset with C9, and by its own comparator with R9 without
         // bit 0 ("hors parite", 19.4.3, 19.8.3). With C9 beyond R9 (R9 written below C9), C9 overflows and
         // C9.IVM goes on turning from 0 to R9/2
         if (c9_eq_r9)
         {
            frame_started_ = false;
            vlc_ = 0;
            vcc_ = (vcc_ + 1) & 0x7F;
            c9_ivm_ = 0;
         }
         else
         {
            c9_ivm_ = C9IvmEqualsR9() ? 0 : ((c9_ivm_ + 1) & 0x1F);
            vlc_ = (vlc_ + 1) & 0x1F;
         }
      }
      else
      {
         vlc_ = 0;
         c9_ivm_ = 0;
         vcc_ = 0;
         adjust_ = false;
         interlace_add_line_ = false;

         // Next frame : ParitéFrame = ParitéR6 (19.5.4)
         even_field_ = !parity_r6_;
      }

      // With R1=0, VMA' is loaded (with the DL state of the line that ends) before VMA=VMA' (17.4.3).
      // VMA' takes R12/R13 by two strobes of the C0=R1 character, both gated by DL : an AND (clears the bits
      // at 0) then an OR (sets the bits at 1). On C0=0 the DL state changes between them : on the first line
      // of a frame only the AND is done, on the VMA' loaded with VMA on C0=0 of the last line (AND bug).
      // Without DL, VMA' takes "the VMA of the position C0=0" (17.4.3) : the VMA of the character 0, that is
      // VMA' itself, not the count of the previous line (SHAKER R1 STORIES #0098 : R1 = 0 at the start of the
      // lines C9 = R9 does not move the character rows on the photo, R1 = 40 written later on the line loads VMA')
      if (registers_list_[1] == 0 && last_line_)
      {
         bu_ &= registers_list_[13] + ((registers_list_[12] & 0x3F) << 8);
      }

      // VMA is loaded with VMA', on the first line of a frame too (17.4.3)
      ma_ = bu_;

      // C9==R9 seen at the start of the line, before any write on C0=0 (12.4.1)
      c9_eq_r9_at_start_ = C9EqualsR9();
   }

   // C4==R4 && C9==R9 comparator. During the character C0==0 its R9 input is still the R9 of the line start :
   // a R9 written on C0==0 changes its output on the next character only (12.4.1)
   const bool c9_eq_r9_seen = (prev == 0 && !c0_reset) ? c9_eq_r9_at_start_ : C9EqualsR9();
   const bool line_eq = (vcc_ == registers_list_[4]) && c9_eq_r9_seen;

   ///////////////////////////////
   // VSYNC (15.4.4, 16.3, 16.4.3) : evaluated on every C0. The C4==R7 comparator sets the VSYNC flip-flop as soon
   // as its output rises ("declenchee immediatement", 16.4.3), not on a clock edge : its output during the
   // character that ends (C4 of that character, R7 written during it : R7 = C4 written on the last character
   // of the row, SHAKER OUTI STORY #019D) and its output with the C4 of the character that starts (C4 = R7 reached
   // on C0 = 0) both count. A condition met during a character on which the HSYNC output was active starts a GHOST
   // VSYNC (chronogram p156 : R7 = C4 written on C0 = R2 - 1 gives a real VSYNC, on C0 = R2 to R2 + R3l - 1 a ghost
   // one, on C0 = R2 + R3l a real one again)
   const bool hsync_window = hsync_in_previous_char;
   if (vsync_eq_in_previous_char || vcc_ == registers_list_[7])
   {
      // During the character that ends, the protection of the running VSYNC (16.3) still holds : on the edge that ends
      // it, only the C4 of the character that starts counts. C4 = R7 = 2 reached during the VSYNC of C4 = 1, 16 lines :
      // no second VSYNC when C4 leaves 2 (SHAKER A #0090, "VSYNC LENGTH", photo #66)
      if ( v_no_sync_ && (!ff4_ || (ff4_reset && vcc_ == registers_list_[7])))
      {
         if (InterlaceOn() && even_field_)
            vsync_mid_pending_ = true;
         else
            ff4_set = true;
         vsync_ghost_ = hsync_window;

         v_no_sync_ = false;
      }
   }
   else
   {
      v_no_sync_ = true;
   }
   if (ClockMidVSync())
   {
      ff4_set = true;
   }

   bool hsync_started, hsync_ended;
   ClockHSync(hsync_started, hsync_ended);

   if (c0_reset)
   {
      // HSYNC output active during the character C0=0, started on it or before (15.6 : R2 = 50, R3l = 15 on
      // R0 = 63 cancels the last line as R2 = 0 does). It inhibits the "Derniere Ligne" evaluation of C0=0,
      // as it inhibits the border lift (15.5)
      hsync_on_line_start_ = hsync_;
   }

   ///////////////////////////////
   // Last line state
   const bool first_line = (vcc_ == 0 && vlc_ == 0);
   // Evaluated on the C0==0 position, at the end of the character (a line of one character, R0 = 0,
   // is evaluated before the next line starts, see above)
   if (prev == 0 && !c0_reset && char0_is_line_start)
   {
      last_line_ = line_eq && !dlp_ && !hsync_on_line_start_;
   }
   else if (!c0_reset && !last_line_ && line_eq && !last_line_eq_ && !hsync_in_previous_char && (!first_line || gdl_reenabled_))
   {
      // R4 / R9 written outside the HSYNC (15.6) : the comparator output and the HSYNC output of the same character,
      // the one of the write. SHAKER C LAST LINE COND #02BF, R2 = 46, R3l = 14 : refused on C0 = 46 to 59 exactly
      last_line_ = true;
   }
   // Comparator output during the character that ends on this edge
   const bool line_eq_in_previous_char = last_line_eq_;
   last_line_eq_ = line_eq;

   if (hsync_ended)
   {
      // DLP is clocked by the edge that ends the last HSYNC character : it samples the comparator output of
      // that character, before the counters move (a HSYNC ending on C0=R0 samples the line that ends, 15.6)
      if (line_eq_in_previous_char)
      {
         dlp_ = true;
      }
      else
      {
         dlp_ = false;
         gdl_reenabled_ = true;
      }
   }
   if (c0_reset)
   {
      gdl_reenabled_ = false;
   }

   // VMA' (17.4.3) ; in IVM, C9.IVM == R9 without bit 0 replaces C9 == R9 (RowEnd2).
   // VMA' takes R12/R13 on the last line of the frame. In the additional management that line is the last
   // additional one : the C5 + 1 == R5 comparator (the interlace line counted as one more R5 line), which
   // ends the frame at the line end (11.3.1), selects R12/R13 too, over a C9 == R9 met on the same line.
   // Without it, a C9 == R9 met during the additional lines (R9 written there, 11.2.3) leaves VMA' on VMA
   // and the next frame does not start on the offset : SHAKER R5 STORIES #01F6 (R9 7 -> 3 on the additional
   // line 1, R12 written after C0 = R1 of the line C4 = R4), VERTICAL SCROLL #00CB (R5 = R9 + 1 : same photo
   // as the CRTC 1, which takes R12/R13 on the frame start)
   const bool adjust_last_line = LastAdditionalLine2();
   r1_load_at_start_ = (hcc_ == registers_list_[1]);
   if (hcc_ == registers_list_[1] && !c0_reset)
   {
      if ((last_line_ && !AdditionalLineNext2()) || adjust_last_line)
         bu_ = registers_list_[13] + ((registers_list_[12] & 0x3F) << 8);
      else if (RowEnd2())
         bu_ = ma_;
   }

   ClockParityR6();

   // PROVISIONAL (RealCpc/README.md, P3). Horizontal border of the CRTC 2 and HSYNC :
   // - the C0=0 comparator sets a "line start" latch ; the latch sets the display flip flop (lifts the border)
   //   only while the HSYNC is not active : a line start met during a HSYNC lifts the border on the character
   //   where the HSYNC ends ;
   // - C0=R1, sampled at the end of the character with the R1 written during it (17.3, 17.5.1), resets the flip flop
   //   (border) and the latch ; during that character the live comparator gates the output (R1BorderNow). A line
   //   start on the same edge (R1 = R0) wins : the next line is displayed (17.6.1).
   // 15.5 says "during the HSYNC the C0=0 test is not done". The photos of SHAKER D3 and D4 on CRTC 2 (a second
   // HSYNC from C0=#3B..#3E that ends on C0=1, #0316 #0321 #032C #0337 #037F #0380) keep the text on these
   // lines : the test is done, its effect waits for the end of the HSYNC. SHAKER A3 (RVMB, R0=3, R1=3, a HSYNC
   // of 14 characters) keeps its border margin : the HSYNC ends there on C0=R1.
   // The screens of 15.6 that stay border (a HSYNC on C0=0 on every line) come from the vertical border : the
   // last line is cancelled, C4 overflows and the frame never starts again (frame_started_).
   if (prev == registers_list_[1])
   {
      ff1_reset = true;
      line_start_pending_ = false;
   }
   if (hcc_ == 0)
   {
      line_start_pending_ = true;
   }
   if (line_start_pending_ && !hsync_)
   {
       ff1_set = true;
       line_start_pending_ = false;
   }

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
      vsync_ghost_ = false;
   }
   else if ( !ff4_reset && ff4_set)
   {
      ff4_ = true;
   }
}

// CRTC 2 : comparator of C9.IVM with R9 without its bit 0 ("hors parite", 19.4.3) : C9.VMA = 2 x C9.IVM | parity
// against R9 with both bits 0 left out
bool CRTC::C9IvmEqualsR9() const
{
   return c9_ivm_ == (registers_list_[9] >> 1);
}

// CRTC 2 : last line of a displayed row, whose C0 == R1 loads VMA' with VMA. R8 selects the comparator : C9 == R9,
// or in IVM C9.IVM == R9 without bit 0, and it alone (19.4.3 : "uniquement lorsque C9.IVM=R9 (hors parite)").
// With R9 odd it matches twice per C4, the second time with C9 == R9. With R9 even, C9 reaches R9 one line before
// the second match : VMA' moves once per C4, in the middle of it (SHAKER B1, R9 = 6, #0100 to #0125)
bool CRTC::RowEnd2() const
{
   return InterlaceVideo() ? C9IvmEqualsR9() : (vlc_ == registers_list_[9]);
}

// CRTC 2 : the line in progress is the last additional line of the frame : the interlace line, or the last R5 line
// (C5 + 1 == R5) when no interlace line follows it
bool CRTC::LastAdditionalLine2() const
{
   if (!adjust_) return false;
   if (interlace_add_line_) return true;
   return ((vertical_adjust_counter_ + 1) & 0x1F) == registers_list_[5] && !(InterlaceOn() && parity_r6_);
}

// CRTC 2 : the line C4 == R4, C9 == R9 is followed by additional lines (R5, or the interlace line) : it loads VMA' with
// VMA as the end of any row, and the last line of the frame, the one whose C0 == R1 loads VMA' with R12/R13 (17.4.3),
// is the last additional one. The additional lines go on with the character row that follows, not with the offset :
// SHAKER C8 #02C0 to #02C2 (interlace line), A R6 STORIES #00AD, #00AE and B R5 STORIES #01FA to #0215 (R5 = 16, 24)
bool CRTC::AdditionalLineNext2() const
{
   return !adjust_ && (registers_list_[5] != 0 || (InterlaceOn() && parity_r6_));
}
