#pragma once
#include "Sig.h"
#include "PPI.h"
#include "ILog.h"
#include "IComponent.h"
#include "IPlayback.h"
#include "ClockLine.h"

class GateArray;

class CRTC : public IComponent
{
   friend class MachineState;

friend class EmulatorEngine;
public:

   CRTC(void);
   virtual ~CRTC(void);


   typedef enum {
      HD6845S  = 0,
      UM6845   = 0,
      UM6845R  = 1,
      MC6845   = 2,
      AMS40489 = 3,
      AMS40226    = 4,
      MAX_CRTC
   } TypeCRTC;

   void SetPlayback (IPlayback* playback) { play_back_ = playback;}
   void DefinirTypeCRTC(TypeCRTC type_crtc);
   void Reset ();
   void SetLog ( ILog* log ) {log_ = log;};
   void SetSig ( CSig* sig ) {signals_ = sig;signals_->h_sync_ = false;signals_->v_sync_ = false;};
   void SetGateArray ( GateArray* vga ) {gate_array_ = vga;};
   void SetPPI ( PPI8255* ppi) {ppi_ = ppi;};
   // I/O write from the Z80 : t_state is the quarter of microsecond (0..3) of the Gate Array
   // microsecond where the I/O cycle asserts IORQ (T2 of the I/O cycle, 4.4.4)
   void Out (unsigned short address, unsigned char data, unsigned int t_state = 0);
   unsigned int Tick ( );
   // One CRTC clock : character logic, bus interface, VSYNC pin (everything but the Gate Array)
   void ClockCharacter();
   void SetCursorLine(IClockable * cursor_line) {cursor_line_ = cursor_line;};


   unsigned char In ( unsigned short address );



   TypeCRTC type_crtc_;


   unsigned short ma_;
   unsigned char vlc_;          // Raster counter

   // Attributes
   unsigned char registers_list_[32];       // From R0 to R17
   unsigned char registers_mask_[32];   // Mask for bit that are usefull
   unsigned char adddress_register_;
   unsigned char status_register_;

   // Signaux;
   CSig* signals_;
   GateArray* gate_array_;
   PPI8255* ppi_;

   // Status (CRTC3)
   unsigned char status1_;
   unsigned char status2_;

   // Internal Counters
   unsigned char hcc_;          // Horizontal character counter
   unsigned char horinzontal_pulse_;       // Horizontal sync width counter
   unsigned char vcc_;          // Line counter
   unsigned char scanline_vbl_;  // Vertical sync width counter
   bool r4_reached_;
   // CRTC 0 vertical logic : latches sampling comparators at fixed C0 positions (see CRTC_0.cpp)
   bool c9_managed_;            // C9 handling : enabled when C0 reaches 1, disabled when C0 restarts at 0
   bool line_end_;              // registered C0==R0, sampled at the start of a character
   bool c4_increment_;          // registered C9==R9 : C4 is incremented at the line end
   bool last_line_;             // C4==R4 && C9==R9, sampled at the end of characters 0 and 1
   bool adjust_;                // additional management armed
   bool adjust_confirmed_;      // additional management confirmed at the end of character 2 : C9 compared to R5
   bool adjust_end_;            // next C9 == R5 : follows the comparator on characters 0 to 2, set only later
   bool r5_mode_reg_;           // adjust_ && C4 != R4, registered at the start of the character
   bool adjust_end_pending_;    // CRTC 0 : end of an unconfirmed adjustment decided on the last line, taken on the next line end
   bool frame_load_pending_;    // CRTC 0 : C4 returned to 0 without the C0 reset (R0 enlarged on C0 = R0), C9 and VMA are loaded on the next one
   bool vsync_allowed_;         // C4==R7 may start a VSYNC : set at the end of character 2, cleared at C0 reset
   bool c3h_load_;              // VSYNC started during a line : C3h is cleared at the next C0 reset
   // CRTC 1 (see CRTC_1.cpp)
   bool vma_reload_;            // VMA is loaded from R12/R13 at the line start instead of VMA'
   bool vma_reload_clear_;      // C0==R1 && C9==R9 seen : the reload state is cleared at the line end
   bool rfd_;                   // R5 0 -> !0 written on C0==R0 (R.F.D.)
   bool hsync_prev_;            // CRTC 1 : internal HSYNC at the end of the previous character (C3h clock edge)
   bool hsync_restart_;         // CRTC 1 : HSYNC end strobe of this character without a fall of hsync_ (restart on C0 = R2 + R3l, 15.3.4 ; R3l = 0)
   bool vsync_end_pending_;     // CRTC 1 : C3h reached R3h, the VSYNC ends on the next line start (unused since P8)
   bool last_line_sampled_;     // CRTC 1 : last_line_ already sampled on C0==R0 of this line (13.7.1.2)
   bool status_border_r6_;      // status bit 5 : BORDER R6 state, updated at the line end
   // CRTC 2 (see CRTC_2.cpp)
   bool c9_eq_r9_at_start_;     // C9==R9 sampled at the line start, before the writes on C0=0
   bool hsync_on_line_start_;   // HSYNC output active on C0=0
   bool c0_from_reset_;         // CRTC 2 : C0 = 0 reached by the line reset (C0 == R0), not by the overflow of C0
   // CRTC 2 : C0=0 met during a HSYNC, waiting for its end to lift the border ; C4 returned to 0 by a frame
   // start, not by an overflow
   bool line_start_pending_;
   bool r1_load_at_start_;      // CRTC 2 : VMA' strobe of the start of the character done (C0 == R1 then)
   unsigned char c3h_status_;   // CRTC 3/4 : C3h, the VSYNC line counter (1 on the first VSYNC line, runs up to 0), compared with R3h (16.3, 21.3.4.1)
   bool frame_started_;
   bool last_line_eq_;          // previous C4==R4 && C9==R9, for the rising edge on a register write
   bool dlp_;                   // "Dernière Ligne Précédente"
   bool gdl_reenabled_;         // "Gestion Dernière Ligne" re-enabled on the last HSYNC character
   bool vsync_ghost_;           // GHOST VSYNC : counted, but the pin is not raised
   unsigned char r8_parity_pending_;  // CRTC 1 : 4th microsecond of an OUT R8 that switched the IVM (1 : on, 2 : off)
   bool frame_end_no_extra_;    // the previous line end ended the frame without additional interlace line
   // CRTC 3/4
   unsigned char frame_counter_; // frames counter : STATUS 2 bit 3 toggles every 16 frames (21.3.4.2)
   // Interlace (19.5 to 19.7) : even_field_ is ParitéFrame (true = even frame)
   bool parity_r6_;             // CRTC 0/2 ParitéR6 (true = odd) : loaded with !ParitéFrame when C4 reaches R6
   bool r6_eq_prev_;            // previous C4==R6 : CRTC 0/2 rising edge loading ParitéR6, CRTC 1 rising edge of BORDER R6
   bool vsync_mid_pending_;     // MID-VSYNC : the VSYNC starts when C0 reaches R0/2
   bool interlace_line_;        // CRTC 3/4 : additional interlace line in progress (C9 forced to 0)
   bool parity_c9_;             // CRTC 1/3/4 ParitéC9 (true = odd) : bit 0 of C9 in Interlace Video Mode
   bool rfd_parity_;            // CRTC 1 : R.F.D. armed the parity in the C9==R9 test on C0==R1 until the frame end
   bool c9_match_delayed_;      // CRTC 0 : C9 == R9 (parity as bit 0) of the line before, for the extra even line of an odd R9
   bool ivm_latched_;           // CRTC 0 : Interlace Video Mode state taken when C0 restarts at 0 (19.8.1)
   bool vsync_line_delay_;      // CRTC 0/3/4 : IVM VSYNC delayed to the next line start (19.5.2, 19.5.5)
   unsigned char c9_ivm_;       // CRTC 2 : C9.IVM counter, used for the address in IVM (19.8.3)
   // Bus interface (4.4.4) : I/O seen too late in the current window, taken by the next one
   bool io_pending_;
   unsigned short io_pending_address_;
   unsigned char io_pending_data_;
   // Character clock edge in the microsecond, in Z80 clock cycles after the start of the microsecond of the
   // GATE ARRAY (see CharacterEdgeCycle) : edge_pending_ is the edge still to come in this microsecond (0 : none ;
   // bit 7 : abandoned by a power on), edge_cycle_ the cycle of the last edge
   unsigned char edge_pending_;
   unsigned char edge_cycle_;
   unsigned int CharacterEdgeCycle() const { return (type_crtc_ == UM6845R) ? 2 : 0; }
   // Power on : the microsecond in progress has no character edge, the CRTC starts again with the next one
   void AbandonCharacterEdge() { if (edge_pending_ != 0) edge_pending_ |= 0x80; }
   // HSYNC pin level on each quarter of microsecond (bit q = T-state q) of the current / previous
   // character : an I/O can move an edge inside the character (R2.JIT, R3.JIT - 14.5.4, 14.7.1)
   unsigned char hsync_quarters_;
   unsigned char hsync_quarters_previous_;
   // CRTC 0 : the HSYNC ended on this character with C0==R2 (the end comparator won) and C3l then
   // (15.3.3 : R3l rewritten on this character restarts it without resetting C3l)
   bool hsync_ended_on_r2_;
   unsigned char hsync_end_c3l_;
   // CRTC 3, 4 : the internal HSYNC ended on this character, C3l == R3l (hsync_end_c3l_) : the pin register samples it
   // on the edge that ends the character, a R3l written before with another value releases it
   bool hsync_ended_;
   // CRTC 1 : the HSYNC pin fell and rose again on the start of the previous character (hsync_restart_, 15.3.4), too
   // short to be seen on the quarters : the GATE ARRAY restarts H06
   bool hsync_pin_restart_previous_;
   // Internal HSYNC (C0==R2 / C3l==R3l logic) and its events on the current character ; the pin
   // follows it directly on CRTC 0, 1, 2, through a one character delay on CRTC 3, 4 (14.7.2)
   bool hsync_;
   bool hsync_rise_;
   bool hsync_fall_;
   bool hsync_pin_stage_;

   bool ff1_; 
   //bool ff2_;
   bool ff3_;
   bool ff4_;
   bool mux_;
   bool mux_set_ ;
   bool mux_reset_ ;

   bool lightpen_input_;        // CRTC 1 : light pen register full (status bit 6), set by a LPSTB rising edge
   unsigned char dispen_history_;   // DISPEN of the previous characters, 2 bits (halves) per character, for the R8 SKEW
   bool dispen_half0_;          // DISPEN for the first half (byte) of the current character
   bool dispen_half1_;          // DISPEN for the second half (byte) of the current character

   unsigned char vertical_sync_width_;
   unsigned char horizontal_sync_width_;   
   unsigned char vertical_adjust_counter_;
   bool interlace_add_line_;    // CRTC 2 : the additional line in progress is the interlace line (after the R5 lines)

   unsigned short bu_;

   bool r9_triggered_;
   bool r4_triggered_;

   bool even_field_;
   int sscr_bit_8_;

   typedef void (CRTC::*Func)();
   Func TickFunction;

//protected:

   IPlayback* play_back_ ;
   ILog* log_ ;

   //void ClockTick ();
   void ClockTick0 ();
   void ClockTick1 ();
   void ClockTick2 ();
   void ClockTick34 ();

   void WriteBus(unsigned short address, unsigned char data, unsigned int t_state);
   bool HSyncPinFollowsComparators() const;
   unsigned int HSyncPinEdge(bool rise, unsigned int t_state) const;
   // CRTC 3, 4 : the CRTC is a part of the chip that holds the interrupt counter (ASIC, pre-ASIC)
   bool InTheGateArrayChip() const { return type_crtc_ == AMS40489 || type_crtc_ == AMS40226; }
   unsigned int VSyncPinEdge() const;
   unsigned int VSyncBlackEndDelay() const;
   void HSyncStartComparatorChanged(unsigned int t_state);
   void HSyncEndComparatorChanged(unsigned int t_state);
   void SampleLastLine1();
   bool ParityC9Test1();
   unsigned int LastTStateInWindow(unsigned short address) const;
   void ClockBusInterface();
   void ClockHSyncPin();
   void ComputeSyncWidths();
   void ClockHSync(bool& started, bool& ended);
   // The SKEW delay line is clocked by the character clock (19.2.4) : it takes DISPEN at the end of the
   // character and gives it back for a whole character.
   // CRTC 0/2 : that is its second half : with R6 = 0 on C4 = C9 = 0, R8 = #10 / #20 shows the whole picture instead of
   // the border / byte alternation (18.3.2, measured on four real CRTC 0, cpc-crtc-lab, jobs 16/19/24), and the
   // C0 == R0 border byte of R1 > R0 becomes a whole delayed character (19.2.4)
   void ClockDispTmg()
   {
      const bool r0_border = (type_crtc_ == HD6845S || type_crtc_ == MC6845) && hcc_ == registers_list_[0];
      dispen_history_ = (dispen_history_ << 2) | ((dispen_half1_ && !r0_border && !R1BorderNow()) ? 3 : 0);
   }
   // CRTC 0, 1, 2 : the live C0 == R1 comparator gates DISPTMG during the character, with the R1 written in its bus
   // window (17.3, 17.5.1). DISPTMG itself is reset at the end of that character (ClockTick0/1/2). CRTC 3, 4 compare
   // at the start of the character (17.5.2)
   bool R1BorderNow() const { return (type_crtc_ == HD6845S || type_crtc_ == UM6845R || type_crtc_ == MC6845) && hcc_ == registers_list_[1]; }
   void ClockDispEnHalvesCrtc02();
   bool LastAdditionalLine2() const;
   bool C9IvmEqualsR9() const;
   bool RowEnd2() const;
   bool AdditionalLineNext2() const;
   void ClockDispEnHalves() { dispen_half0_ = dispen_half1_ = (ff1_ && ff3_); }
   // DISPEN for the first (half = 0) or the second (half = 1) half of the current character
   bool DispEn(int half = 0) const;
   // DispEn(0) and DispEn(1) at once (the GATE ARRAY takes both on each character)
   void DispEnBoth(bool& half0, bool& half1) const
   {
      const int skew = (registers_list_[8] >> 4) & 0x03;
      if (skew == 0)
      {
         const bool on = !(type_crtc_ == UM6845R && registers_list_[6] == 0) && !R1BorderNow();
         half0 = dispen_half0_ && on;
         half1 = dispen_half1_ && on;
      }
      else if (skew == 3)
      {
         half0 = half1 = false;
      }
      else
      {
         half0 = ((dispen_history_ >> (2 * (skew - 1))) & 1) != 0;
         half1 = ((dispen_history_ >> (2 * (skew - 1) + 1)) & 1) != 0;
      }
   }
   bool VSyncPin() const { return ff4_ && !vsync_ghost_; }
   unsigned char ReadRegister();
   // LPSTB (pin 3) rising edge : the refresh address in R16 / R17 (LPEN of the expansion connector, pin 47)
   void LightPenStrobe();
   bool C9EqualsR9() const;
   bool C9MatchesR9Crtc0() const;
   bool InterlaceOn() const { return (registers_list_[8] & 0x01) != 0; }
   bool InterlaceVideo() const { return (registers_list_[8] & 0x03) == 0x03; }
   unsigned int ParityC9Crtc0() const;
   unsigned char AddressC9() const;
   void ClockParityR6();
   bool ClockMidVSync();

   bool v_no_sync_;
   bool h_no_sync_;


//   bool h_;
//   bool h_end_;
//   bool HSyncLowEdge;
//   bool ff4_reset ;

//   bool m_bResetVLC;

//   bool m_bTrickR4;

   bool inc_vcc_;

   IClockable * cursor_line_;

   // PLUS FEATURES
   unsigned short ssa_;
   bool ssa_ready_;
   bool shifted_ssa_;
   bool splt_on_;
};

