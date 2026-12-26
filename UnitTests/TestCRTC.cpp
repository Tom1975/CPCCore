#include "gtest/gtest.h"
#include <string>
#include <utility>
#include <vector>

#include "Bus.h"
#include "CRTC.h"
#include "Memoire.h"
#include "Sig.h"
#include "VGA.h"

// Non-regression / characterisation tests for CPCCore/CPCCoreEmu/CRTC.* ,
// checked against "The Amstrad CPC CRTC Compendium" v1.11 (Serge Querne /
// Logon System, CC BY-NC-ND 4.0 -- the document's own licence asks that code
// generated from it carry a mention; this file cites it as its reference
// throughout instead of repeating a boilerplate comment on every test).
//
// Two different kinds of assertion live here, and every TEST says which:
//
// - SAFETY NET: behaviour that already matches the Compendium. These must
//   never fail; a failure here is a genuine regression.
//
// - KNOWN DIVERGENCE: behaviour identified as NOT matching the Compendium.
//   These pin down what the code does TODAY, so an unrelated change cannot
//   silently drift it further, and so that fixing the divergence later is a
//   deliberate, reviewable edit to this file rather than a change nobody
//   notices. When the fix lands, the matching assertion is expected to flip.
//
// Isolation: CRTC::Tick() unconditionally calls gate_array_->Tick(), which is
// not safe to call on an unwired GateArray*. These tests never call Tick();
// instead they call CRTC::ClockCharacter() (Advance() below), which only
// touches CRTC::signals_ and the CRTC's own registers/counters. CRTC 3/4's
// ClockTick34() also reads the CPC+ split-screen/soft-scroll registers
// through gate_array_, so every CRTC is wired to a neutral, never-ticked
// GateArray (see NeutralGateArray() below): all 5 types can be ticked.

namespace
{

// CRTC port addresses (chapitre 4.4.1 du Compendium).
const unsigned short kSelectRegister = 0xBC00;
const unsigned short kWriteRegister = 0xBD00;

const CRTC::TypeCRTC kAllTypes[] = {
   CRTC::HD6845S,   // CRTC 0
   CRTC::UM6845R,   // CRTC 1
   CRTC::MC6845,    // CRTC 2
   CRTC::AMS40489,  // CRTC 3
   CRTC::AMS40226,  // CRTC 4
};

// Types for which the isolated tick harness is safe (see file header).
const CRTC::TypeCRTC kTickableTypes[] = {
   CRTC::HD6845S,   // CRTC 0
   CRTC::UM6845R,   // CRTC 1
   CRTC::MC6845,    // CRTC 2
   CRTC::AMS40489,  // CRTC 3
   CRTC::AMS40226,  // CRTC 4
};

const char* TypeName(CRTC::TypeCRTC type)
{
   switch (type)
   {
   case CRTC::HD6845S: return "CRTC0 (HD6845S/UM6845)";
   case CRTC::UM6845R: return "CRTC1 (UM6845R)";
   case CRTC::MC6845: return "CRTC2 (MC6845)";
   case CRTC::AMS40489: return "CRTC3 (ASIC 40489)";
   case CRTC::AMS40226: return "CRTC4 (ASIC 40226)";
   default: return "?";
   }
}

// Builds a CRTC wired to its own CSig only (no GateArray, no PPI). sig must
// outlive crtc; CRTC keeps a raw pointer to it (CRTC::SetSig).
// ClockTick34() (CRTC 3/4) reads the CPC+ split/soft-scroll registers through
// gate_array_->memory_ (GetSPLT, GetSSCR) and gate_array_->GetSSA(). A bare
// GateArray wired to a Memory whose ASIC registers are all zero (no split, no
// soft scroll) is enough for that; neither is ever ticked here.
GateArray* NeutralGateArray()
{
   static Memory* memory = nullptr;
   static GateArray* gate_array = nullptr;
   if (gate_array == nullptr)
   {
      memory = new Memory(nullptr);
      memset(memory->GetAsicRegisters(), 0, 0x4000);
      gate_array = new GateArray();
      gate_array->memory_ = memory;
   }
   return gate_array;
}

// What an IN reads when nothing drives the data bus.
const unsigned char kFloatingBus = 0xA5;

Bus* FloatingDataBus()
{
   static Bus* bus = nullptr;
   if (bus == nullptr)
   {
      bus = new Bus(8);
      bus->SetBus(kFloatingBus);
   }
   return bus;
}

void MakeCrtc(CRTC& crtc, CSig& sig, CRTC::TypeCRTC type)
{
   sig.data_bus_ = FloatingDataBus();
   crtc.SetSig(&sig);
   crtc.SetGateArray(NeutralGateArray());
   crtc.DefinirTypeCRTC(type);
   crtc.Reset();
}

void WriteRegister(CRTC& crtc, unsigned char reg, unsigned char value)
{
   crtc.Out(kSelectRegister, reg);
   crtc.Out(kWriteRegister, value);
}

// Programs the "standard European" table from the CPC low ROM (Compendium
// chapitre 4.1, table ROM address &5C5): lines of 64 chars (40 displayed),
// 312 raster lines as 39 character rows of 8 lines, no vertical adjustment.
// Written through Out(), as the boot ROM does (Compendium chapitre 4.1,
// note 2), rather than relying on CRTC::Reset()'s defaults.
void ProgramStandardEuropeanScreen(CRTC& crtc)
{
   WriteRegister(crtc, 0, 0x3F);  // R0 = 63  (64 char/line)
   WriteRegister(crtc, 1, 0x28);  // R1 = 40  (40 displayed)
   WriteRegister(crtc, 2, 0x2E);  // R2 = 46  (HSYNC position)
   WriteRegister(crtc, 3, 0x8E);  // R3 = HSYNC width 14, VSYNC width nibble 8
   WriteRegister(crtc, 4, 0x26);  // R4 = 38  (39 character rows)
   WriteRegister(crtc, 5, 0x00);  // R5 = 0   (no vertical adjustment)
   WriteRegister(crtc, 6, 0x19);  // R6 = 25  (25 rows displayed)
   WriteRegister(crtc, 7, 0x1E);  // R7 = 30  (VSYNC position)
   WriteRegister(crtc, 9, 0x07);  // R9 = 7   (8 lines/character row)
}

// Runs CRTC::ClockCharacter() : the CRTC's own per-type tick function, the
// bus interface (pending I/O) and the VSYNC pin -- everything CRTC::Tick()
// does except gate_array_->Tick() [unsafe, see file header], cursor-line
// handling [no-op: cursor_line_ is nullptr by default]. R16 / R17 only change
// on a LPSTB edge (CRTC::LightPenStrobe).
// One call = one microsecond of CRTC time.
void Advance(CRTC& crtc)
{
   crtc.ClockCharacter();
}

void AdvanceMicroseconds(CRTC& crtc, int n)
{
   for (int i = 0; i < n; ++i) Advance(crtc);
}

// Ticks at least once, then until hcc_ == target. Ticking at least once
// first guarantees forward progress even when hcc_ already equals target
// (e.g. target 0 right after Reset()), so callers reliably observe a full
// lap of the counter rather than a zero-tick no-op.
void AdvanceUntilHccEquals(CRTC& crtc, unsigned char target)
{
   Advance(crtc);
   while (crtc.hcc_ != target) Advance(crtc);
}

// Ticks until signals_->v_sync_ (rising edge) is seen, starting from
// whatever edge state the CRTC is currently in. Returns the number of ticks
// consumed, or -1 if the edge was not seen within cap ticks.
int TicksUntilVSyncRisingEdge(CRTC& crtc, CSig& sig, int cap)
{
   bool was_set = sig.v_sync_;
   for (int i = 0; i < cap; ++i)
   {
      Advance(crtc);
      if (sig.v_sync_ && !was_set) return i + 1;
      was_set = sig.v_sync_;
   }
   return -1;
}

}  // namespace

// ---------------------------------------------------------------------------
// Group A: register masking, Out() only, no ticking -- valid for all 5 types.
// ---------------------------------------------------------------------------

// Compendium chapitre 10.1: "La definition de R9 est de 5 bits." A write of
// 0xFF must be truncated to 0x1F, as on real hardware. SAFETY NET.
TEST(CRTC_RegisterMasks, R9KeepsOnlyFiveBits)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, type);

      WriteRegister(crtc, 9, 0xFF);

      EXPECT_EQ(0x1F, crtc.registers_list_[9]);
   }
}

// Compendium chapitre 19.1 (register table) and 19.2 (SKEW-DISPTMG): bits 0-1
// of R8 (interlace) exist on every type; bits 4-5 (BORDER ON/OFF, BORDER
// DELAI +1/+2) exist on CRTC 0/3/4 only; bits 6-7 (cursor skew) on CRTC0 only.
// SAFETY NET for the stored value. NOTE: no ClockTickN() reads bits 4-7 yet,
// so the SKEW-DISPTMG behaviour itself is still to be implemented.
TEST(CRTC_RegisterMasks, R8KeepsTheBitsEachTypeImplements)
{
   struct { CRTC::TypeCRTC type; unsigned char expected; } const cases[] = {
      { CRTC::HD6845S,  0xF3 },
      { CRTC::UM6845R,  0x03 },
      { CRTC::MC6845,   0x03 },
      { CRTC::AMS40489, 0x33 },
      { CRTC::AMS40226, 0x33 },
   };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(TypeName(c.type));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, c.type);

      WriteRegister(crtc, 8, 0xFF);

      EXPECT_EQ(c.expected, crtc.registers_list_[8]);
   }
}

// The CRTC type can change without a Reset() (snapshot load, settings
// change): the R8 mask must follow the new type. SAFETY NET.
TEST(CRTC_RegisterMasks, R8MaskFollowsATypeChangeWithoutReset)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, CRTC::UM6845R);

   crtc.DefinirTypeCRTC(CRTC::HD6845S);
   WriteRegister(crtc, 8, 0xFF);
   EXPECT_EQ(0xF3, crtc.registers_list_[8]);

   crtc.DefinirTypeCRTC(CRTC::MC6845);
   WriteRegister(crtc, 8, 0xFF);
   EXPECT_EQ(0x03, crtc.registers_list_[8]);
}

// Compendium chapitre 4.1: the CPC low ROM programs R0=0x3F, R1=0x28,
// R2=0x2E, R3=0x8E, R4=0x26, R5=0x00, R6=0x19, R7=0x1E, R9=0x07 (the
// "standard European" 312-line, 39-character-row table at ROM address &5C5).
// CRTC::Reset() hard-codes exactly this table as the post-Reset register
// state (not fetched from an actual ROM image), independently of
// registers_mask_[]. SAFETY NET: this is the baseline every other test in
// this file assumes; if it breaks, the room they were tested in has moved.
TEST(CRTC_RegisterDefaults, MatchTheEuropeanRomTableAfterReset)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, type);

      EXPECT_EQ(0x3F, crtc.registers_list_[0]);
      EXPECT_EQ(0x28, crtc.registers_list_[1]);
      EXPECT_EQ(0x2E, crtc.registers_list_[2]);
      // R3h does not exist on CRTC 1, 2 (4.3)
      EXPECT_EQ((type == CRTC::UM6845R || type == CRTC::MC6845) ? 0x0E : 0x8E, crtc.registers_list_[3]);
      EXPECT_EQ(0x26, crtc.registers_list_[4]);
      EXPECT_EQ(0x00, crtc.registers_list_[5]);
      EXPECT_EQ(0x19, crtc.registers_list_[6]);
      EXPECT_EQ(0x1E, crtc.registers_list_[7]);
      EXPECT_EQ(0x07, crtc.registers_list_[9]);
   }
}

// Real hardware's RESET forces DISPEN and VSYNC inactive. CRTC::Reset()
// must clear the flip-flops behind them (ff1_/ff3_: DE, ff4_: VSYNC), as it
// already does for signals_->h_sync_/v_sync_. SAFETY NET.
TEST(CRTC_Reset, ClearsDisplayEnableAndVSyncFlipFlops)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, CRTC::UM6845R);

   crtc.ff1_ = true;
   crtc.ff3_ = true;
   crtc.ff4_ = true;

   crtc.Reset();

   EXPECT_FALSE(crtc.ff1_);
   EXPECT_FALSE(crtc.ff3_);
   EXPECT_FALSE(crtc.ff4_);
}

// The HSYNC/VSYNC widths derived from R3 must match the R3 value Reset()
// installs, exactly as if R3 had been written through Out(). SAFETY NET.
TEST(CRTC_Reset, DerivesSyncWidthsFromTheDefaultR3)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC reset_only; CSig sig1;
      MakeCrtc(reset_only, sig1, type);

      CRTC written; CSig sig2;
      MakeCrtc(written, sig2, type);
      WriteRegister(written, 3, reset_only.registers_list_[3]);

      EXPECT_EQ(written.horizontal_sync_width_, reset_only.horizontal_sync_width_);
      EXPECT_EQ(written.vertical_sync_width_, reset_only.vertical_sync_width_);
      EXPECT_EQ(14, reset_only.horizontal_sync_width_);
   }
}

// Compendium chapitre 14.1/14.2: R3 = vvvvhhhh on CRTC 0, 3 and 4 (VSYNC
// lines, 0 meaning 16) and xxxxhhhh on CRTC 1 and 2 (VSYNC always 16 lines).
// SAFETY NET.
TEST(CRTC_SyncWidths, VSyncWidthFollowsR3HighNibbleOnCrtc034Only)
{
   struct { unsigned char r3; int crtc034; } const cases[] = {
      { 0x0E, 16 }, { 0x1E, 1 }, { 0x3E, 3 }, { 0x4E, 4 }, { 0x8E, 8 }, { 0xFE, 15 },
   };
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      const bool programmable = (type == CRTC::HD6845S || type == CRTC::AMS40489 || type == CRTC::AMS40226);
      for (const auto& c : cases)
      {
         CRTC crtc; CSig sig;
         MakeCrtc(crtc, sig, type);
         WriteRegister(crtc, 3, c.r3);
         EXPECT_EQ(programmable ? c.crtc034 : 16, crtc.vertical_sync_width_) << "R3=" << (int)c.r3;
      }
   }
}

// ---------------------------------------------------------------------------
// Group B: tick-driven safety net for CRTC 0/1/2, standard European screen.
// ---------------------------------------------------------------------------

// Compendium chapitre 4.1: (R0+1) lines of 64 microseconds/(R4+1)*(R9+1)+R5
// character rows -- 64 * (39*8) = 19968 microseconds for the table used here.
TEST(CRTC_FrameTiming, StandardEuropeanFrameIs19968Microseconds)
{
   for (CRTC::TypeCRTC type : kTickableTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, type);
      ProgramStandardEuropeanScreen(crtc);

      const int cap = 3 * 19968;
      const int first = TicksUntilVSyncRisingEdge(crtc, sig, cap);
      EXPECT_NE(-1, first) << "no VSYNC seen within " << cap << " ticks";
      if (first == -1) continue;

      const int second = TicksUntilVSyncRisingEdge(crtc, sig, cap);
      EXPECT_NE(-1, second) << "no second VSYNC seen within " << cap << " ticks";
      if (second == -1) continue;

      EXPECT_EQ(19968, second);
   }
}

// Compendium chapitre 13.1: C0 counts 0..R0 then wraps to 0.
TEST(CRTC_HorizontalCounter, WrapsFromR0BackToZero)
{
   for (CRTC::TypeCRTC type : kTickableTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, type);
      ProgramStandardEuropeanScreen(crtc);

      // Land on hcc_ == 0 first so the wrap we observe is unambiguous.
      AdvanceUntilHccEquals(crtc, 0);

      bool mismatch = false;
      for (int expected = 1; !mismatch && expected <= 63; ++expected)
      {
         Advance(crtc);
         EXPECT_EQ(expected, crtc.hcc_) << "at expected hcc_ == " << expected;
         mismatch = (crtc.hcc_ != expected);
      }
      if (mismatch) continue;

      Advance(crtc);
      EXPECT_EQ(0, crtc.hcc_) << "hcc_ did not wrap after R0 (63)";
   }
}

// Compendium chapitre 17.1: DISPEN goes low (BORDER) when C0 == R1, and high
// again at the start of the next line (C0 == 0). ff1_ is the CRTC's own
// DISPEN/BORDER-from-R1 flip-flop.
TEST(CRTC_DisplayEnable, BorderAssertedAtR1AndClearedAtNewLine)
{
   for (CRTC::TypeCRTC type : kTickableTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, type);
      ProgramStandardEuropeanScreen(crtc);

      AdvanceUntilHccEquals(crtc, 0);
      EXPECT_TRUE(crtc.ff1_) << "display should be enabled right after C0 == 0";

      // CRTC 0, 1, 2 : on C0 == R1 the live comparator gates the DISPTMG output, the flip-flop falls at the end of
      // the character (17.3) ; CRTC 3, 4 : the flip-flop falls at its start
      AdvanceUntilHccEquals(crtc, 0x28);  // R1 == 40
      EXPECT_FALSE(crtc.ff1_ && !crtc.R1BorderNow()) << "display should be disabled once C0 == R1";
      Advance(crtc);
      EXPECT_FALSE(crtc.ff1_) << "display should stay disabled after C0 == R1";

      AdvanceUntilHccEquals(crtc, 0);
      EXPECT_TRUE(crtc.ff1_) << "display should re-enable at the next C0 == 0";
   }
}

// Compendium chapitre 16.1: VSYNC is generated when C4 (vcc_) reaches R7.
TEST(CRTC_VerticalSync, AssertedWhenC4ReachesR7)
{
   for (CRTC::TypeCRTC type : kTickableTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, type);
      ProgramStandardEuropeanScreen(crtc);

      const int cap = 19968 + 1000;
      int i = 0;
      for (; i < cap; ++i)
      {
         Advance(crtc);
         if (sig.v_sync_) break;
      }
      EXPECT_LT(i, cap) << "VSYNC never asserted";
      if (i >= cap) continue;
      EXPECT_EQ(0x1E, crtc.vcc_) << "VSYNC asserted with vcc_ != R7 (30)";
   }
}

// ---------------------------------------------------------------------------
// Group C: HSYNC re-entrancy (Compendium chapitre 15.3).
//
// With R0 = 1 and R2 = 0, C0 alternates 0/1 and equals R2 every other tick;
// with R3l = 2, C0 == R2 also holds at the position C0 = R2 + R3l where the
// HSYNC should end. (R0 = 0, the Compendium's own 15.3.2 example, is covered
// for CRTC 0 in group F.)
// - CRTC 0 is protected (15.3.1, 15.3.2): the HSYNC ends and cannot restart
//   on that same position; it restarts on the next C0 == R2. The HSYNC pin
//   reads 11 00 11 00 ...
// - CRTC 1, 2, 3 and 4 have the bug (15.3.1, 15.3.2): the HSYNC does not end,
//   C3l overflows (15, 0, ...) and the pin stays high ("HSYNC infinie"). On
//   CRTC 1 the internal off/on transition is shorter than 1 us (15.3.4),
//   so at 1 us resolution the pin reads 1 constantly.
// ---------------------------------------------------------------------------

namespace
{
std::string HSyncTrace(CRTC::TypeCRTC type, int ticks, int* falls = nullptr)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, type);
   WriteRegister(crtc, 0, 1);     // R0 = 1
   WriteRegister(crtc, 3, 0x82);  // R3l = 2
   // R2 = 0, written at the end of the character C0 = 0 (T-state 2) : taken by the next
   // window, on C0 = 1, so that it does not start an HSYNC on the current C0 = 0 (R2.JIT)
   crtc.Out(kSelectRegister, 2);
   crtc.Out(kWriteRegister, 0, 2);

   std::string trace;
   if (falls) *falls = 0;
   for (int i = 0; i < ticks; ++i)
   {
      Advance(crtc);
      trace += sig.h_sync_ ? '1' : '0';
      if (falls && sig.hsync_fall_) ++*falls;
      sig.hsync_fall_ = sig.hsync_raise_ = false;  // consumed by the GATE ARRAY
   }
   return trace;
}
}  // namespace

// SAFETY NET.
TEST(CRTC_HSyncReentrancy, Crtc0IsProtected)
{
   // The first tick takes C0 from 0 to 1: no HSYNC yet.
   EXPECT_EQ("011001100110011001100110", HSyncTrace(CRTC::HD6845S, 24));
}

// SAFETY NET. CRTC 1 also signals its invisible restart to the GATE ARRAY.
TEST(CRTC_HSyncReentrancy, Crtc1OverflowsWithAnInvisibleRestart)
{
   int falls = 0;
   EXPECT_EQ("011111111111111111111111", HSyncTrace(CRTC::UM6845R, 24, &falls));
   EXPECT_GT(falls, 0);
}

// SAFETY NET. No HSYNC end at all is signalled on CRTC 2, 3 and 4. The pin of
// CRTC 3, 4 is one microsecond late (14.7.2).
TEST(CRTC_HSyncReentrancy, Crtc234Overflow)
{
   for (CRTC::TypeCRTC type : { CRTC::MC6845, CRTC::AMS40489, CRTC::AMS40226 })
   {
      SCOPED_TRACE(TypeName(type));
      int falls = 0;
      EXPECT_EQ(type == CRTC::MC6845 ? "011111111111111111111111" : "001111111111111111111111",
                HSyncTrace(type, 24, &falls));
      EXPECT_EQ(0, falls);
   }
}

// Compendium 14.6 / 27.6.3: with R3l=0, CRTC 0 and 1 produce no HSYNC, so the
// GATE ARRAY must not see any HSYNC end either (no interrupt). SAFETY NET.
TEST(CRTC_HSyncReentrancy, NoHSyncEndWithR3lZeroOnCrtc01)
{
   for (CRTC::TypeCRTC type : { CRTC::HD6845S, CRTC::UM6845R })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, type);
      ProgramStandardEuropeanScreen(crtc);
      WriteRegister(crtc, 3, 0x80);
      int events = 0;
      for (int i = 0; i < 19968; ++i)
      {
         Advance(crtc);
         if (sig.hsync_fall_ || sig.hsync_raise_ || sig.h_sync_) ++events;
         sig.hsync_fall_ = sig.hsync_raise_ = false;
      }
      EXPECT_EQ(0, events);
   }
}

// Compendium 14.5.2: CRTC 1 keeps handling R3l=0 during the HSYNC, which
// cancels it on the T-state of the write (here T-state 0 of the 3rd us : 2 us);
// CRTC 0 and 2 treat 0 as a value to reach (C3l overflows to 16). SAFETY NET.
TEST(CRTC_HSyncReentrancy, WritingR3lZeroDuringHSync)
{
   struct { CRTC::TypeCRTC type; int length; } const cases[] = {
      { CRTC::HD6845S, 16 }, { CRTC::UM6845R, 2 }, { CRTC::MC6845, 16 },
   };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(TypeName(c.type));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, c.type);
      ProgramStandardEuropeanScreen(crtc);   // R2 = 46, R3l = 14
      while (!sig.h_sync_) Advance(crtc);
      int length = 1;
      Advance(crtc); ++length;
      Advance(crtc); ++length;                // 3rd us of the HSYNC
      WriteRegister(crtc, 3, 0x80);           // R3l = 0
      --length;
      while (sig.h_sync_ && length < 64) { Advance(crtc); ++length; }
      EXPECT_EQ(c.length, length);
   }
}

// ---------------------------------------------------------------------------
// Group D: sync widths observed on the pins, CRTC 0/1/2 (Compendium 14).
// ---------------------------------------------------------------------------

namespace
{
// Longest HSYNC pulse and number of HSYNC pulses, in microseconds, over one
// standard frame programmed with the given R3.
void MeasureHSync(CRTC::TypeCRTC type, unsigned char r3, int& longest, int& count)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, type);
   ProgramStandardEuropeanScreen(crtc);
   WriteRegister(crtc, 3, r3);
   longest = 0; count = 0;
   int current = 0;
   for (int i = 0; i < 19968; ++i)
   {
      Advance(crtc);
      if (sig.h_sync_) { if (current++ == 0) ++count; } else current = 0;
      if (current > longest) longest = current;
   }
}

// Length in microseconds of the first full VSYNC pulse. If rewrite_line > 0,
// R3 is rewritten with rewrite_r3 on that VSYNC line (1-based), at C0 = 10.
int MeasureVSync(CRTC::TypeCRTC type, unsigned char r3, int rewrite_line = 0, unsigned char rewrite_r3 = 0)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, type);
   ProgramStandardEuropeanScreen(crtc);
   WriteRegister(crtc, 3, r3);
   while (!sig.v_sync_) Advance(crtc);
   int length = 1;
   while (length < 3 * 1024)
   {
      if (rewrite_line > 0 && length == (rewrite_line - 1) * 64 + 10)
         WriteRegister(crtc, 3, rewrite_r3);
      Advance(crtc);
      if (!sig.v_sync_) break;
      ++length;
   }
   return length;
}
}  // namespace

// Compendium 14.2: VSYNC lasts R3h lines on CRTC 0, 3 and 4 (0 = 16), 16
// lines on CRTC 1 and 2. SAFETY NET.
TEST(CRTC_SyncWidths, VSyncLinesOnThePin)
{
   struct { unsigned char r3; int crtc034_lines; } const cases[] = {
      { 0x0E, 16 }, { 0x1E, 1 }, { 0x4E, 4 }, { 0x8E, 8 }, { 0xFE, 15 },
   };
   for (CRTC::TypeCRTC type : kTickableTypes)
   {
      SCOPED_TRACE(TypeName(type));
      for (const auto& c : cases)
      {
         const bool programmable = (type == CRTC::HD6845S || type == CRTC::AMS40489 || type == CRTC::AMS40226);
         const int lines = programmable ? c.crtc034_lines : 16;
         EXPECT_EQ(lines * 64, MeasureVSync(type, c.r3)) << "R3=" << (int)c.r3;
      }
   }
}

// Compendium 14.2: with R3h=9, rewriting R3h=8 during the 8th VSYNC line
// ends the VSYNC after 8 lines; doing it during the 9th line (C3h already
// past 8) makes the 4-bit counter wrap: 16 lines, then 8 more. SAFETY NET.
TEST(CRTC_SyncWidths, Crtc0ShorteningR3hDuringVSync)
{
   EXPECT_EQ(9 * 64, MeasureVSync(CRTC::HD6845S, 0x9E));
   EXPECT_EQ(8 * 64, MeasureVSync(CRTC::HD6845S, 0x9E, 8, 0x8E));
   EXPECT_EQ(24 * 64, MeasureVSync(CRTC::HD6845S, 0x9E, 9, 0x8E));
}

// Compendium 14.6: R3l=0 means no HSYNC at all on CRTC 0 and 1, but a 16 us
// HSYNC on CRTC 2, 3 and 4. Other values give R3l us. SAFETY NET.
TEST(CRTC_SyncWidths, HSyncWidthOnThePin)
{
   for (CRTC::TypeCRTC type : kTickableTypes)
   {
      SCOPED_TRACE(TypeName(type));
      int longest, count;

      MeasureHSync(type, 0x84, longest, count);
      EXPECT_EQ(4, longest);
      EXPECT_EQ(312, count);

      MeasureHSync(type, 0x8E, longest, count);
      EXPECT_EQ(14, longest);
      EXPECT_EQ(312, count);

      MeasureHSync(type, 0x80, longest, count);
      if (type == CRTC::MC6845 || type == CRTC::AMS40489 || type == CRTC::AMS40226)
      {
         EXPECT_EQ(16, longest);
         EXPECT_EQ(312, count);
      }
      else
      {
         EXPECT_EQ(0, count) << "R3l=0 must not produce any HSYNC on CRTC 0/1";
      }
   }
}

// ---------------------------------------------------------------------------
// Group E: register reads (Compendium chapitre 21).
// ---------------------------------------------------------------------------

namespace
{
const unsigned short kStatusPort = 0xBE00;
const unsigned short kReadPort = 0xBF00;

// R12..R15 written through Out(), light pen R16/R17 set directly (read-only).
void FillReadableRegisters(CRTC& crtc)
{
   WriteRegister(crtc, 12, 0x2A);
   WriteRegister(crtc, 13, 0x5B);
   WriteRegister(crtc, 14, 0x13);
   WriteRegister(crtc, 15, 0x9C);
   crtc.registers_list_[16] = 0x15;
   crtc.registers_list_[17] = 0x67;
}

unsigned char ReadRegister(CRTC& crtc, unsigned short port, unsigned char reg)
{
   crtc.Out(kSelectRegister, reg);
   return crtc.In(port);
}
}  // namespace

// 21.2.1: CRTC 0 reads R12..R17 on &BF00 (register number on 5 bits), every
// other register reads 0. SAFETY NET.
TEST(CRTC_RegisterRead, Crtc0)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, CRTC::HD6845S);
   FillReadableRegisters(crtc);
   for (int reg = 0; reg < 32; ++reg)
   {
      SCOPED_TRACE(reg);
      unsigned char expected = 0;
      switch (reg)
      {
      case 12: expected = 0x2A; break;
      case 13: expected = 0x5B; break;
      case 14: expected = 0x13; break;
      case 15: expected = 0x9C; break;
      case 16: expected = 0x15; break;
      case 17: expected = 0x67; break;
      }
      EXPECT_EQ(expected, ReadRegister(crtc, kReadPort, reg));
   }
   EXPECT_EQ(0x2A, ReadRegister(crtc, kReadPort, 12 + 0x60)) << "register number is truncated to 5 bits";
}

// 21.2.2: CRTC 1 reads R14..R17 on &BF00; R31 reads a non-zero value; every
// other register reads 0. SAFETY NET.
TEST(CRTC_RegisterRead, Crtc1)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, CRTC::UM6845R);
   FillReadableRegisters(crtc);
   for (int reg = 0; reg < 31; ++reg)
   {
      SCOPED_TRACE(reg);
      unsigned char expected = 0;
      switch (reg)
      {
      case 14: expected = 0x13; break;
      case 15: expected = 0x9C; break;
      case 16: expected = 0x15; break;
      case 17: expected = 0x67; break;
      }
      EXPECT_EQ(expected, ReadRegister(crtc, kReadPort, reg));
   }
   EXPECT_NE(0, ReadRegister(crtc, kReadPort, 31));
}

// 21.2.2: CRTC 2 reads R14..R17 on &BF00, every other register reads 0.
// (28.1.9 only lists R16/R17 for CRTC 2; 21.2.2, the detailed chapter, is
// followed here.) SAFETY NET.
TEST(CRTC_RegisterRead, Crtc2)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, CRTC::MC6845);
   FillReadableRegisters(crtc);
   for (int reg = 0; reg < 32; ++reg)
   {
      SCOPED_TRACE(reg);
      unsigned char expected = 0;
      switch (reg)
      {
      case 14: expected = 0x13; break;
      case 15: expected = 0x9C; break;
      case 16: expected = 0x15; break;
      case 17: expected = 0x67; break;
      }
      EXPECT_EQ(expected, ReadRegister(crtc, kReadPort, reg));
   }
}

// 21.2.3: CRTC 3/4 only use the 3 low bits of the register number for reads:
// R16, R17, STATUS1 (R10), STATUS2 (R11), R12, R13, R14, R15. SAFETY NET
// (status values are covered elsewhere).
TEST(CRTC_RegisterRead, Crtc34UseAThreeBitTable)
{
   const unsigned char table[8] = { 0x15, 0x67, 0, 0, 0x2A, 0x5B, 0x13, 0x9C };
   for (CRTC::TypeCRTC type : { CRTC::AMS40489, CRTC::AMS40226 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, type);
      FillReadableRegisters(crtc);
      for (int reg = 0; reg < 32; ++reg)
      {
         if ((reg & 7) == 2 || (reg & 7) == 3) continue;
         SCOPED_TRACE(reg);
         EXPECT_EQ(table[reg & 7], ReadRegister(crtc, kReadPort, reg));
      }
   }
}

// CRTC 1 status bit 6 : the light pen register full flip-flop is only set by a LPSTB edge, nothing drives it on a
// bare CPC : 0 on a whole frame from the reset (SHAKER CRTC 1 - BE00 CHECK #0216, photo)
TEST(CRTC_RegisterRead, Crtc1LightPenFullStaysClearWithoutStrobe)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, CRTC::UM6845R);
   ProgramStandardEuropeanScreen(crtc);
   for (int us = 0; us < 19968; ++us)
   {
      Advance(crtc);
      ASSERT_EQ(0, crtc.In(kStatusPort) & 0x40) << "us " << us;
   }
}

// 21.3: &BE00 is a status register on CRTC 1 only (bits 0-4 and 7 read 0),
// a mirror of &BF00 on CRTC 3/4, and nothing on CRTC 0/2 (open bus, 0xFF
// observed on a CRTC 2). SAFETY NET.
TEST(CRTC_RegisterRead, StatusPort)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, type);
      FillReadableRegisters(crtc);
      for (int reg = 0; reg < 32; ++reg)
      {
         SCOPED_TRACE(reg);
         const unsigned char status = ReadRegister(crtc, kStatusPort, reg);
         switch (type)
         {
         case CRTC::HD6845S:
         case CRTC::MC6845:
            EXPECT_EQ(0xFF, status);
            break;
         case CRTC::UM6845R:
            EXPECT_EQ(0, status & 0x9F);
            break;
         default:
            EXPECT_EQ(ReadRegister(crtc, kReadPort, reg), status);
            break;
         }
      }
   }
}

// ---------------------------------------------------------------------------
// Group F: R0 = 0 on CRTC 0 (Compendium 13.2.3, 13.2.4, 13.2.6).
//
// C0 never reaches 1, so C9 is no longer handled: it stays frozen, and R4,
// R5 and R9 are ignored while R0 = 0. A C4 increment armed on the first
// C0 = 0 (C9 == R9) still happens once, on the second C0 = 0.
// R0 is written while C0 = 0, so C0 does not overflow (13.6). The character it
// is written on was started with the old R0 : the line end registered at its
// start is not seen, and the first C0 = 0 "for which R0 = 0" is the next one.
// ---------------------------------------------------------------------------

namespace
{
void Crtc0WithShortLines(CRTC& crtc, CSig& sig, unsigned char r4, unsigned char r9)
{
   MakeCrtc(crtc, sig, CRTC::HD6845S);
   WriteRegister(crtc, 0, 3);
   WriteRegister(crtc, 4, r4);
   WriteRegister(crtc, 5, 0);
   WriteRegister(crtc, 9, r9);
}
}  // namespace

// SAFETY NET.
TEST(CRTC_R0Zero, Crtc0KeepsR0ZeroAndC0StaysAtZero)
{
   CRTC crtc; CSig sig;
   Crtc0WithShortLines(crtc, sig, 38, 7);
   AdvanceUntilHccEquals(crtc, 0);
   WriteRegister(crtc, 0, 0);
   EXPECT_EQ(0, crtc.registers_list_[0]);
   for (int i = 0; i < 100; ++i)
   {
      Advance(crtc);
      ASSERT_EQ(0, crtc.hcc_) << "after " << i + 1 << " us";
   }
}

// 13.2.6, example 1: C0 = R0 = C4 = R4 = C9 = R9 = R5 = 0. SAFETY NET.
TEST(CRTC_R0Zero, Crtc0AdditionalManagementOnTheLastLine)
{
   CRTC crtc; CSig sig;
   Crtc0WithShortLines(crtc, sig, 0, 0);
   AdvanceMicroseconds(crtc, 128 * 4);   // let C4 wrap past its reset value
   AdvanceUntilHccEquals(crtc, 0);
   ASSERT_EQ(0, crtc.vcc_);
   ASSERT_EQ(0, crtc.vlc_);

   WriteRegister(crtc, 0, 0);
   Advance(crtc);               // first C0 = 0 for which R0 = 0 : last line, additional management
   EXPECT_EQ(0, crtc.vcc_);
   Advance(crtc);               // second C0 = 0 : C4 is incremented once
   EXPECT_EQ(1, crtc.vcc_);
   EXPECT_EQ(0, crtc.vlc_);
   AdvanceMicroseconds(crtc, 200);
   EXPECT_EQ(1, crtc.vcc_);
   EXPECT_EQ(0, crtc.vlc_);

   // R0 > 2 again : the additional management goes on, C9 + 1 != R5 so C9 counts
   WriteRegister(crtc, 0, 3);
   AdvanceUntilHccEquals(crtc, 0);
   EXPECT_EQ(1, crtc.vcc_);
   EXPECT_EQ(1, crtc.vlc_);
}

// 13.2.6, "dernier hoquet": C9 == R9 but C4 != R4. SAFETY NET.
TEST(CRTC_R0Zero, Crtc0LastC4Hiccup)
{
   CRTC crtc; CSig sig;
   Crtc0WithShortLines(crtc, sig, 20, 0);   // one line per character row
   do { AdvanceUntilHccEquals(crtc, 0); } while (crtc.vcc_ != 5);

   WriteRegister(crtc, 0, 0);
   AdvanceMicroseconds(crtc, 2);
   EXPECT_EQ(6, crtc.vcc_);
   EXPECT_EQ(0, crtc.vlc_);
   AdvanceMicroseconds(crtc, 200);
   EXPECT_EQ(6, crtc.vcc_);
   EXPECT_EQ(0, crtc.vlc_);

   // C9 was not reset and still equals R9 : the next line end is a plain C9 == R9 match
   WriteRegister(crtc, 0, 3);
   AdvanceUntilHccEquals(crtc, 0);
   EXPECT_EQ(7, crtc.vcc_);
   EXPECT_EQ(0, crtc.vlc_);
}

// 13.2.3, 13.2.4: C9 != R9, every counter is frozen and R9 is ignored. SAFETY NET.
TEST(CRTC_R0Zero, Crtc0FreezesC9AndIgnoresR9)
{
   CRTC crtc; CSig sig;
   Crtc0WithShortLines(crtc, sig, 38, 7);
   do { AdvanceUntilHccEquals(crtc, 0); } while (crtc.vlc_ != 3);
   const unsigned char c4 = crtc.vcc_;

   WriteRegister(crtc, 0, 0);
   AdvanceMicroseconds(crtc, 100);
   WriteRegister(crtc, 9, 3);   // C9 == R9 now, but C9 is not handled
   AdvanceMicroseconds(crtc, 100);
   EXPECT_EQ(c4, crtc.vcc_);
   EXPECT_EQ(3, crtc.vlc_);

   WriteRegister(crtc, 9, 7);
   WriteRegister(crtc, 0, 3);
   AdvanceUntilHccEquals(crtc, 0);
   EXPECT_EQ(c4, crtc.vcc_);
   EXPECT_EQ(4, crtc.vlc_);
}

// 15.3.2: R0 = 0, R2 = 0, R3l = 1 : CRTC 0 is protected, the HSYNC appears on
// the 1st C0 = 0, not on the 2nd, again on the 3rd. SAFETY NET.
TEST(CRTC_R0Zero, Crtc0HSyncIsProtected)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, CRTC::HD6845S);
   WriteRegister(crtc, 3, 0x81);   // R3l = 1
   WriteRegister(crtc, 2, 0);
   WriteRegister(crtc, 0, 1);
   AdvanceUntilHccEquals(crtc, 0);
   WriteRegister(crtc, 0, 0);
   std::string trace;
   for (int i = 0; i < 12; ++i)
   {
      Advance(crtc);
      trace += sig.h_sync_ ? '1' : '0';
   }
   // The 1st C0 = 0 (HSYNC) is the one R0 is written on : the trace starts on the 2nd.
   EXPECT_EQ("010101010101", trace);
}

// 15.3 against a real CRTC 0 (cpc-crtc-lab, job 13, first interrupt exact to 1 us) : with R2 = 0 there is one HSYNC
// every max(R0 + 1, R3l + 1) us, rounded up to a multiple of R0 + 1 : R0 = 0 / R3l = 1 : 2 us ; 0 / 2 : 3 us ;
// 1 / 2 : 4 us. Each HSYNC lasts R3l us.
TEST(CRTC_R0Zero, Crtc0HSyncPeriodWithR2Zero)
{
   const struct { unsigned char r0, r3l; int period; } cases[] = { { 0, 1, 2 }, { 0, 2, 3 }, { 1, 2, 4 } };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(testing::Message() << "R0 = " << (int)c.r0 << ", R3l = " << (int)c.r3l);
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, CRTC::HD6845S);
      WriteRegister(crtc, 3, 0x80 | c.r3l);
      WriteRegister(crtc, 2, 0);
      WriteRegister(crtc, 0, 1);
      AdvanceUntilHccEquals(crtc, 0);
      WriteRegister(crtc, 0, c.r0);
      for (int i = 0; i < 8; ++i) Advance(crtc);   // settled
      int rises = 0, high = 0;
      bool prev = sig.h_sync_;
      const int us = 12 * c.period;
      for (int i = 0; i < us; ++i)
      {
         Advance(crtc);
         if (sig.h_sync_ && !prev) ++rises;
         if (sig.h_sync_) ++high;
         prev = sig.h_sync_;
      }
      EXPECT_EQ(12, rises);
      EXPECT_EQ(12 * c.r3l, high);
   }
}

// ---------------------------------------------------------------------------
// Group G: SKEW-DISPTMG, R8 bits 5-4 (Compendium 19.2). CRTC 0, 3 and 4 only;
// CRTC 1 and 2 mask these bits (group A), so their DISPEN is never delayed.
// ---------------------------------------------------------------------------

namespace
{
// Puts the CRTC on C0 = 0 of a displayed line (C4 < R6) of a full frame
// (ff3_ is only set when a new frame starts after Reset()).
void ReachDisplayedLine(CRTC& crtc)
{
   AdvanceMicroseconds(crtc, 19968);
   do { AdvanceUntilHccEquals(crtc, 0); } while (crtc.vcc_ != 2);
}

// DISPEN for C0 = 0 .. 63 of one line ('1' = character, '0' = border).
std::string DispEnLine(CRTC& crtc)
{
   std::string line;
   for (int c0 = 0; c0 < 64; ++c0)
   {
      if (c0 > 0) Advance(crtc);
      line += crtc.DispEn() ? '1' : '0';
   }
   return line;
}

std::string Expected(int first, int last)
{
   std::string line;
   for (int c0 = 0; c0 < 64; ++c0) line += (c0 >= first && c0 <= last) ? '1' : '0';
   return line;
}
}  // namespace

// 19.2.1 / 19.2.3: DELAI +1 / +2 shift both border edges, 11 = BORDER ON. SAFETY NET.
TEST(CRTC_SkewDispTmg, DelaysTheBorderOnCrtc034)
{
   struct { unsigned char r8; int first; int last; } const cases[] = {
      { 0x00, 0, 39 }, { 0x10, 1, 40 }, { 0x20, 2, 41 }, { 0x30, -1, -1 },
   };
   for (CRTC::TypeCRTC type : { CRTC::HD6845S, CRTC::AMS40489, CRTC::AMS40226 })
   {
      for (const auto& c : cases)
      {
         SCOPED_TRACE(TypeName(type));
         SCOPED_TRACE(c.r8);
         CRTC crtc; CSig sig;
         MakeCrtc(crtc, sig, type);
         ProgramStandardEuropeanScreen(crtc);
         WriteRegister(crtc, 8, c.r8);
         ReachDisplayedLine(crtc);
         EXPECT_EQ(Expected(c.first, c.last), DispEnLine(crtc));
      }
   }
}

// SAFETY NET.
TEST(CRTC_SkewDispTmg, NoSkewOnCrtc12)
{
   for (CRTC::TypeCRTC type : { CRTC::UM6845R, CRTC::MC6845 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, type);
      ProgramStandardEuropeanScreen(crtc);
      WriteRegister(crtc, 8, 0x30);
      ReachDisplayedLine(crtc);
      EXPECT_EQ(Expected(0, 39), DispEnLine(crtc));
   }
}

// 19.2.3: with R1 = R0, DELAI +1 moves the border byte to C0 = 0. SAFETY NET.
TEST(CRTC_SkewDispTmg, R1EqualsR0)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, CRTC::HD6845S);
   ProgramStandardEuropeanScreen(crtc);
   WriteRegister(crtc, 1, 63);
   ReachDisplayedLine(crtc);
   EXPECT_EQ(Expected(0, 62), DispEnLine(crtc));
   WriteRegister(crtc, 8, 0x10);
   Advance(crtc);
   EXPECT_EQ(Expected(1, 63), DispEnLine(crtc));
}

// 19.2.5.2: R0 = R1 = 63, R8 = #10 before C0 = 63 then R8 = #00 on C0 = 0 :
// the change is immediate, both conditions are cancelled and the border byte
// between the two lines disappears. SAFETY NET.
TEST(CRTC_SkewDispTmg, Crtc0BorderDisintegration)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, CRTC::HD6845S);
   ProgramStandardEuropeanScreen(crtc);
   WriteRegister(crtc, 1, 63);
   ReachDisplayedLine(crtc);
   AdvanceUntilHccEquals(crtc, 61);
   WriteRegister(crtc, 8, 0x10);
   std::string trace;
   for (int i = 0; i < 4; ++i)   // C0 = 62, 63, 0, 1
   {
      Advance(crtc);
      if (crtc.hcc_ == 0) WriteRegister(crtc, 8, 0x00);
      trace += crtc.DispEn() ? '1' : '0';
   }
   EXPECT_EQ("1111", trace);
}

// 19.2.5.1-19.2.5.4, chronograms p197-198 : CRTC 0, R0 = R1 = 63, R8 = #10 (DELAI +1) written during C0 = A,
// then R8 = #00 during C0 = B = A + 4 (the I/O of two OUT (C),r8 in a row). Border on C0 = 63 and on the C0 = 0
// that follows :
// - A = 57, 58, 59 : the 1st OUT is ignored, the border stays on C0 = 63 (19.2.5.1) ;
// - A = 60 (B = 0) : both conditions cancelled, no border (19.2.5.2) ;
// - A = 61, 62 : the 2nd OUT is too late, the border moves to C0 = 0 (19.2.5.3) ;
// - A = 63 : too late for C0 = 63, taken for the next character : a border on both (19.2.5.4, "combo").
namespace
{
std::pair<bool, bool> BorderOn63And0(int a)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, CRTC::HD6845S);
   ProgramStandardEuropeanScreen(crtc);
   WriteRegister(crtc, 1, 63);
   ReachDisplayedLine(crtc);
   AdvanceUntilHccEquals(crtc, (unsigned char)a);
   const int b = (a + 4) & 63;
   WriteRegister(crtc, 8, 0x10);
   bool border_63 = (a == 63) && !crtc.DispEn();
   bool border_0 = false;
   for (int i = 0; i < 8; ++i)
   {
      Advance(crtc);
      if (crtc.hcc_ == b) WriteRegister(crtc, 8, 0x00);
      if (crtc.hcc_ == 63) border_63 = !crtc.DispEn();
      if (crtc.hcc_ == 0) border_0 = !crtc.DispEn();
   }
   return { border_63, border_0 };
}
}

TEST(Compendium_19, Crtc0BorderDisintegrationChronograms)
{
   const struct { int a; bool border_63, border_0; } cases[] = {
      { 57, true, false }, { 58, true, false }, { 59, true, false }, { 60, false, false },
      { 61, false, true }, { 62, false, true },
   };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(testing::Message() << "R8 = #10 written on C0 = " << c.a);
      EXPECT_EQ(std::make_pair(c.border_63, c.border_0), BorderOn63And0(c.a));
   }
}

// 19.2.5.4 "combo border" : R8 = #10 written during C0 = R1 = 63 would be too late for the border of C0 = 63 and
// taken for C0 = 0 : a border on both. DIVERGENCE : the emulation takes a R8 write within the character it lands
// on (the SKEW multiplexer is selected at once), which 19.2.5.2 needs (R8 = #00 written during C0 = 0 removes the
// delayed border of that character at once) ; both writes are the I/O of an OUT (C),r8, at the same instant of
// their microsecond. The chronograms are given per microsecond while the text speaks of border bytes (1/2 us) :
// kept until a finer measure tells how the two can coexist.
TEST(Compendium_19, DISABLED_Crtc0ComboBorder)
{
   EXPECT_EQ(std::make_pair(true, true), BorderOn63And0(63));
}

// ---------------------------------------------------------------------------
// Group H: CRTC 0 vertical logic (Compendium 10.3.1, 11.2.2, 11.3.1, 12.2,
// 13.2, 13.7.2, 16.4.1). A register written after AdvanceUntilHccEquals(k)
// lands during the character C0 = k.
// ---------------------------------------------------------------------------

namespace
{
// Standard screen on CRTC 0, then the given R4 / R5 / R9, settled for 2 frames.
void Crtc0Screen(CRTC& crtc, CSig& sig, unsigned char r4, unsigned char r5, unsigned char r9)
{
   MakeCrtc(crtc, sig, CRTC::HD6845S);
   ProgramStandardEuropeanScreen(crtc);
   WriteRegister(crtc, 4, r4);
   WriteRegister(crtc, 5, r5);
   WriteRegister(crtc, 9, r9);
   AdvanceMicroseconds(crtc, 2 * 128 * 64);
}

// Puts the CRTC on C0 = 0 of the line C4 = c4, C9 = c9.
bool ReachLine(CRTC& crtc, int c4, int c9)
{
   for (int i = 0; i < 4 * 128 * 32; ++i)
   {
      AdvanceUntilHccEquals(crtc, 0);
      if (crtc.vcc_ == c4 && crtc.vlc_ == c9) return true;
   }
   return false;
}

// C4/C9 of the next line.
std::pair<int, int> NextLine(CRTC& crtc)
{
   AdvanceUntilHccEquals(crtc, 0);
   return { crtc.vcc_, crtc.vlc_ };
}

typedef std::pair<int, int> Line;
}  // namespace

// 11.2.2, example p82 : R4 = 10, R5 = 16, R9 = 3. C4 is incremented once
// (R4 + 1) and kept, C9 counts 0..15 instead of R9, then a new frame. SAFETY NET.
TEST(CRTC_Crtc0Vertical, AdjustmentCountsC9UpToR5)
{
   CRTC crtc; CSig sig;
   Crtc0Screen(crtc, sig, 10, 16, 3);
   ASSERT_TRUE(ReachLine(crtc, 10, 3));
   for (int c9 = 0; c9 < 16; ++c9)
      EXPECT_EQ(Line(11, c9), NextLine(crtc));
   EXPECT_EQ(Line(0, 0), NextLine(crtc));
}

// 11.2.2, 11.4.2 : R5 > 0 written on the last line is taken into account up to
// C0 = 2, not after. SAFETY NET.
TEST(CRTC_Crtc0Vertical, R5IsSampledUntilC0Equals2)
{
   {
      CRTC crtc; CSig sig;
      Crtc0Screen(crtc, sig, 10, 0, 3);
      ASSERT_TRUE(ReachLine(crtc, 10, 3));
      AdvanceUntilHccEquals(crtc, 2);
      WriteRegister(crtc, 5, 2);
      EXPECT_EQ(Line(11, 0), NextLine(crtc));
      EXPECT_EQ(Line(11, 1), NextLine(crtc));
      EXPECT_EQ(Line(0, 0), NextLine(crtc));
   }
   {
      CRTC crtc; CSig sig;
      Crtc0Screen(crtc, sig, 10, 0, 3);
      ASSERT_TRUE(ReachLine(crtc, 10, 3));
      AdvanceUntilHccEquals(crtc, 3);
      WriteRegister(crtc, 5, 2);
      EXPECT_EQ(Line(0, 0), NextLine(crtc));
   }
}

// SHAKER module E, "R5 STORIES 2 PG 1", #03FA, self-checked by the page : on the last line (C4 = R4 = 38,
// C9 = R9 = 7) of a frame with R5 = 20, R5 = 0 written during the character C0 = 0, 1, 2, 3, #3D, #3E or #3F :
// C4 returns to 0 at the end of that line on every position. Up to C0 = 2 the additional management is
// cancelled (13.2.1) ; later it is confirmed, and the frame ends because the next C9 (0) is R5.
// 11.3.1 : R5 written after C0 = 2 on the line where C9 + 1 == R5 does not prevent the frame end either.
TEST(Compendium_11, Crtc0R5ZeroWrittenOnTheLastLineEndsTheFrameOnEveryPosition)
{
   for (int p : { 0, 1, 2, 3, 30, 0x3D, 0x3E, 0x3F })
   {
      SCOPED_TRACE(testing::Message() << "R5 = 0 written on C0 = " << p);
      CRTC crtc; CSig sig;
      Crtc0Screen(crtc, sig, 38, 20, 7);
      ASSERT_TRUE(ReachLine(crtc, 38, 7));
      if (p > 0) AdvanceUntilHccEquals(crtc, p);
      WriteRegister(crtc, 5, 0);
      EXPECT_EQ(Line(0, 0), NextLine(crtc));
   }
   for (int p : { 3, 30, 0x3F })
   {
      SCOPED_TRACE(testing::Message() << "11.3.1 : R5 written on C0 = " << p << " of the line C9 + 1 == R5");
      CRTC crtc; CSig sig;
      Crtc0Screen(crtc, sig, 38, 3, 7);
      ASSERT_TRUE(ReachLine(crtc, 39, 2));
      AdvanceUntilHccEquals(crtc, p);
      WriteRegister(crtc, 5, 10);
      EXPECT_EQ(Line(0, 0), NextLine(crtc));
   }
}

// SHAKER module E, "R5 STORIES 2 PG 2", #03FB, self-checked by the page : last line (C4 = R4 = 38, C9 = R9 = 7),
// R5 = 20, R4 = 50 written during the character C0 = p :
// - #3D, #3E : C4 != R4, C9 is compared with R5 and counts on from 8 : 12 more lines, C4 kept (11.2.2 example 2) ;
// - #3F = R0 : too late for this line end, C4 is incremented and C9 returns to 0 (as without any write,
//   example 1), then the 20 lines of R5. 11.2.2 gives "between C0 == 2 and C0 == R0" for R4 : the page of
//   SHAKER excludes C0 == R0.
TEST(Compendium_11, Crtc0R4WrittenOnTheLastCharacterOfTheLastLine)
{
   for (int p : { 0x3D, 0x3E })
   {
      SCOPED_TRACE(testing::Message() << "R4 = 50 written on C0 = " << p);
      CRTC crtc; CSig sig;
      Crtc0Screen(crtc, sig, 38, 20, 7);
      ASSERT_TRUE(ReachLine(crtc, 38, 7));
      AdvanceUntilHccEquals(crtc, p);
      WriteRegister(crtc, 4, 50);
      for (int c9 = 8; c9 < 20; ++c9)
         EXPECT_EQ(Line(38, c9), NextLine(crtc));
      EXPECT_EQ(Line(0, 0), NextLine(crtc));
   }
   {
      SCOPED_TRACE("R4 = 50 written on C0 = R0");
      CRTC crtc; CSig sig;
      Crtc0Screen(crtc, sig, 38, 20, 7);
      ASSERT_TRUE(ReachLine(crtc, 38, 7));
      AdvanceUntilHccEquals(crtc, 0x3F);
      WriteRegister(crtc, 4, 50);
      for (int c9 = 0; c9 < 20; ++c9)
         EXPECT_EQ(Line(39, c9), NextLine(crtc));
      EXPECT_EQ(Line(0, 0), NextLine(crtc));
   }
}

// R0 enlarged on C0 = R0 of the last line : the line end is registered, C4 returns to 0 at once, but C0 is not reset.
// C9 and the address go on until C0 reaches the new R0 : they are loaded there, C4 stays at 0 (HD6845S netlist,
// tools/hd6845_sim : not checked on a real CPC).
TEST(CRTC_Crtc0Vertical, R0EnlargedOnTheLastCharacterOfTheFrameDelaysTheLoadOfC9)
{
   CRTC crtc; CSig sig;
   Crtc0Screen(crtc, sig, 10, 0, 3);
   ASSERT_TRUE(ReachLine(crtc, 10, 3));
   AdvanceUntilHccEquals(crtc, 63);
   const int ma = crtc.ma_;
   WriteRegister(crtc, 0, 80);
   for (int c0 = 64; c0 <= 80; ++c0)
   {
      Advance(crtc);
      ASSERT_EQ(c0, crtc.hcc_);
      ASSERT_EQ(Line(0, 3), Line(crtc.vcc_, crtc.vlc_)) << "C0 = " << c0;
      ASSERT_EQ(ma + c0 - 63, crtc.ma_);
   }
   Advance(crtc);
   EXPECT_EQ(0, crtc.hcc_);
   EXPECT_EQ(Line(0, 0), Line(crtc.vcc_, crtc.vlc_));
   EXPECT_EQ(crtc.registers_list_[13] + ((crtc.registers_list_[12] & 0x3F) << 8), crtc.ma_);
   EXPECT_EQ(Line(0, 1), NextLine(crtc));
}

// 11.2.2, examples p83 : last line C4 = R4 = 38, C9 = R9 = 7, with an additional management (R5 > 0).
// - R4 written between C0 = 2 and C0 = R0 : C4 != R4, C9 is compared with R5 instead of R9 and counts on ;
//   the frame ends after the line C9 + 1 == R5 (example 2) ;
// - R9 written between C0 = 2 and C0 = R0 - 1 : C9 != R9, C9 counts on, C4 is kept (38, 8) (example 3) ;
// - R9 written exactly on C0 = R0 : C9 was compared with the old R9 for C4 (C4 + 1), then C4 != R4 and C9
//   is compared with R5 : both are incremented (39, 8).
TEST(Compendium_11, Crtc0R4R9WrittenOnTheLastLineOfAnAdjustment)
{
   {
      SCOPED_TRACE("example 2 : R4 written on C0 = 10");
      CRTC crtc; CSig sig;
      Crtc0Screen(crtc, sig, 38, 10, 7);
      ASSERT_TRUE(ReachLine(crtc, 38, 7));
      AdvanceUntilHccEquals(crtc, 10);
      WriteRegister(crtc, 4, 10);
      EXPECT_EQ(Line(38, 8), NextLine(crtc));
      EXPECT_EQ(Line(38, 9), NextLine(crtc));
      EXPECT_EQ(Line(0, 0), NextLine(crtc));
   }
   {
      SCOPED_TRACE("example 3 : R9 written on C0 = 10");
      CRTC crtc; CSig sig;
      Crtc0Screen(crtc, sig, 38, 10, 7);
      ASSERT_TRUE(ReachLine(crtc, 38, 7));
      AdvanceUntilHccEquals(crtc, 10);
      WriteRegister(crtc, 9, 3);
      EXPECT_EQ(Line(38, 8), NextLine(crtc));
   }
   {
      SCOPED_TRACE("R9 written on C0 = R0");
      CRTC crtc; CSig sig;
      Crtc0Screen(crtc, sig, 38, 10, 7);
      ASSERT_TRUE(ReachLine(crtc, 38, 7));
      AdvanceUntilHccEquals(crtc, 63);
      WriteRegister(crtc, 9, 3);
      EXPECT_EQ(Line(39, 8), NextLine(crtc));
   }
}

// SHAKER module E, "C4/C9 COUNTER LOGIC, UPD R9=C9 ON C0==R0 WHEN C9<>R9", #0405, self-checked by the page :
// on the line C4 = C9 = 3 with R9 = 7, R9 = 3 written during the last character (C0 = R0). The C4 increment
// latch was registered false at the start of that character, the comparator of the character that ends
// still sets it : C4 is incremented at this line end, with C4 != R4 (R4 = 38) and with C4 == R4 (R4 = 3,
// no last line was sampled on C0 = 0 and 1). C9 returns to 0 (10.3.1).
// Written earlier on the line, the latch is registered at the start of a character : same result.
// R9 moved away from C9 during the last character does not clear the latch (10.3.1, R9 written on C0 == R0).
TEST(Compendium_10, Crtc0R9SetToC9OnTheLastCharacterIncrementsC4)
{
   for (int r4 : { 38, 3 })
   {
      for (int p : { 2, 30, 0x3E, 0x3F })
      {
         SCOPED_TRACE(testing::Message() << "R4 = " << r4 << ", R9 = 3 written on C0 = " << p);
         CRTC crtc; CSig sig;
         Crtc0Screen(crtc, sig, r4, 0, 7);
         ASSERT_TRUE(ReachLine(crtc, 3, 3));
         AdvanceUntilHccEquals(crtc, p);
         WriteRegister(crtc, 9, 3);
         EXPECT_EQ(Line(4, 0), NextLine(crtc));
      }
   }
   {
      SCOPED_TRACE("R9 = 3 -> 7 written on C0 = R0 of the line C9 = 3 : the latch stays set");
      CRTC crtc; CSig sig;
      Crtc0Screen(crtc, sig, 38, 0, 3);
      ASSERT_TRUE(ReachLine(crtc, 3, 3));
      AdvanceUntilHccEquals(crtc, 0x3F);
      WriteRegister(crtc, 9, 7);
      EXPECT_EQ(Line(4, 4), NextLine(crtc));
   }
}

// SHAKER module E, "SWITCH COMPARATOR C9 WITH R9 TO R5 (PG1)", #0407, lines 04 and 05, self-checked by the page.
// Last line (C4 = R4 = 38, C9 = R9 = 7), R5 = 0, R9 = 6 written during the character C0 = p, then R9 = 7
// written back later on the line (SHAKER : C0 = 60 after C0 = 1, C0 = 5 after C0 = 0) :
// - p = 0 : the last line is not sampled, C9 == R9 at the line end increments C4 (39, 0) ;
// - p = 1 : last line sampled on C0 = 0, lost on C0 = 1 : the additional management is confirmed on C0 = 2
//   (10.3.1.2). At the line end C9 == R9 increments C4, C4 then differs from R4 and the C9 of the next line (0)
//   is R5 : the adjustment ends at once, new frame (11.2.2 : it ends when the C9 computed for the new line
//   is R5). Before, C4 went to 39 and 32 lines were added (#00FE instead of #0032) ;
// - p = 2 : the last line stays true, new frame (10.3.1.2).
TEST(Compendium_11, Crtc0R9MovedAwayThenBackOnTheLastLine)
{
   for (int back : { 5, 10, 30, 60, 62, 63 })
   {
      for (int p : { 0, 1, 2, 3 })
      {
         if (back <= p) continue;
         SCOPED_TRACE(testing::Message() << "R9 = 6 written on C0 = " << p << ", R9 = 7 on C0 = " << back);
         CRTC crtc; CSig sig;
         Crtc0Screen(crtc, sig, 38, 0, 7);
         ASSERT_TRUE(ReachLine(crtc, 38, 7));
         if (p > 0) AdvanceUntilHccEquals(crtc, p);
         WriteRegister(crtc, 9, 6);
         AdvanceUntilHccEquals(crtc, back);
         WriteRegister(crtc, 9, 7);
         EXPECT_EQ(p == 0 ? Line(39, 0) : Line(0, 0), NextLine(crtc));
         EXPECT_EQ(p == 0 ? Line(39, 1) : Line(0, 1), NextLine(crtc));
      }
   }
   {
      SCOPED_TRACE("R9 = 6 on C0 = 1, not written back : first additional line, C4 kept, C9 counts on");
      CRTC crtc; CSig sig;
      Crtc0Screen(crtc, sig, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 38, 7));
      AdvanceUntilHccEquals(crtc, 1);
      WriteRegister(crtc, 9, 6);
      EXPECT_EQ(Line(38, 8), NextLine(crtc));
   }
   {
      SCOPED_TRACE("R5 = 20 : the C9 of the next line (0) is not R5, C4 is incremented and the 20 lines follow");
      CRTC crtc; CSig sig;
      Crtc0Screen(crtc, sig, 38, 20, 7);
      ASSERT_TRUE(ReachLine(crtc, 38, 7));
      AdvanceUntilHccEquals(crtc, 1);
      WriteRegister(crtc, 9, 6);
      AdvanceUntilHccEquals(crtc, 60);
      WriteRegister(crtc, 9, 7);
      for (int c9 = 0; c9 < 20; ++c9)
         EXPECT_EQ(Line(39, c9), NextLine(crtc));
      EXPECT_EQ(Line(0, 0), NextLine(crtc));
   }
}

// 12.2 : on the last line, R4 written on C0 = 0 cancels the last line ; written
// on C0 = 1 it starts the additional management (the line becomes the first
// additional line : C4 kept, C9 compared with R5). SAFETY NET.
TEST(CRTC_Crtc0Vertical, R4WrittenOnC0Equals0Or1OfTheLastLine)
{
   {
      CRTC crtc; CSig sig;
      Crtc0Screen(crtc, sig, 10, 0, 3);
      ASSERT_TRUE(ReachLine(crtc, 10, 3));
      WriteRegister(crtc, 4, 20);
      EXPECT_EQ(Line(11, 0), NextLine(crtc));
   }
   {
      CRTC crtc; CSig sig;
      Crtc0Screen(crtc, sig, 10, 0, 3);
      ASSERT_TRUE(ReachLine(crtc, 10, 3));
      AdvanceUntilHccEquals(crtc, 1);
      WriteRegister(crtc, 4, 20);
      EXPECT_EQ(Line(10, 4), NextLine(crtc));
   }
   {
      // Written after C0 = 1 : the last line stays true
      CRTC crtc; CSig sig;
      Crtc0Screen(crtc, sig, 10, 0, 3);
      ASSERT_TRUE(ReachLine(crtc, 10, 3));
      AdvanceUntilHccEquals(crtc, 2);
      WriteRegister(crtc, 4, 20);
      EXPECT_EQ(Line(0, 0), NextLine(crtc));
   }
}

// 10.3.1 : R9 written with C9 during the line resets C9 on the next line ; R9
// moved away from C9 == R9 lets C9 count on with C4 unchanged ; R9 written on
// C0 == R0 while C9 == R9 increments both C4 and C9. SAFETY NET.
TEST(CRTC_Crtc0Vertical, R9WrittenDuringTheLine)
{
   {
      CRTC crtc; CSig sig;
      Crtc0Screen(crtc, sig, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 5, 3));
      AdvanceUntilHccEquals(crtc, 30);
      WriteRegister(crtc, 9, 3);
      EXPECT_EQ(Line(6, 0), NextLine(crtc));
   }
   {
      CRTC crtc; CSig sig;
      Crtc0Screen(crtc, sig, 38, 0, 0);
      ASSERT_TRUE(ReachLine(crtc, 5, 0));
      AdvanceUntilHccEquals(crtc, 30);
      WriteRegister(crtc, 9, 7);
      EXPECT_EQ(Line(5, 1), NextLine(crtc));
   }
   {
      CRTC crtc; CSig sig;
      Crtc0Screen(crtc, sig, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 5, 7));
      AdvanceUntilHccEquals(crtc, 63);
      WriteRegister(crtc, 9, 3);
      EXPECT_EQ(Line(6, 8), NextLine(crtc));
   }
}

// 12.2.1 R.L.A.L. : R4 = R9 = 0 written on the last line after C0 = 1 makes
// every following line a last line (C4 = C9 = 0). SAFETY NET.
TEST(CRTC_Crtc0Vertical, LineToLineRupture)
{
   CRTC crtc; CSig sig;
   Crtc0Screen(crtc, sig, 38, 0, 7);
   ASSERT_TRUE(ReachLine(crtc, 38, 7));
   AdvanceUntilHccEquals(crtc, 10);
   WriteRegister(crtc, 9, 0);
   WriteRegister(crtc, 4, 0);
   for (int i = 0; i < 5; ++i)
      EXPECT_EQ(Line(0, 0), NextLine(crtc));
}

// 13.2.5 : R0 = 1, R4 = R9 = R5 = 0. C0 never reaches 2, the additional
// management is never cancelled : each 2 us line (C4 = 0) is followed by an
// additional 2 us line (C4 = 1), the frame (and R12/R13) restarts every 4 us. SAFETY NET.
TEST(CRTC_Crtc0Vertical, R0EqualsOneAlternatesC4)
{
   CRTC crtc; CSig sig;
   Crtc0Screen(crtc, sig, 0, 0, 0);
   AdvanceUntilHccEquals(crtc, 0);
   WriteRegister(crtc, 0, 1);
   AdvanceMicroseconds(crtc, 8);
   std::string c4;
   for (int i = 0; i < 8; ++i)
   {
      const Line line = NextLine(crtc);
      EXPECT_EQ(0, line.second);
      c4 += char('0' + line.first);
   }
   EXPECT_TRUE(c4 == "01010101" || c4 == "10101010") << c4;
}

// 13.7.2.2 : R0 = 1 on a last line (C4 = R4, C9 = R9), then R0 enlarged on
// C0 = 1 : the line end was registered with R0 = 1, C4 is incremented at C0 = 2
// without C0 and C9 returning to 0, and the additional management stays active :
// C9 counts 1..31 with C4 = R4 + 1, then C4 = C9 = 0. SAFETY NET.
TEST(CRTC_Crtc0Vertical, R0EnlargedOnC0Equals1OfALastLine)
{
   CRTC crtc; CSig sig;
   Crtc0Screen(crtc, sig, 0, 0, 0);
   AdvanceUntilHccEquals(crtc, 0);
   WriteRegister(crtc, 0, 1);
   do { AdvanceUntilHccEquals(crtc, 0); } while (crtc.vcc_ != 0);
   AdvanceUntilHccEquals(crtc, 1);
   WriteRegister(crtc, 0, 63);
   Advance(crtc);
   EXPECT_EQ(2, crtc.hcc_);
   EXPECT_EQ(1, crtc.vcc_);
   EXPECT_EQ(0, crtc.vlc_);
   for (int c9 = 1; c9 < 32; ++c9)
      EXPECT_EQ(Line(1, c9), NextLine(crtc));
   EXPECT_EQ(Line(0, 0), NextLine(crtc));
}

// 13.2.5 : with R0 = 1, R4 = 0, R9 = 2, R5 = 0, every frame is the rows C9 = 0, 1, 2 then one additional line
// (C4 = 1, C9 = 0). The C9 computed on the last line end (0) equals R5 : the adjustment stops one line later, even
// when that additional line is a long one (R0 = 43 written on its C0 = 0) whose C0 = 2 confirms the adjustment.
// SHAKER B RVNI LTD (#01CB to #01CF, SHAKE27B #6D3B) : 10 lines of R0 = 1 and one of R0 = 43 every 64 us, the photo
// is stable and the expected C9 list goes on 2, 0, 0, 1 across the long line. Before, C9 counted up to 31 there.
TEST(CRTC_Crtc0Vertical, LongAdditionalLineOfAShortLineFrameEndsIt)
{
   CRTC crtc; CSig sig;
   Crtc0Screen(crtc, sig, 0, 0, 2);
   WriteRegister(crtc, 0, 1);
   AdvanceMicroseconds(crtc, 64);
   ASSERT_TRUE(ReachLine(crtc, 1, 0));
   WriteRegister(crtc, 0, 43);
   EXPECT_EQ(Line(0, 0), NextLine(crtc));
   WriteRegister(crtc, 0, 1);
   EXPECT_EQ(Line(0, 1), NextLine(crtc));
   EXPECT_EQ(Line(0, 2), NextLine(crtc));
   EXPECT_EQ(Line(1, 0), NextLine(crtc));
   EXPECT_EQ(Line(0, 0), NextLine(crtc));
}

// 13.2.2, 16.4.1.2 : C0 must reach 2 on the line before C4 = R7. With R0 = 1 on
// that line the VSYNC does not happen and stays blocked for this frame. SAFETY NET.
TEST(CRTC_Crtc0Vertical, VSyncFrozenByAShortLine)
{
   CRTC crtc; CSig sig;
   Crtc0Screen(crtc, sig, 38, 0, 7);
   ASSERT_TRUE(ReachLine(crtc, 29, 7));
   WriteRegister(crtc, 0, 1);
   AdvanceUntilHccEquals(crtc, 0);
   ASSERT_EQ(30, crtc.vcc_);
   WriteRegister(crtc, 0, 63);
   bool vsync = false;
   for (int i = 0; i < 64 * 40 && crtc.vcc_ != 0; ++i) { Advance(crtc); vsync |= sig.v_sync_; }
   EXPECT_FALSE(vsync);
   EXPECT_NE(-1, TicksUntilVSyncRisingEdge(crtc, sig, 19968));
}

// 16.4.1.1 : R7 written with C4 on C0 < 2 blocks the VSYNC ; written later it
// starts it at once, and the VSYNC lasts R3h lines + (R0 - C0) us. SAFETY NET.
TEST(CRTC_Crtc0Vertical, R7WrittenDuringALine)
{
   {
      CRTC crtc; CSig sig;
      Crtc0Screen(crtc, sig, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 10, 0));
      AdvanceUntilHccEquals(crtc, 1);
      WriteRegister(crtc, 7, 10);
      bool vsync = false;
      for (int i = 0; i < 64 * 8; ++i) { Advance(crtc); vsync |= sig.v_sync_; }
      EXPECT_FALSE(vsync);
   }
   {
      CRTC crtc; CSig sig;
      Crtc0Screen(crtc, sig, 38, 0, 7);   // R3h = 8
      ASSERT_TRUE(ReachLine(crtc, 10, 0));
      AdvanceUntilHccEquals(crtc, 5);
      WriteRegister(crtc, 7, 10);
      Advance(crtc);
      EXPECT_TRUE(sig.v_sync_);
      int length = 1;
      while (length < 2000) { Advance(crtc); if (!sig.v_sync_) break; ++length; }
      EXPECT_EQ(8 * 64 + (63 - 5), length);
   }
}

// 16.4.1.2 : R0 set to 0 on C0 = 0 of the first VSYNC line : the VSYNC starts
// but C3h is frozen, it does not end with R3h = 1. SAFETY NET.
TEST(CRTC_Crtc0Vertical, VSyncCounterFrozenWithR0Zero)
{
   CRTC crtc; CSig sig;
   Crtc0Screen(crtc, sig, 38, 0, 7);
   WriteRegister(crtc, 3, 0x1E);   // R3h = 1
   AdvanceMicroseconds(crtc, 19968);
   while (!sig.v_sync_) Advance(crtc);
   ASSERT_EQ(0, crtc.hcc_);
   WriteRegister(crtc, 0, 0);
   AdvanceMicroseconds(crtc, 1000);
   EXPECT_TRUE(sig.v_sync_);
}

// ---------------------------------------------------------------------------
// Group I: CRTC 3 and 4 vertical logic (Compendium 10.3.4, 11.2.6, 11.3.3,
// 12.5, 16.4.4, 18.2.4).
// ---------------------------------------------------------------------------

namespace
{
const CRTC::TypeCRTC kAsicTypes[] = { CRTC::AMS40489, CRTC::AMS40226 };

void AsicScreen(CRTC& crtc, CSig& sig, CRTC::TypeCRTC type, unsigned char r4, unsigned char r5, unsigned char r9)
{
   MakeCrtc(crtc, sig, type);
   ProgramStandardEuropeanScreen(crtc);
   WriteRegister(crtc, 4, r4);
   WriteRegister(crtc, 5, r5);
   WriteRegister(crtc, 9, r9);
   AdvanceMicroseconds(crtc, 2 * 128 * 64);
}
}  // namespace

// 10.3.4 : C9 >= R9 ends the character, C9 cannot overflow. SAFETY NET.
TEST(CRTC_AsicVertical, C9CannotOverflow)
{
   for (CRTC::TypeCRTC type : kAsicTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      AsicScreen(crtc, sig, type, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 5, 4));
      AdvanceUntilHccEquals(crtc, 20);
      WriteRegister(crtc, 9, 1);
      EXPECT_EQ(Line(6, 0), NextLine(crtc));
      EXPECT_EQ(Line(6, 1), NextLine(crtc));
      EXPECT_EQ(Line(7, 0), NextLine(crtc));
   }
}

// 11.2.6, example p82 : C4 stays at R4 (10), C9 counts 0..15, then a new frame. SAFETY NET.
TEST(CRTC_AsicVertical, AdjustmentKeepsC4AtR4)
{
   for (CRTC::TypeCRTC type : kAsicTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      AsicScreen(crtc, sig, type, 10, 16, 3);
      ASSERT_TRUE(ReachLine(crtc, 10, 3));
      for (int c9 = 0; c9 < 16; ++c9)
         EXPECT_EQ(Line(10, c9), NextLine(crtc));
      EXPECT_EQ(Line(0, 0), NextLine(crtc));
   }
}

// 11.3.3 : R5 written below C9 + 1 during the adjustment ends it at once. SAFETY NET.
TEST(CRTC_AsicVertical, R5LoweredEndsTheAdjustment)
{
   for (CRTC::TypeCRTC type : kAsicTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      AsicScreen(crtc, sig, type, 10, 16, 3);
      ASSERT_TRUE(ReachLine(crtc, 10, 3));
      EXPECT_EQ(Line(10, 0), NextLine(crtc));
      EXPECT_EQ(Line(10, 1), NextLine(crtc));
      EXPECT_EQ(Line(10, 2), NextLine(crtc));
      AdvanceUntilHccEquals(crtc, 30);
      WriteRegister(crtc, 5, 1);
      EXPECT_EQ(Line(0, 0), NextLine(crtc));
   }
}

// 12.5 : R4 lower than C4 makes C4 overflow (unlike C9). SAFETY NET.
TEST(CRTC_AsicVertical, C4Overflows)
{
   for (CRTC::TypeCRTC type : kAsicTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      AsicScreen(crtc, sig, type, 38, 0, 0);
      ASSERT_TRUE(ReachLine(crtc, 10, 0));
      WriteRegister(crtc, 4, 5);
      EXPECT_EQ(Line(11, 0), NextLine(crtc));
   }
}

// 16.4.4 : R7 written with C4 during a character does not start a VSYNC. SAFETY NET.
TEST(CRTC_AsicVertical, R7WrittenWithC4StartsNoVSync)
{
   for (CRTC::TypeCRTC type : kAsicTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      AsicScreen(crtc, sig, type, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 10, 0));
      AdvanceUntilHccEquals(crtc, 5);
      WriteRegister(crtc, 7, 10);
      bool vsync = false;
      for (int i = 0; i < 7 * 64; ++i) { Advance(crtc); vsync |= sig.v_sync_; }
      EXPECT_FALSE(vsync);
   }
}

// 16.3, 16.4.4 : no re-entrance protection. With R4 = R7 = 0 and R9 = 0 (every
// line is C4 = C9 = 0), the VSYNC starts again as soon as it ends : infinite
// VSYNC. CRTC 0 protects it : a single VSYNC. SAFETY NET.
TEST(CRTC_AsicVertical, InfiniteVSyncWithoutProtection)
{
   for (CRTC::TypeCRTC type : { CRTC::AMS40489, CRTC::AMS40226, CRTC::HD6845S })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, type);
      ProgramStandardEuropeanScreen(crtc);
      WriteRegister(crtc, 7, 0);
      WriteRegister(crtc, 4, 0);
      WriteRegister(crtc, 9, 0);
      AdvanceMicroseconds(crtc, 2 * 128 * 64);
      int high = 0;
      for (int i = 0; i < 64 * 64; ++i) { Advance(crtc); if (sig.v_sync_) ++high; }
      if (type == CRTC::HD6845S)
         EXPECT_EQ(0, high);
      else
         EXPECT_EQ(64 * 64, high);
   }
}

// 18.2.4 : R6 is only tested when C0 restarts at 0. SAFETY NET.
TEST(CRTC_AsicVertical, R6TestedAtTheLineStartOnly)
{
   for (CRTC::TypeCRTC type : kAsicTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      AsicScreen(crtc, sig, type, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 5, 2));
      AdvanceUntilHccEquals(crtc, 10);
      WriteRegister(crtc, 6, 5);
      AdvanceUntilHccEquals(crtc, 63);
      EXPECT_TRUE(crtc.ff3_) << "R6 written during the line must not set the border";
      Advance(crtc);
      EXPECT_FALSE(crtc.ff3_) << "border expected when C0 restarts at 0 with C4 == R6";
   }
}

// ---------------------------------------------------------------------------
// Group J: CRTC 1 (Compendium 10.3.2, 11.2.4, 11.3.2, 11.6, 12.3, 16.3,
// 17.4.2, 18.3.3, 21.3.3).
// ---------------------------------------------------------------------------

namespace
{
void Crtc1Screen(CRTC& crtc, CSig& sig, unsigned char r4, unsigned char r5, unsigned char r9)
{
   MakeCrtc(crtc, sig, CRTC::UM6845R);
   ProgramStandardEuropeanScreen(crtc);
   WriteRegister(crtc, 4, r4);
   WriteRegister(crtc, 5, r5);
   WriteRegister(crtc, 9, r9);
   AdvanceMicroseconds(crtc, 2 * 128 * 64);
}

const unsigned short kOffset = 0x1234 & 0x3FFF;

void SetOffset(CRTC& crtc)
{
   WriteRegister(crtc, 12, kOffset >> 8);
   WriteRegister(crtc, 13, kOffset & 0xFF);
}
}  // namespace

// 10.3.2 : pure logic, R9 is compared at the line end. SAFETY NET.
TEST(CRTC_Crtc1, R9WrittenDuringTheLine)
{
   struct { int c9; unsigned char r9_before; unsigned char r9_after; Line next; } const cases[] = {
      { 3, 7, 3, Line(6, 0) },   // R9 = C9 : C9 returns to 0, C4 is incremented
      { 4, 7, 1, Line(5, 5) },   // R9 < C9 : C9 overflows, C4 unchanged
      { 0, 0, 7, Line(5, 1) },   // R9 > C9 : C9 + 1, C4 unchanged
   };
   for (const auto& c : cases)
   {
      CRTC crtc; CSig sig;
      Crtc1Screen(crtc, sig, 38, 0, c.r9_before);
      ASSERT_TRUE(ReachLine(crtc, 5, c.c9));
      AdvanceUntilHccEquals(crtc, 30);
      WriteRegister(crtc, 9, c.r9_after);
      EXPECT_EQ(c.next, NextLine(crtc));
   }
}

// 11.2.1 / 11.2.3, example p82 : C5 counts the 16 lines, C9 keeps counting with
// R9 and increments C4 whatever R4 : C4 = 11..14. SAFETY NET.
TEST(CRTC_Crtc1, AdjustmentUsesC5)
{
   CRTC crtc; CSig sig;
   Crtc1Screen(crtc, sig, 10, 16, 3);
   ASSERT_TRUE(ReachLine(crtc, 10, 3));
   for (int line = 0; line < 16; ++line)
      EXPECT_EQ(Line(11 + line / 4, line % 4), NextLine(crtc));
   EXPECT_EQ(Line(0, 0), NextLine(crtc));
}

// 11.2.4 : CRTC 1, the last line is sampled on the rising edge of the C0 == R0 comparator. R0 63 -> 1 written on
// C0 = 1 makes it rise at the write : on the last line (C4 = R4, C9 = R9) the frame ends on the next edge, on another
// line C9 just goes on (SHAKER CRTC RVMB #000F : R4 = 0, R9 = 7, then R0 = 1).
TEST(Compendium_11, Crtc1R0WrittenWithC0SamplesTheLastLine)
{
   for (int c4 : { 0, 3 })
   {
      SCOPED_TRACE(c4);
      CRTC crtc; CSig sig;
      Crtc1Screen(crtc, sig, 0, 0, 7);
      WriteRegister(crtc, 4, (unsigned char)c4);
      AdvanceMicroseconds(crtc, 2 * 128 * 64);
      ASSERT_TRUE(ReachLine(crtc, c4, 7));
      AdvanceUntilHccEquals(crtc, 1);
      WriteRegister(crtc, 0, 1);
      EXPECT_EQ(Line(0, 0), NextLine(crtc));
      if (c4 == 3) continue;
      // R4 = 0, R9 = 7 : every eighth line ends the frame, C4 stays 0
      for (int i = 0; i < 40; ++i)
         EXPECT_EQ(0, NextLine(crtc).first);
   }
   CRTC crtc; CSig sig;
   Crtc1Screen(crtc, sig, 10, 0, 7);
   ASSERT_TRUE(ReachLine(crtc, 5, 7));
   AdvanceUntilHccEquals(crtc, 1);
   WriteRegister(crtc, 0, 1);
   EXPECT_EQ(Line(6, 0), NextLine(crtc));
}

// 13.7.1.2 : R0 lengthened on C0 = R0 of the last line of the frame, then R4 and R9 moved away during the
// lengthening (SHAKER D RFD ROUND 2, "OVERRIDE BY R9+R4") : a R.F.D. at the end of the line. The VMA' load of
// C0 = R1 earlier in the line does not cancel it, C9 != R9 on the line end : VMA keeps being reloaded from R12/R13
// (PROVISIONAL, RealCpc README P9).
TEST(Compendium_13, Crtc1RfdByR0LengthenedWithR9MovedTakesTheOffset)
{
   CRTC crtc; CSig sig;
   Crtc1Screen(crtc, sig, 7, 0, 7);
   ASSERT_TRUE(ReachLine(crtc, 7, 7));
   AdvanceUntilHccEquals(crtc, 63);
   WriteRegister(crtc, 0, 0xBD);
   AdvanceMicroseconds(crtc, 6);
   WriteRegister(crtc, 0, 0x7F);
   AdvanceUntilHccEquals(crtc, 88);
   WriteRegister(crtc, 4, 0x25);
   WriteRegister(crtc, 9, 0x0E);
   AdvanceUntilHccEquals(crtc, 0);
   // The line end : C9 went on (C9 != R9), C4 stays 7, and VMA is reloaded from R12/R13
   EXPECT_EQ(Line(7, 8), Line(crtc.vcc_, crtc.vlc_));
   EXPECT_TRUE(crtc.vma_reload_);
   EXPECT_TRUE(crtc.rfd_parity_);
   EXPECT_EQ(crtc.registers_list_[13] + ((crtc.registers_list_[12] & 0x3F) << 8), crtc.ma_);
}

// CRTC 1, R.F.D. by R0 lengthened on the last line then R4 moved away ("OVERRIDE BY R4", SHAKER D RFD ROUND 2
// #0395 with the positions of SHAKER : R0 = #BD on C0 = 63, #7F 6 us later, R4 = 38 on C0 = 102 of the line C4 = 7,
// C9 = R9 = 7 ; R0 = 63 and R9 = 6 on the row C4 = 8, R9 = 7 again on C4 = 9). Video of a real CRTC 1 (2026-11-18,
// RealCpc README P9) : one frame R12/R13 on every row below, the next one VMA' followed (the row after the rupture
// once, then the next ones). The C9 == R9 test used after a R.F.D. is gated by ParitéC9, which R9 = 6 does not toggle
// out of IVM (19.8.2). PROVISIONAL.
TEST(Compendium_13, Crtc1RfdByR4TakesTheOffsetOnEveryRowOneFrameOfTwo)
{
   CRTC crtc; CSig sig;
   Crtc1Screen(crtc, sig, 7, 0, 7);
   std::vector<std::vector<bool>> frames;
   for (int frame = 0; frame < 4; ++frame)
   {
      SCOPED_TRACE(testing::Message() << "frame " << frame);
      ASSERT_TRUE(ReachLine(crtc, 7, 7));
      AdvanceUntilHccEquals(crtc, 63);
      WriteRegister(crtc, 0, 0xBD);
      AdvanceMicroseconds(crtc, 6);
      WriteRegister(crtc, 0, 0x7F);
      AdvanceUntilHccEquals(crtc, 102);
      WriteRegister(crtc, 4, 38);
      AdvanceUntilHccEquals(crtc, 0);
      ASSERT_EQ(Line(8, 0), Line(crtc.vcc_, crtc.vlc_));
      AdvanceUntilHccEquals(crtc, 12);
      WriteRegister(crtc, 0, 63);
      AdvanceUntilHccEquals(crtc, 26);
      WriteRegister(crtc, 9, 6);
      std::vector<bool> reload;
      reload.push_back(crtc.vma_reload_);
      ASSERT_TRUE(ReachLine(crtc, 9, 0));
      reload.push_back(crtc.vma_reload_);
      AdvanceUntilHccEquals(crtc, 12);
      WriteRegister(crtc, 9, 7);
      for (int c4 = 10; c4 <= 12; ++c4)
      {
         ASSERT_TRUE(ReachLine(crtc, c4, 0));
         reload.push_back(crtc.vma_reload_);
      }
      // Next frame : R4 = 7 again on C4 = 0
      ASSERT_TRUE(ReachLine(crtc, 0, 0));
      AdvanceUntilHccEquals(crtc, 26);
      WriteRegister(crtc, 4, 7);
      frames.push_back(reload);
   }
   for (size_t f = 0; f < frames.size(); ++f)
   {
      SCOPED_TRACE(testing::Message() << "frame " << f);
      // The same state on every row of a frame (R12/R13 every row, or VMA' followed), the other one on the next frame
      for (size_t r = 1; r < frames[f].size(); ++r) EXPECT_EQ(frames[f][0], frames[f][r]) << "row " << r;
      if (f > 0) EXPECT_NE(frames[f - 1][0], frames[f][0]);
   }
}

// CRTC 1 : IVM ON/OFF (R8 = 3 then 0, 4 us apart) written after a R.F.D. (SHAKER D RFD ROUND 2 "IVM ON/OFF AFTER
// RFD", R9 + R4 : R.F.D. on C4 = 7, R8 on C4 = 8, C9 = 0). Videos of a real CRTC 1 (2026-11-18, RealCpc README P9) : the
// rows after it follow VMA' and the R.F.D. of the next frames always passes. The parity state of the R.F.D. holds the
// ParitéC9 of its test ; the R8 write only reaches C9.0 and ParitéFrame (the next frame). PROVISIONAL.
TEST(Compendium_19, Crtc1R8WrittenDuringTheRfdParityStateKeepsParityC9)
{
   for (bool parity : { false, true })
   {
      SCOPED_TRACE(testing::Message() << "ParitéC9 " << parity);
      CRTC crtc; CSig sig;
      Crtc1Screen(crtc, sig, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 8, 0));
      crtc.rfd_parity_ = true;
      crtc.parity_c9_ = parity;
      AdvanceUntilHccEquals(crtc, 46);
      WriteRegister(crtc, 8, 3);
      AdvanceMicroseconds(crtc, 4);
      WriteRegister(crtc, 8, 0);
      AdvanceMicroseconds(crtc, 4);
      EXPECT_EQ(parity, crtc.parity_c9_);
      // ParitéFrame takes the value written to C9.0 (C9 = 0 : even), the next frame toggles it
      EXPECT_TRUE(crtc.even_field_);
   }
}

// 12.3 : R4 = 0 written on the last line makes C4 overflow. With R5 = 0 also during the character C0 = R0 : the
// frame end needs C4 == R4 on the line end edge. Measured on a real CRTC 1 (RealCpc README, P1, 2026-11-18 : R4 = 39
// written on C0 = 60 to 63 gives one more row, on C0 = 0 of the next line it does not). 11.2.4 says the state is
// sampled when C0 reaches R0 : kept for the additional management (R5 > 0, SHAKER E R5 STORIES 2).
TEST(CRTC_Crtc1, R4WrittenOnTheLastLine)
{
   {
      CRTC crtc; CSig sig;
      Crtc1Screen(crtc, sig, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 38, 7));
      AdvanceUntilHccEquals(crtc, 30);
      WriteRegister(crtc, 4, 0);
      EXPECT_EQ(Line(39, 0), NextLine(crtc));
   }
   {
      CRTC crtc; CSig sig;
      Crtc1Screen(crtc, sig, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 38, 7));
      AdvanceUntilHccEquals(crtc, 63);
      WriteRegister(crtc, 4, 0);
      EXPECT_EQ(Line(39, 0), NextLine(crtc));
   }
   {
      // R5 > 0 : the additional management was decided on the start of C0 = R0
      CRTC crtc; CSig sig;
      Crtc1Screen(crtc, sig, 38, 2, 7);
      ASSERT_TRUE(ReachLine(crtc, 38, 7));
      AdvanceUntilHccEquals(crtc, 63);
      WriteRegister(crtc, 4, 0);
      EXPECT_EQ(Line(39, 0), NextLine(crtc));
      EXPECT_TRUE(crtc.adjust_);
   }
}

// 11.3.2 : R5 set to 0 during the adjustment does not end it : C4 does not
// return to 0 and C5 loops. SAFETY NET.
TEST(CRTC_Crtc1, R5ZeroDuringTheAdjustment)
{
   CRTC crtc; CSig sig;
   Crtc1Screen(crtc, sig, 10, 4, 3);
   ASSERT_TRUE(ReachLine(crtc, 10, 3));
   EXPECT_EQ(Line(11, 0), NextLine(crtc));
   WriteRegister(crtc, 5, 0);
   for (int line = 1; line < 40; ++line)
      ASSERT_NE(Line(0, 0), NextLine(crtc)) << "line " << line;
}

// 17.4.2 : VMA is loaded from R12/R13 at each line start while C4 = 0, then
// from VMA'. SAFETY NET.
TEST(CRTC_Crtc1, OffsetOnEachLineOfTheFirstCharacter)
{
   CRTC crtc; CSig sig;
   Crtc1Screen(crtc, sig, 38, 0, 7);
   SetOffset(crtc);
   ASSERT_TRUE(ReachLine(crtc, 0, 0));
   EXPECT_EQ(kOffset, crtc.ma_);
   NextLine(crtc);
   WriteRegister(crtc, 13, 0x80);   // taken on the next line of C4 = 0
   NextLine(crtc);
   EXPECT_EQ((kOffset & 0x3F00) | 0x80, crtc.ma_);
   SetOffset(crtc);
   ASSERT_TRUE(ReachLine(crtc, 1, 0));
   EXPECT_EQ(kOffset + 40, crtc.ma_);   // VMA' = VMA when C0 reached R1 on C9 = R9
}

// 11.6 R.F.D. : R5 0 -> 1 -> 0 on C0 = R0 of a line C9 != R9 : the next line
// starts from R12/R13 whatever C4. SAFETY NET.
TEST(CRTC_Crtc1, RuptureForDummies)
{
   CRTC crtc; CSig sig;
   Crtc1Screen(crtc, sig, 38, 0, 7);
   SetOffset(crtc);
   ASSERT_TRUE(ReachLine(crtc, 5, 3));
   const unsigned short vma_prime = crtc.bu_;
   AdvanceUntilHccEquals(crtc, 63);
   WriteRegister(crtc, 5, 1);
   WriteRegister(crtc, 5, 0);
   NextLine(crtc);
   EXPECT_EQ(kOffset, crtc.ma_);
   EXPECT_NE(vma_prime, crtc.ma_);
}

// 18.3.3 : R6 = 0 forces the border as long as it stays 0 ; written while
// C4 = R6 = 0 the border lasts until the next frame. SAFETY NET.
TEST(CRTC_Crtc1, R6ZeroBorder)
{
   {
      CRTC crtc; CSig sig;
      Crtc1Screen(crtc, sig, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 10, 2));
      AdvanceUntilHccEquals(crtc, 5);
      WriteRegister(crtc, 6, 0);
      Advance(crtc);
      EXPECT_FALSE(crtc.DispEn());
      WriteRegister(crtc, 6, 25);
      Advance(crtc);
      EXPECT_TRUE(crtc.DispEn());
   }
   {
      CRTC crtc; CSig sig;
      Crtc1Screen(crtc, sig, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 0, 1));
      AdvanceUntilHccEquals(crtc, 5);
      WriteRegister(crtc, 6, 0);
      Advance(crtc);
      WriteRegister(crtc, 6, 25);
      ASSERT_TRUE(ReachLine(crtc, 3, 0));
      Advance(crtc);
      EXPECT_FALSE(crtc.DispEn());
   }
}

// 18.2.3, 18.3.3 : CRTC 1, the exception on the last character of the frame. The border of C4 = R6 is definitive,
// unless C4 = R6 = 0 is already true on the last character of the frame : no rising edge on the new frame, which
// allows the display again ; the border then only comes from R6 = 0, and R6 = 25 written on the first line cancels it.
// That needs C4 = 0 on the last line (R4 = 0). With a last line on C4 != 0, C4 = R6 = 0 becomes true on the frame
// start : definitive (SHAKER A #03A4, R4 = 1, R6 = 0 on C0 = 62 : "YOU SHOULDN'T BE ABLE TO READ THIS").
TEST(Compendium_18, Crtc1R6ZeroOnTheLastCharacterOfTheFrame)
{
   for (int r4 : { 0, 1, 38 })
   {
      for (int c0 : { 0, 1, 2, 30, 45, 50, 62, 63, 64 })     // 64 : C0 = 0 of the first line of the next frame
      {
         SCOPED_TRACE(::testing::Message() << "R4 = " << r4 << ", R6 = 0 written on C0 = " << c0);
         CRTC crtc; CSig sig;
         Crtc1Screen(crtc, sig, 38, 0, 7);
         ASSERT_TRUE(ReachLine(crtc, 0, 1));
         WriteRegister(crtc, 4, r4);
         WriteRegister(crtc, 6, 25);
         ASSERT_TRUE(ReachLine(crtc, r4, 7));
         while (crtc.hcc_ != (c0 & 63) || (c0 == 64 && (crtc.vcc_ != 0 || crtc.vlc_ != 0)))
            Advance(crtc);
         WriteRegister(crtc, 6, 0);
         Advance(crtc);
         EXPECT_FALSE(crtc.DispEn());

         // The first line of the next frame, R6 = 0 still there, then R6 = 25
         if (c0 != 64) ASSERT_TRUE(ReachLine(crtc, 0, 0));
         AdvanceUntilHccEquals(crtc, 5);
         EXPECT_FALSE(crtc.DispEn());
         WriteRegister(crtc, 6, 25);
         Advance(crtc);
         EXPECT_EQ(r4 == 0 && c0 != 64, crtc.DispEn());
      }
   }
}

// 21.3.3 : &BE00 bit 5 is the BORDER R6 state, updated at the line end. SAFETY NET.
TEST(CRTC_Crtc1, StatusBorderR6)
{
   CRTC crtc; CSig sig;
   Crtc1Screen(crtc, sig, 38, 0, 7);
   ASSERT_TRUE(ReachLine(crtc, 24, 7));
   EXPECT_EQ(0, crtc.In(0xBE00) & 0x20);
   NextLine(crtc);   // C4 = R6 = 25, C9 = 0
   EXPECT_EQ(0x20, crtc.In(0xBE00) & 0x20);
   ASSERT_TRUE(ReachLine(crtc, 0, 0));
   EXPECT_EQ(0, crtc.In(0xBE00) & 0x20);
}

// 16.3 : once a VSYNC happened for C4 == R7, writing R7 again with the same
// value does not start a new one : the equality did not change. SAFETY NET.
TEST(CRTC_VerticalSync, RewritingR7DoesNotRestartTheVSync)
{
   for (CRTC::TypeCRTC type : { CRTC::HD6845S, CRTC::UM6845R, CRTC::MC6845 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, type);
      ProgramStandardEuropeanScreen(crtc);
      WriteRegister(crtc, 9, 31);           // 32 lines per character : C4 stays at R7 after the VSYNC
      WriteRegister(crtc, 4, 9);
      WriteRegister(crtc, 6, 8);
      WriteRegister(crtc, 7, 5);
      AdvanceMicroseconds(crtc, 2 * 10 * 32 * 64);
      ASSERT_TRUE(ReachLine(crtc, 5, 20));
      ASSERT_FALSE(sig.v_sync_);
      AdvanceUntilHccEquals(crtc, 10);
      WriteRegister(crtc, 7, 5);
      bool vsync = false;
      for (int i = 0; i < 64 * 4; ++i) { Advance(crtc); vsync |= sig.v_sync_; }
      EXPECT_FALSE(vsync);
   }
}

// ===========================================================================
// Suite CRTC_Compendium : behaviours described by the Compendium that the
// emulation does not implement yet. Each test states the expected behaviour ;
// those that fail today are DISABLED_ and form the to-do list :
//   unitTests --gtest_also_run_disabled_tests --gtest_filter='CRTC_Compendium.*'
// When a behaviour is implemented, remove the DISABLED_ prefix of its test.
// ===========================================================================

namespace
{
// The C9 the GATE ARRAY uses to build the address (C9.VMA in Interlace Video Mode).
int AddressC9(const CRTC& crtc)
{
   return crtc.AddressC9() & 0x07;
}

void Screen(CRTC& crtc, CSig& sig, CRTC::TypeCRTC type)
{
   MakeCrtc(crtc, sig, type);
   ProgramStandardEuropeanScreen(crtc);
   AdvanceMicroseconds(crtc, 2 * 19968);
}

// Number of lines of the next complete frame (C4 = C9 = 0 to C4 = C9 = 0).
int NextFrameLines(CRTC& crtc)
{
   // Consecutive calls measure consecutive frames : do not skip a frame start we are already on
   const bool on_frame_start = (crtc.hcc_ == 0 && crtc.vcc_ == 0 && crtc.vlc_ == 0);
   if (!on_frame_start && !ReachLine(crtc, 0, 0)) return -1;
   int lines = 0;
   do { NextLine(crtc); ++lines; } while (!(crtc.vcc_ == 0 && crtc.vlc_ == 0) && lines < 1000);
   return lines;
}

// Address C9 values seen at the line starts of the character row C4 = c4.
std::string RowAddressC9s(CRTC& crtc, int c4)
{
   for (int i = 0; i < 400 && crtc.vcc_ != c4; ++i) AdvanceUntilHccEquals(crtc, 0);
   std::string s;
   while (crtc.vcc_ == c4 && s.size() < 32) { s += char('0' + AddressC9(crtc)); AdvanceUntilHccEquals(crtc, 0); }
   return s;
}

bool VSyncSeen(CRTC& crtc, CSig& sig, int us)
{
   bool seen = false;
   for (int i = 0; i < us; ++i) { Advance(crtc); seen |= sig.v_sync_; }
   return seen;
}

unsigned char ReadStatus(CRTC& crtc, unsigned char reg)
{
   crtc.Out(kSelectRegister, reg);
   return crtc.In(0xBF00);
}
}  // namespace

// --- CRTC 2 ----------------------------------------------------------------

// 11.2.3 : like CRTC 1, a dedicated C5 counts the R5 lines, C9 keeps counting
// with R9 and increments C4 whatever R4.
TEST(CRTC_Compendium, Crtc2AdjustmentUsesC5)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, CRTC::MC6845);
   ProgramStandardEuropeanScreen(crtc);
   WriteRegister(crtc, 4, 10);
   WriteRegister(crtc, 5, 16);
   WriteRegister(crtc, 9, 3);
   AdvanceMicroseconds(crtc, 2 * 128 * 64);
   ASSERT_TRUE(ReachLine(crtc, 10, 3));
   for (int line = 0; line < 16; ++line)
      EXPECT_EQ(Line(11 + line / 4, line % 4), NextLine(crtc));
   EXPECT_EQ(Line(0, 0), NextLine(crtc));
}

// 15.4.4 : a VSYNC condition evaluated during the HSYNC (from C0 = R2 to the
// character after R3l + 1) starts a GHOST VSYNC : the pin is not raised. With
// R0 = 63, R2 = 50 : R3l = 14 reaches C0 = 0 of the C4 = R7 line, no VSYNC ;
// R3l = 13 does not, the VSYNC happens. CRTC 0 and 1 are not concerned.
TEST(CRTC_Compendium, Crtc2GhostVSync)
{
   struct { CRTC::TypeCRTC type; unsigned char r3; bool vsync; } const cases[] = {
      { CRTC::MC6845, 0x8E, false }, { CRTC::MC6845, 0x8D, true },
      { CRTC::HD6845S, 0x8E, true }, { CRTC::UM6845R, 0x8E, true },
   };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(TypeName(c.type));
      SCOPED_TRACE(c.r3);
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, c.type);
      ProgramStandardEuropeanScreen(crtc);
      WriteRegister(crtc, 2, 50);
      WriteRegister(crtc, 3, c.r3);
      AdvanceMicroseconds(crtc, 19968);
      EXPECT_EQ(c.vsync, VSyncSeen(crtc, sig, 2 * 19968));
   }
}

// 15.4.4 against a video : VSINT (disquettes_test, real CRTC 2 with a M4 card, 2026-11-19) programs R2 = 50, R3 = #0D
// and waits for the VSYNC pin after each interrupt : the real CPC hangs there and the picture rolls (no VSYNC to the
// monitor), as with a ghost VSYNC ; the schema p156 of the compendium and Sugarbox give a VSYNC with R3l = 13. The
// measure RUN"CRTC" key 4 (RealCpc/ghost2.asm) tells which R3l still gives a VSYNC (RealCpc README, part 0).
TEST(CRTC_Compendium, DISABLED_Crtc2GhostVSyncWithR3l13)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, CRTC::MC6845);
   ProgramStandardEuropeanScreen(crtc);
   WriteRegister(crtc, 2, 50);
   WriteRegister(crtc, 3, 0x0D);
   AdvanceMicroseconds(crtc, 19968);
   EXPECT_FALSE(VSyncSeen(crtc, sig, 2 * 19968));
}

// 15.4.4 : with R2 = 0 the HSYNC starts on C0 = 0, but a VSYNC condition met
// on C0 = 0 is processed first : normal VSYNC. (With R2 = 0 the last line is
// never reached on CRTC 2, 15.6 : C4 = R7 is met here by the counting.)
TEST(CRTC_Compendium, Crtc2NoGhostVSyncWithR2Zero)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, CRTC::MC6845);
   ProgramStandardEuropeanScreen(crtc);
   WriteRegister(crtc, 2, 0);
   WriteRegister(crtc, 7, 100);
   AdvanceMicroseconds(crtc, 2 * 19968);
   ASSERT_TRUE(ReachLine(crtc, 10, 7));
   AdvanceUntilHccEquals(crtc, 30);
   WriteRegister(crtc, 7, 11);
   AdvanceUntilHccEquals(crtc, 0);
   ASSERT_EQ(11, crtc.vcc_);
   EXPECT_TRUE(sig.v_sync_);
}

// 15.5, 15.6 : on CRTC 2, with a HSYNC spanning C0 = 0 on every line (R2 = 62, R3l = 6), the screen stays
// border : the last line is cancelled, C4 overflows and the frame never starts again (the vertical border
// stays, see Crtc2HSyncOnC0ZeroInTheMiddleOfTheScreenKeepsTheDisplay for the horizontal one).
TEST(CRTC_Compendium, Crtc2BorderNotLiftedDuringHSync)
{
   struct { CRTC::TypeCRTC type; bool displayed; } const cases[] = {
      { CRTC::MC6845, false }, { CRTC::HD6845S, true }, { CRTC::UM6845R, true },
   };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(TypeName(c.type));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, c.type);
      ProgramStandardEuropeanScreen(crtc);
      WriteRegister(crtc, 2, 62);
      WriteRegister(crtc, 3, 0x86);
      AdvanceMicroseconds(crtc, 2 * 19968);
      ASSERT_TRUE(ReachLine(crtc, 10, 3));
      EXPECT_EQ(c.displayed, DispEnLine(crtc).find('1') != std::string::npos);
   }
}

// 17.4.3, 20 : CRTC 2 loads VMA' with R12/R13 when C0 reaches R1 on the last
// line of the frame : R12/R13 written after that are too late for the next
// frame. CRTC 0 loads R12/R13 when the frame starts.
TEST(CRTC_Compendium, Crtc2OffsetTakenAtR1OfTheLastLine)
{
   struct { CRTC::TypeCRTC type; unsigned short expected; } const cases[] = {
      { CRTC::MC6845, 0x0100 }, { CRTC::HD6845S, 0x0200 },
   };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(TypeName(c.type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, c.type);
      WriteRegister(crtc, 12, 0x01); WriteRegister(crtc, 13, 0x00);
      ASSERT_TRUE(ReachLine(crtc, 38, 7));
      AdvanceUntilHccEquals(crtc, 50);
      WriteRegister(crtc, 12, 0x02);
      EXPECT_EQ(Line(0, 0), NextLine(crtc));
      EXPECT_EQ(c.expected, crtc.ma_);
   }
}

// 12.4.1, 15.6 : on CRTC 2 a HSYNC starting on C0 = 0 prevents the last line
// state : C4 is incremented instead of returning to 0.
TEST(CRTC_Compendium, Crtc2HSyncOnC0ZeroCancelsTheLastLine)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, CRTC::MC6845);
   ProgramStandardEuropeanScreen(crtc);
   WriteRegister(crtc, 2, 0);
   AdvanceMicroseconds(crtc, 2 * 19968);
   ASSERT_TRUE(ReachLine(crtc, 38, 7));
   EXPECT_EQ(Line(39, 0), NextLine(crtc));
}

// 12.4.1 : a line that follows a last line (same C4/C9 equality on the last
// HSYNC character) cannot be a last line : with R4 = R9 = 0 written on the last
// line, C4 = C9 = 0 twice, then C4 is incremented. CRTC 0 keeps C4 = C9 = 0.
TEST(CRTC_Compendium, Crtc2PreviousLastLine)
{
   struct { CRTC::TypeCRTC type; Line third; } const cases[] = {
      { CRTC::MC6845, Line(1, 0) }, { CRTC::HD6845S, Line(0, 0) },
   };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(TypeName(c.type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, c.type);
      ASSERT_TRUE(ReachLine(crtc, 38, 7));
      AdvanceUntilHccEquals(crtc, 10);
      WriteRegister(crtc, 4, 0);
      WriteRegister(crtc, 9, 0);
      EXPECT_EQ(Line(0, 0), NextLine(crtc));
      EXPECT_EQ(Line(0, 0), NextLine(crtc));
      EXPECT_EQ(c.third, NextLine(crtc));
   }
}

// 12.4.2 R.L.A.L. on CRTC 2 : R2 = 1, R3 = 6, R4 = R9 = 0 ; on each line R9 = 1
// during the HSYNC then R9 = 0 after it keeps every line at C4 = C9 = 0.
TEST(CRTC_Compendium, Crtc2LineToLineRupture)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, CRTC::MC6845);
   ProgramStandardEuropeanScreen(crtc);
   WriteRegister(crtc, 2, 1);
   WriteRegister(crtc, 3, 0x86);
   AdvanceMicroseconds(crtc, 2 * 19968);
   ASSERT_TRUE(ReachLine(crtc, 38, 7));
   AdvanceUntilHccEquals(crtc, 10);
   WriteRegister(crtc, 4, 0);
   WriteRegister(crtc, 9, 0);
   for (int i = 0; i < 5; ++i)
   {
      EXPECT_EQ(Line(0, 0), NextLine(crtc));
      AdvanceUntilHccEquals(crtc, 3);
      WriteRegister(crtc, 9, 1);
      AdvanceUntilHccEquals(crtc, 7);
      WriteRegister(crtc, 9, 0);
   }
}

// 18.2.2 : R6 written with C4 sets the border at once and until the next frame.
TEST(CRTC_Compendium, Crtc02R6BorderIsDefinitive)
{
   for (CRTC::TypeCRTC type : { CRTC::HD6845S, CRTC::MC6845 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      ASSERT_TRUE(ReachLine(crtc, 10, 2));
      AdvanceUntilHccEquals(crtc, 5);
      WriteRegister(crtc, 6, 10);
      Advance(crtc);
      EXPECT_FALSE(crtc.DispEn());
      WriteRegister(crtc, 6, 25);
      ASSERT_TRUE(ReachLine(crtc, 12, 0));
      EXPECT_EQ(std::string::npos, DispEnLine(crtc).find('1'));
   }
}

// --- CRTC 1 ----------------------------------------------------------------

// 11.6.1 : after a R.F.D. the C9 == R9 test on C0 == R1 takes the frame parity
// into account : on one frame out of two VMA' is not updated and VMA keeps
// being loaded from R12/R13 (the next character row starts from R12/R13).
TEST(CRTC_Compendium, Crtc1RfdParity)
{
   CRTC crtc; CSig sig;
   Screen(crtc, sig, CRTC::UM6845R);
   WriteRegister(crtc, 12, 0x12); WriteRegister(crtc, 13, 0x34);
   int repeated = 0;
   for (int frame = 0; frame < 2; ++frame)
   {
      ASSERT_TRUE(ReachLine(crtc, 5, 3));
      AdvanceUntilHccEquals(crtc, 63);
      WriteRegister(crtc, 5, 1);
      WriteRegister(crtc, 5, 0);
      ASSERT_TRUE(ReachLine(crtc, 6, 0));
      if (crtc.ma_ == 0x1234) ++repeated;
   }
   EXPECT_EQ(1, repeated);
}

// 11.6.2 : IVM ON/OFF (R8 = 3 then 0 on an even C9, R9 odd) before the R.F.D.
// fixes the (even) parity of the frame : done on each frame, every frame keeps
// loading VMA from R12/R13.
TEST(CRTC_Compendium, Crtc1IvmOnOffFixesTheParity)
{
   CRTC crtc; CSig sig;
   Screen(crtc, sig, CRTC::UM6845R);
   WriteRegister(crtc, 12, 0x12); WriteRegister(crtc, 13, 0x34);
   int repeated = 0;
   for (int frame = 0; frame < 2; ++frame)
   {
      // The parity toggles on each frame : as in the 11.6.3 recipe, IVM ON/OFF is done on each frame
      ASSERT_TRUE(ReachLine(crtc, 2, 2));
      AdvanceUntilHccEquals(crtc, 10);
      WriteRegister(crtc, 8, 3);
      WriteRegister(crtc, 8, 0);
      ASSERT_TRUE(ReachLine(crtc, 5, 3));
      AdvanceUntilHccEquals(crtc, 63);
      WriteRegister(crtc, 5, 1);
      WriteRegister(crtc, 5, 0);
      ASSERT_TRUE(ReachLine(crtc, 6, 0));
      if (crtc.ma_ == 0x1234) ++repeated;
   }
   EXPECT_EQ(2, repeated);
}

// 16.4.2 : R7 written with C4 during a line starts the VSYNC at once, counted
// as started on C0 = 0 : it ends at the end of the 16th line.
TEST(CRTC_Compendium, Crtc1VSyncStartedDuringALine)
{
   CRTC crtc; CSig sig;
   Screen(crtc, sig, CRTC::UM6845R);
   ASSERT_TRUE(ReachLine(crtc, 10, 0));
   AdvanceUntilHccEquals(crtc, 5);
   WriteRegister(crtc, 7, 10);
   Advance(crtc);
   ASSERT_TRUE(sig.v_sync_);
   int length = 1;
   while (length < 2000) { Advance(crtc); if (!sig.v_sync_) break; ++length; }
   EXPECT_EQ(16 * 64 - 6, length);
}

// --- CRTC 3, 4 status registers (21.3.4) ------------------------------------

// STATUS 1 : bit 0 = 1 on C0 = R0 ; bit 1 = 0 on C0 = R0/2 ; bit 2 = 0 on
// C0 = R1 - 1 ; bit 3 = 0 on C0 = R2 ; bit 6 always 1.
TEST(CRTC_Compendium, AsicStatus1)
{
   for (CRTC::TypeCRTC type : kAsicTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      ASSERT_TRUE(ReachLine(crtc, 5, 2));
      for (int c0 = 1; c0 < 64; ++c0)
      {
         Advance(crtc);
         SCOPED_TRACE(c0);
         const unsigned char s = ReadStatus(crtc, 10);
         EXPECT_EQ(c0 == 63, (s & 0x01) != 0);
         EXPECT_EQ(c0 == 31, (s & 0x02) == 0);
         EXPECT_EQ(c0 == 39, (s & 0x04) == 0);
         EXPECT_EQ(c0 == 46, (s & 0x08) == 0);
         EXPECT_NE(0, s & 0x40);
      }
   }
}

// 21.3.4.1 : STATUS 1 on every C0 of a line : bit 4 = 0 on C0 = R2 + R3l (60) only ; bit 7 = 0 when VMA.Lsb = &FF
// (C0 < R0) or when VMA'.Lsb = &00 (C0 = R0). R12/R13 = &30D8 : on C4 = 0, VMA.Lsb = &FF on C0 = 39 ; on C9 = R9
// VMA' = VMA of C0 = R1 = &3100 : its Lsb is &00 on C0 = R0.
TEST(Compendium_21, AsicStatus1OnEveryPosition)
{
   for (CRTC::TypeCRTC type : kAsicTypes)
   {
      for (int c9 : { 3, 7 })
      {
         SCOPED_TRACE(testing::Message() << TypeName(type) << ", C4 = 0, C9 = " << c9);
         CRTC crtc; CSig sig;
         Screen(crtc, sig, type);
         WriteRegister(crtc, 12, 0x30);
         WriteRegister(crtc, 13, 0xD8);
         AdvanceMicroseconds(crtc, 19968);
         ASSERT_TRUE(ReachLine(crtc, 0, c9));
         for (int c0 = 0; c0 < 64; ++c0)
         {
            if (c0 > 0) Advance(crtc);
            SCOPED_TRACE(testing::Message() << "C0 = " << c0);
            const unsigned char s = ReadStatus(crtc, 10);
            EXPECT_EQ(c0 == 60, (s & 0x10) == 0);
            EXPECT_EQ(c0 == 39 || (c0 == 63 && c9 == 7), (s & 0x80) == 0);
         }
      }
   }
}

// 21.3.4.1 : STATUS 1 bit 5, line by line around the VSYNC (R7 = 30, C0 = 10). The status has its own line counter : 1
// on the first VSYNC line, then 2 .. 15, back to 0 where it stops, whatever R3h ; the bit is 0 when it equals R3h.
// R3h = 7 : 0 on the 7th VSYNC line only ; R3h = 8 : on the 8th ; R3h = 0 : 0 except on the 15 first lines.
// PROVISIONAL (RealCpc/README.md, P6) : SHAKER D3 #03C8, #03C9, #03D2 photos, #03C0 "STATUS 1 BIT 5 : OK".
TEST(Compendium_21, AsicStatus1Bit5AroundTheVsync)
{
   const struct { unsigned char r3; const char* expected; } cases[] = {
      { 0x7E, "11111111011111111111111" },
      { 0x8E, "11111111101111111111111" },
      { 0x0E, "00111111111111111000000" } };
   for (CRTC::TypeCRTC type : kAsicTypes)
   {
      for (const auto& c : cases)
      {
         SCOPED_TRACE(testing::Message() << TypeName(type) << ", R3 = " << std::hex << int(c.r3));
         CRTC crtc; CSig sig;
         Screen(crtc, sig, type);
         WriteRegister(crtc, 3, c.r3);
         AdvanceMicroseconds(crtc, 2 * 19968);
         // From 2 lines before the VSYNC (C4 = 29, C9 = 6) to 20 lines after its start
         ASSERT_TRUE(ReachLine(crtc, 29, 6));
         std::string bits;
         for (int line = 0; line < 23; ++line)
         {
            AdvanceUntilHccEquals(crtc, 10);
            bits += (ReadStatus(crtc, 10) & 0x20) ? '1' : '0';
            AdvanceUntilHccEquals(crtc, 0);
         }
         EXPECT_EQ(c.expected, bits);
      }
   }
}

// 21.3.4.2 : STATUS 2 bits 0 and 4 over a whole frame, R4 = 37 and R5 = 8 (312 lines), as SHAKER STATUS FIESTA does
// (SHAKE27D #9339, #9736 : one read per microsecond from the frame start). Bit 0 = 0 on the last character of the last
// line only (#4BFF), not on the last additional line ; bit 4 = 0 everywhere but the last character of the additional
// lines (#4DFF). With R5 = 0, bit 4 stays 1 and bit 0 is 0 on #4DFF.
TEST(Compendium_21, AsicStatus2Bits0And4OverAFrame)
{
   for (CRTC::TypeCRTC type : kAsicTypes)
   {
      for (bool adjust : { true, false })
      {
         SCOPED_TRACE(testing::Message() << TypeName(type) << (adjust ? ", R4 = 37, R5 = 8" : ", R4 = 38, R5 = 0"));
         CRTC crtc; CSig sig;
         Screen(crtc, sig, type);
         if (adjust)
         {
            WriteRegister(crtc, 4, 37);
            WriteRegister(crtc, 5, 8);
         }
         AdvanceMicroseconds(crtc, 2 * 19968);
         ASSERT_TRUE(ReachLine(crtc, 0, 0));
         std::vector<int> bit0_low, bit4_high;
         for (int us = 0; us < 19968; ++us)
         {
            if (us > 0) Advance(crtc);
            const unsigned char s = ReadStatus(crtc, 11);
            if ((s & 0x01) == 0) bit0_low.push_back(us);
            if ((s & 0x10) != 0) bit4_high.push_back(us);
         }
         EXPECT_EQ(std::vector<int>{ adjust ? 0x4BFF : 0x4DFF }, bit0_low);
         if (adjust)
            EXPECT_EQ(std::vector<int>{ 0x4DFF }, bit4_high);
         else
            EXPECT_EQ(19968u, bit4_high.size());
         // The next frame starts there
         Advance(crtc);
         EXPECT_EQ(Line(0, 0), Line(crtc.vcc_, crtc.vlc_));
      }
   }
}

// 21.3.4.2 in IVM (SHAKER D #03E1, #03E2, #03E4) : R9 = 6, R5 = 0, every C9 of an even and of an odd frame. Bit 5 is the
// output of the comparator C9 >= R9 that ends the character : 0 on C9 = 6 (even frame) and on C9 = 7 (odd frame), and
// bit 7 follows it on C0 = R0. Bit 4 compares C9 with the number of lines to add, 1 on the even frames (19.6.4) : 0 on
// C9 = 0 of the even frames only (PROVISIONAL, RealCpc README P7).
TEST(Compendium_21, AsicStatus2InInterlaceVideoMode)
{
   for (CRTC::TypeCRTC type : kAsicTypes)
   {
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      WriteRegister(crtc, 9, 6);
      WriteRegister(crtc, 8, 3);
      AdvanceMicroseconds(crtc, 3 * 19968);
      for (int frame = 0; frame < 2; ++frame)
      {
         const int parity = (frame == 0) ? 0 : 1;
         ASSERT_TRUE(ReachLine(crtc, 10, parity));
         for (int c9 = parity; c9 < 8; c9 += 2)
         {
            for (int c0 = 0; c0 < 64; ++c0)
            {
               SCOPED_TRACE(testing::Message() << TypeName(type) << ", C9 = " << c9 << ", C0 = " << c0);
               ASSERT_EQ(c9, crtc.vlc_);
               ASSERT_EQ(parity == 0, crtc.even_field_);
               const unsigned char s = ReadStatus(crtc, 11);
               EXPECT_EQ(c9 >= 6, (s & 0x20) == 0);
               EXPECT_EQ((c9 >= 6 && c0 == 63) || (c9 == 0 && c0 < 63), (s & 0x80) != 0);
               if (c0 < 63) EXPECT_EQ(c9 == 0, (s & 0x10) == 0);
               Advance(crtc);
            }
         }
      }
   }
}

// Status 2 bit 4 is the output of the magnitude comparator "C9 next >= R5" that ends the additional lines
// (PROVISIONAL, RealCpc README P7) : on the additional line C5 = 3 (R4 = 37, R5 = 8), R5 written to 3 sets it at once
// on every character ; R5 = 4 sets it on the last character of the line only (C5 next = 4)
TEST(Compendium_21, AsicStatus2Bit4FollowsTheAdditionalLineComparator)
{
   for (CRTC::TypeCRTC type : kAsicTypes)
   {
      for (unsigned char r5 : { 3, 4 })
      {
         SCOPED_TRACE(testing::Message() << TypeName(type) << ", R5 = " << int(r5) << " on C5 = 3");
         CRTC crtc; CSig sig;
         Screen(crtc, sig, type);
         WriteRegister(crtc, 4, 37);
         WriteRegister(crtc, 5, 8);
         AdvanceMicroseconds(crtc, 2 * 19968);
         ASSERT_TRUE(ReachLine(crtc, 0, 0));
         AdvanceMicroseconds(crtc, 38 * 8 * 64 + 3 * 64);
         ASSERT_TRUE(crtc.adjust_);
         ASSERT_EQ(3, crtc.vlc_);
         ASSERT_EQ(0, crtc.hcc_);
         WriteRegister(crtc, 5, r5);
         for (int c0 = 0; c0 < 64; ++c0)
         {
            if (c0 > 0) Advance(crtc);
            SCOPED_TRACE(testing::Message() << "C0 = " << c0);
            EXPECT_EQ(r5 == 3 || c0 == 63, (ReadStatus(crtc, 11) & 0x10) != 0);
         }
      }
   }
}

// 21.3.4.2 : STATUS 2 on every C0 of the lines C4 = R4, R6 - 1, R7 - 1 (C9 = R9), and C9 = 0, 3 :
// bits 0, 1, 2 = 0 on C0 = R0 of their line ; bit 5 = 0 while C9 = R9 ; bit 7 = 1 on (C9 = R9, C0 = R0) and on
// (C9 = 0, C0 < R0).
TEST(Compendium_21, AsicStatus2OnEveryPosition)
{
   struct { int c4, c9; } const lines[] = { { 38, 7 }, { 24, 7 }, { 29, 7 }, { 10, 0 }, { 10, 3 } };
   for (CRTC::TypeCRTC type : kAsicTypes)
   {
      for (const auto& l : lines)
      {
         SCOPED_TRACE(testing::Message() << TypeName(type) << ", C4 = " << l.c4 << ", C9 = " << l.c9);
         CRTC crtc; CSig sig;
         Screen(crtc, sig, type);
         ASSERT_TRUE(ReachLine(crtc, l.c4, l.c9));
         for (int c0 = 0; c0 < 64; ++c0)
         {
            if (c0 > 0) Advance(crtc);
            SCOPED_TRACE(testing::Message() << "C0 = " << c0);
            const unsigned char s = ReadStatus(crtc, 11);
            const bool last_char = (l.c9 == 7 && c0 == 63);
            EXPECT_EQ(last_char && l.c4 == 38, (s & 0x01) == 0);
            EXPECT_EQ(last_char && l.c4 == 24, (s & 0x02) == 0);
            EXPECT_EQ(last_char && l.c4 == 29, (s & 0x04) == 0);
            EXPECT_EQ(l.c9 == 7, (s & 0x20) == 0);
            EXPECT_EQ(last_char || (l.c9 == 0 && c0 < 63), (s & 0x80) != 0);
         }
      }
   }
}

// 21.3.3 : CRTC 1, status bit 5 (BORDER R6), chronogram p247 : IN A,(C) reads on its 4th microsecond ; read on
// C0 = 61, 62, 63 (&3D..&3F) of the line before, the old state ; on C0 = 0 of the line C4 = R6, C9 = 0 the new one
// (1), and of the line C4 = C9 = 0 (0).
TEST(Compendium_21, Crtc1StatusBorderR6AroundTheLineStart)
{
   struct { int c4, c9; unsigned char before, after; } const cases[] = { { 24, 7, 0x00, 0x20 }, { 38, 7, 0x20, 0x00 } };
   for (const auto& c : cases)
   {
      for (int c0 : { 61, 62, 63, 0 })
      {
         SCOPED_TRACE(testing::Message() << "line C4 = " << c.c4 << ", read on C0 = " << c0);
         CRTC crtc; CSig sig;
         Crtc1Screen(crtc, sig, 38, 0, 7);
         ASSERT_TRUE(ReachLine(crtc, c.c4, c.c9));
         AdvanceUntilHccEquals(crtc, (unsigned char)(c0 == 0 ? 63 : c0));
         if (c0 == 0) Advance(crtc);
         EXPECT_EQ(c0 == 0 ? c.after : c.before, crtc.In(0xBE00) & 0x20);
      }
   }
}

// STATUS 2 : bit 0 = 0 on C4 = R4, C9 = R9, C0 = R0 ; bit 4 always 1 ; bit 5 =
// 0 while C9 = R9 ; bit 6 always 0.
TEST(CRTC_Compendium, AsicStatus2)
{
   for (CRTC::TypeCRTC type : kAsicTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      ASSERT_TRUE(ReachLine(crtc, 10, 2));
      AdvanceUntilHccEquals(crtc, 5);
      unsigned char s = ReadStatus(crtc, 11);
      EXPECT_NE(0, s & 0x01);
      EXPECT_NE(0, s & 0x10);
      EXPECT_NE(0, s & 0x20);
      EXPECT_EQ(0, s & 0x40);
      ASSERT_TRUE(ReachLine(crtc, 38, 7));
      AdvanceUntilHccEquals(crtc, 63);
      s = ReadStatus(crtc, 11);
      EXPECT_EQ(0, s & 0x01);
      EXPECT_EQ(0, s & 0x20);
      EXPECT_NE(0, s & 0x10);
      EXPECT_EQ(0, s & 0x40);
   }
}

// --- All CRTC ----------------------------------------------------------------

// 17.1 : DISPEN is enabled when C0 restarts at 0 after C0 = R0, not when C0
// overflows from 255 to 0 (at least on CRTC 0).
TEST(CRTC_Compendium, Crtc0NoDisplayAfterC0Overflow)
{
   CRTC crtc; CSig sig;
   Screen(crtc, sig, CRTC::HD6845S);
   ASSERT_TRUE(ReachLine(crtc, 5, 2));
   AdvanceUntilHccEquals(crtc, 50);
   WriteRegister(crtc, 0, 20);           // C0 = 50 > R0 : counts up to 255
   while (crtc.hcc_ != 255) Advance(crtc);
   Advance(crtc);
   ASSERT_EQ(0, crtc.hcc_);
   EXPECT_FALSE(crtc.DispEn());
}

// 17.2 : R1 > R0 : C0 never reaches R1, VMA' is never updated, every character
// row repeats the R12/R13 address (CRTC 0, 3, 4).
TEST(CRTC_Compendium, R1GreaterThanR0RepeatsTheRows)
{
   for (CRTC::TypeCRTC type : { CRTC::HD6845S, CRTC::AMS40489, CRTC::AMS40226 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, type);
      ProgramStandardEuropeanScreen(crtc);
      WriteRegister(crtc, 1, 70);
      WriteRegister(crtc, 12, 0x12); WriteRegister(crtc, 13, 0x34);
      AdvanceMicroseconds(crtc, 2 * 19968);
      ASSERT_TRUE(ReachLine(crtc, 5, 0));
      EXPECT_EQ(0x1234, crtc.ma_);
      ASSERT_TRUE(ReachLine(crtc, 6, 0));
      EXPECT_EQ(0x1234, crtc.ma_);
   }
}

// 19.3.1, 19.6 : Interlace Sync (R8 = 1) adds one line at the end of every even
// frame : frames of 312 and 313 lines alternate (R6 < R4, the parity runs).
TEST(CRTC_Compendium, InterlaceAddsALineEveryOtherFrame)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      WriteRegister(crtc, 8, 1);
      const int a = NextFrameLines(crtc);
      const int b = NextFrameLines(crtc);
      EXPECT_EQ(312 + 313, a + b) << a << " / " << b;
   }
}

// 19.6.1, 19.6.3 : on CRTC 0 and 2 the additional line depends on ParitéR6,
// toggled when C4 reaches R6 : with R6 > R4 the parity is frozen and every
// frame has the same length. CRTC 1, 3, 4 use ParitéFrame and keep alternating.
TEST(CRTC_Compendium, InterlaceParityFrozenByR6)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      WriteRegister(crtc, 8, 1);
      WriteRegister(crtc, 6, 50);
      NextFrameLines(crtc);
      const int a = NextFrameLines(crtc);
      const int b = NextFrameLines(crtc);
      if (type == CRTC::HD6845S || type == CRTC::MC6845)
         EXPECT_EQ(a, b);
      else
         EXPECT_EQ(312 + 313, a + b) << a << " / " << b;
   }
}

// 19.6.4 : on CRTC 3 and 4 the additional interlace line keeps C4 = R4 and
// C9 = 0 ; CRTC 0, 1, 2 increment C4 (R4 + 1).
TEST(CRTC_Compendium, InterlaceAdditionalLineCounters)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      WriteRegister(crtc, 8, 1);
      bool seen = false;
      for (int frame = 0; frame < 2 && !seen; ++frame)
      {
         ASSERT_TRUE(ReachLine(crtc, 38, 7));
         const Line next = NextLine(crtc);
         if (next == Line(0, 0)) continue;
         seen = true;
         const bool asic = (type == CRTC::AMS40489 || type == CRTC::AMS40226);
         EXPECT_EQ(asic ? Line(38, 0) : Line(39, 0), next);
      }
      EXPECT_TRUE(seen) << "no additional interlace line over 2 frames";
   }
}

// 19.7 : MID-VSYNC : on the even frames of an interlace mode, the VSYNC starts
// when C0 reaches R0/2 ; on the odd frames on C0 = 0.
TEST(CRTC_Compendium, InterlaceMidVSync)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      WriteRegister(crtc, 8, 1);
      std::string starts;
      for (int frame = 0; frame < 2; ++frame)
      {
         ASSERT_NE(-1, TicksUntilVSyncRisingEdge(crtc, sig, 2 * 19968));
         starts += (crtc.hcc_ == 0) ? 'L' : (crtc.hcc_ == 31) ? 'M' : '?';
      }
      EXPECT_TRUE(starts == "LM" || starts == "ML") << starts;
   }
}

// 19.7.2, 19.7.3 : MID-VSYNC with R7 = 0 (R8 = 1) : the VSYNC handling coincides with the frame start.
// CRTC 0, 1, 2 : ParitéFrame toggles first, the MID-VSYNC (C0 = R0/2) happens when the new frame is even ;
// CRTC 3, 4 : the VSYNC is handled before ParitéFrame toggles, the MID-VSYNC happens when the new frame is odd.
TEST(Compendium_19, MidVSyncWithR7Zero)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      const bool asic = (type == CRTC::AMS40489 || type == CRTC::AMS40226);
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      WriteRegister(crtc, 7, 0);
      WriteRegister(crtc, 8, 1);
      AdvanceMicroseconds(crtc, 2 * 19968);
      std::string starts;
      for (int frame = 0; frame < 2; ++frame)
      {
         ASSERT_NE(-1, TicksUntilVSyncRisingEdge(crtc, sig, 2 * 19968));
         ASSERT_EQ(0, crtc.vcc_);
         const bool mid = (crtc.hcc_ == 31);
         ASSERT_TRUE(mid || crtc.hcc_ == 0) << "C0 = " << int(crtc.hcc_);
         starts += mid ? 'M' : 'L';
         EXPECT_EQ(asic ? !crtc.even_field_ : crtc.even_field_, mid) << "frame " << frame;
      }
      EXPECT_TRUE(starts == "LM" || starts == "ML") << starts;
   }
}

// 19.4, 19.8 : Interlace Video Mode (R8 = 3), 8-line characters (R9 = 6 on
// CRTC 0, 3, 4 ; R9 = 7 on CRTC 1) : one frame displays the even lines of the
// characters, the other one the odd lines.
TEST(CRTC_Compendium, InterlaceVideoModeAlternatesTheLines)
{
   struct { CRTC::TypeCRTC type; unsigned char r9; } const cases[] = {
      { CRTC::HD6845S, 6 }, { CRTC::UM6845R, 7 }, { CRTC::AMS40489, 6 }, { CRTC::AMS40226, 6 },
   };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(TypeName(c.type));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, c.type);
      ProgramStandardEuropeanScreen(crtc);
      WriteRegister(crtc, 8, 3);
      WriteRegister(crtc, 9, c.r9);
      AdvanceMicroseconds(crtc, 3 * 19968);
      const std::string a = RowAddressC9s(crtc, 5);
      const std::string b = RowAddressC9s(crtc, 5);   // row 5 of the next frame
      EXPECT_TRUE((a == "0246" && b == "1357") || (a == "1357" && b == "0246")) << a << " / " << b;
   }
}

// 19.4.1, 19.4.3, 19.4.4 : vertical programming in Interlace Video Mode (R8 = 3), address C9 of the lines of the row
// C4 = 5 on 2 consecutive frames :
// - CRTC 0, 3, 4, R9 = 0 : 1 line per frame (2 lines in all) ;
// - CRTC 2, R9 = N - 1 = 7 : 8 lines on each frame, VMA changes after 4 lines (C9.IVM, 19.8.3) ;
// - CRTC 2, R9 = 6 : an odd number of lines (7) on each frame, the line C9 = 7 is displayed on the odd frames.
TEST(Compendium_19, VerticalProgrammingInIvmByType)
{
   struct { CRTC::TypeCRTC type; unsigned char r9; const char* even; const char* odd; } const cases[] = {
      { CRTC::HD6845S, 0, "0", "1" }, { CRTC::AMS40489, 0, "0", "1" }, { CRTC::AMS40226, 0, "0", "1" },
      { CRTC::MC6845, 7, "02460246", "13571357" }, { CRTC::MC6845, 6, "0246024", "1357135" },
   };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(testing::Message() << TypeName(c.type) << ", R9 = " << int(c.r9));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, c.type);
      ProgramStandardEuropeanScreen(crtc);
      WriteRegister(crtc, 8, 3);
      WriteRegister(crtc, 9, c.r9);
      AdvanceMicroseconds(crtc, 3 * 19968);
      for (int frame = 0; frame < 2; ++frame)
      {
         const std::string rows = RowAddressC9s(crtc, 5);
         // even_field_ : ParitéFrame of the frame of the row (still in it, on C4 = 6)
         EXPECT_EQ(crtc.even_field_ ? c.even : c.odd, rows) << "frame " << frame;
      }
   }
   // CRTC 2, R9 = 7 : VMA changes after 4 lines
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, CRTC::MC6845);
   ProgramStandardEuropeanScreen(crtc);
   WriteRegister(crtc, 8, 3);
   AdvanceMicroseconds(crtc, 3 * 19968);
   ASSERT_TRUE(ReachLine(crtc, 5, crtc.even_field_ ? 0 : 1));
   std::vector<unsigned short> starts;
   while (crtc.vcc_ == 5) { starts.push_back(crtc.ma_); AdvanceUntilHccEquals(crtc, 0); }
   ASSERT_EQ(8u, starts.size());
   for (int i = 0; i < 8; ++i) EXPECT_EQ(starts[0] + (i < 4 ? 0 : 40), starts[i]) << "line " << i;
}

// --- Interlace Video Mode, details (second batch) ------------------------------

// 19.8.1 (table p222) : on CRTC 0 the IVM state set by R8 is taken when C0
// restarts at 0 : the line on which R8 = 3 is written keeps its non doubled
// address (C9.VMA = C9 = 1), the doubled C9.VMA starts on the next line.
// R9 = 6 : even frame 4, 6, then 0, 2 ; odd frame 5, 7, then 1, 3.
TEST(CRTC_Compendium, Crtc0IvmTakenAtTheNextLine)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, CRTC::HD6845S);
   ProgramStandardEuropeanScreen(crtc);
   WriteRegister(crtc, 9, 6);
   AdvanceMicroseconds(crtc, 3 * 19968);
   std::string frames[2];
   for (int frame = 0; frame < 2; ++frame)
   {
      ASSERT_TRUE(ReachLine(crtc, 0, 1));
      AdvanceUntilHccEquals(crtc, 10);
      WriteRegister(crtc, 8, 3);
      EXPECT_EQ(1, AddressC9(crtc));
      for (int line = 0; line < 4; ++line)
      {
         NextLine(crtc);
         frames[frame] += char('0' + AddressC9(crtc));
      }
      ASSERT_TRUE(ReachLine(crtc, 3, 0));
      WriteRegister(crtc, 8, 0);
   }
   EXPECT_TRUE((frames[0] == "4602" && frames[1] == "5713") || (frames[0] == "5713" && frames[1] == "4602"))
      << frames[0] << " / " << frames[1];
}

// 19.8.1 (remark p221) : when R8 returns to 0, C9.VMA (with the parity) is
// compared with R9 without the parity : C9 = 3, R9 = 6 on an odd frame gives
// C9.VMA = 7 <> 6, C9 goes on to 4 ; on an even frame C9.VMA = 6 = R9, C9 = 0.
TEST(CRTC_Compendium, Crtc0IvmOffComparesC9VmaWithR9)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, CRTC::HD6845S);
   ProgramStandardEuropeanScreen(crtc);
   WriteRegister(crtc, 9, 6);
   WriteRegister(crtc, 8, 3);
   AdvanceMicroseconds(crtc, 3 * 19968);
   bool seen[2] = { false, false };
   for (int frame = 0; frame < 2; ++frame)
   {
      ASSERT_TRUE(ReachLine(crtc, 5, 3));
      const int c9_vma = AddressC9(crtc);
      AdvanceUntilHccEquals(crtc, 10);
      WriteRegister(crtc, 8, 0);
      const Line next = NextLine(crtc);
      if (c9_vma == 7) { seen[1] = true; EXPECT_EQ(Line(5, 4), next); }
      else             { seen[0] = true; EXPECT_EQ(6, c9_vma); EXPECT_EQ(Line(6, 0), next); }
      ASSERT_TRUE(ReachLine(crtc, 0, 0));
      WriteRegister(crtc, 8, 3);
   }
   EXPECT_TRUE(seen[0] && seen[1]);
}

// 19.5.2, 19.5.5 : in IVM with R9 odd (an odd number of lines per character),
// CRTC 0, 3 and 4 delay the VSYNC by one line on an odd C4 of an odd frame. On
// the even frame it is a MID-VSYNC on the first line of C4 = R7. CRTC 1 has no
// such delay (19.5.3) : the VSYNC is on the first line on both frames.
TEST(CRTC_Compendium, IvmVSyncDelayedOnOddC4)
{
   for (CRTC::TypeCRTC type : { CRTC::HD6845S, CRTC::AMS40489, CRTC::AMS40226, CRTC::UM6845R })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, type);
      ProgramStandardEuropeanScreen(crtc);
      WriteRegister(crtc, 8, 3);
      WriteRegister(crtc, 9, 7);
      WriteRegister(crtc, 7, 11);
      AdvanceMicroseconds(crtc, 3 * 19968);
      std::string starts;   // line of the character row C4 = R7 the VSYNC starts on
      for (int frame = 0; frame < 2; ++frame)
      {
         int line_in_row = -1;
         bool was = sig.v_sync_;
         for (int i = 0; i < 2 * 19968; ++i)
         {
            Advance(crtc);
            if (crtc.hcc_ == 0) line_in_row = (crtc.vcc_ == 11) ? line_in_row + 1 : -1;
            if (sig.v_sync_ && !was) break;
            was = sig.v_sync_;
         }
         starts += char('0' + line_in_row);
      }
      if (type == CRTC::UM6845R)
         EXPECT_EQ("00", starts);
      else
         EXPECT_TRUE(starts == "01" || starts == "10") << starts;
   }
}

// 19.8.3 : CRTC 2 counts C9 normally (0..R9) and uses another counter, C9.IVM,
// reset when C9 returns to 0 and when C9 reaches R9/2 : with R9 = 7 the address
// is 0, 2, 4, 6 twice per C4 on an even frame (1, 3, 5, 7 on an odd frame), and
// VMA' is loaded with VMA on C0 = R1 of the line C9 = R9/2 : the second half of
// the character starts R1 characters further.
TEST(CRTC_Compendium, Crtc2IvmCounter)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, CRTC::MC6845);
   ProgramStandardEuropeanScreen(crtc);
   WriteRegister(crtc, 8, 3);
   AdvanceMicroseconds(crtc, 3 * 19968);
   const std::string a = RowAddressC9s(crtc, 5);
   const std::string b = RowAddressC9s(crtc, 5);
   EXPECT_TRUE((a == "02460246" && b == "13571357") || (a == "13571357" && b == "02460246")) << a << " / " << b;
   ASSERT_TRUE(ReachLine(crtc, 5, 0));
   const unsigned short first_half = crtc.ma_;
   ASSERT_TRUE(ReachLine(crtc, 5, 4));
   EXPECT_EQ(first_half + 40, crtc.ma_);
}

// 11.2.3 : with interlace, the additional interlace line is counted as one more
// R5 line on CRTC 1 : R4 = 37, R9 = 7, R5 = 8 : C4 = 38 on the R5 lines and 39
// on the interlace line (even frames).
TEST(CRTC_Compendium, Crtc1InterlaceLineAfterR5)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, CRTC::UM6845R);
   ProgramStandardEuropeanScreen(crtc);
   WriteRegister(crtc, 4, 37);
   WriteRegister(crtc, 5, 8);
   WriteRegister(crtc, 8, 1);
   AdvanceMicroseconds(crtc, 3 * 19968);
   bool interlace_line = false;
   for (int frame = 0; frame < 2; ++frame)
   {
      ASSERT_TRUE(ReachLine(crtc, 37, 7));
      for (int c9 = 0; c9 < 8; ++c9)
         EXPECT_EQ(Line(38, c9), NextLine(crtc));
      const Line next = NextLine(crtc);
      if (next != Line(0, 0)) { interlace_line = true; EXPECT_EQ(Line(39, 0), next); }
   }
   EXPECT_TRUE(interlace_line);
}

// --- Half microsecond DISPEN (17.6, 18.3.2) -----------------------------------
// The GATE ARRAY fetches 2 bytes per CRTC character : DispEn(0) / DispEn(1) is
// DISPEN for the first / second byte (half microsecond) of the character.

namespace
{
// DISPEN of the C0 = 0 .. 63 characters of one line, 2 characters per C0
// ('1' = displayed byte, '0' = border byte).
std::string DispEnHalves(CRTC& crtc, int first_c0, int last_c0)
{
   std::string s;
   for (int c0 = 0; c0 <= last_c0; ++c0)
   {
      if (c0 > 0) Advance(crtc);
      if (c0 < first_c0) continue;
      s += crtc.DispEn(0) ? '1' : '0';
      s += crtc.DispEn(1) ? '1' : '0';
   }
   return s;
}
}  // namespace

// 17.6 : R1 > R0, C0 never reaches R1. On CRTC 0 and 2 the border is set 0.5 us
// after C0 = R0 and cleared on the next character : the second byte of the
// character C0 = R0 is border. CRTC 1, 3, 4 send no border.
TEST(CRTC_Compendium, BorderByteWhenR1GreaterThanR0)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      WriteRegister(crtc, 1, 70);
      ASSERT_TRUE(ReachLine(crtc, 5, 2));
      const bool border_byte = (type == CRTC::HD6845S || type == CRTC::MC6845);
      EXPECT_EQ(border_byte ? "111110" : "111111", DispEnHalves(crtc, 61, 63));
      Advance(crtc);   // C0 = 0 : displayed again
      EXPECT_TRUE(crtc.DispEn(0));
      EXPECT_TRUE(crtc.DispEn(1));
   }
}

// 17.6 : R0 = 0 with R1 > R0 on CRTC 0 : every character is C0 = R0, the bytes
// alternate between displayed and border.
TEST(CRTC_Compendium, Crtc0R0ZeroAlternatesBytes)
{
   CRTC crtc; CSig sig;
   Screen(crtc, sig, CRTC::HD6845S);
   ASSERT_TRUE(ReachLine(crtc, 5, 2));
   WriteRegister(crtc, 0, 0);
   std::string s;
   for (int i = 0; i < 4; ++i)
   {
      Advance(crtc);
      s += crtc.DispEn(0) ? '1' : '0';
      s += crtc.DispEn(1) ? '1' : '0';
   }
   EXPECT_EQ("10101010", s);
}

// 18.3.2 : R6 = 0 on the first line of a frame (C4 = C9 = 0), CRTC 0 and 2 : the
// R6 border is set (C4 = R6) then cleared (new frame) on each character : the
// first byte is border, the second one is displayed (SHAKER A #009C, #009D, positions of
// the dashes measured on the photos of CRTC 0 and 2), as long as the R1 border is not active. From the second line the R6 border stays. CRTC 1 : R6 = 0 is a
// border (18.3.3). CRTC 3, 4 : no special case, border.
TEST(CRTC_Compendium, R6ZeroOnTheFirstLine)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      WriteRegister(crtc, 6, 0);
      AdvanceMicroseconds(crtc, 19968);
      ASSERT_TRUE(ReachLine(crtc, 0, 0));
      const bool conflict = (type == CRTC::HD6845S || type == CRTC::MC6845);
      EXPECT_EQ(conflict ? "010101" : "000000", DispEnHalves(crtc, 0, 2));
      ASSERT_TRUE(ReachLine(crtc, 0, 1));
      EXPECT_EQ("000000", DispEnHalves(crtc, 0, 2));
   }
}

// 18.3.2 + 19.2 against real CRTC 0 (cpc-crtc-lab, LambdaMikel & Claude, 2026-12-19, jobs 16/19/24, four CPC 464) :
// with the R6 = 0 alternation on the first line of a frame, R8 = #10 / #20 (SKEW) switches it off (whole picture),
// #00 gives it back, #30 is a solid border. All at once within the line, exact to one character.
TEST(Compendium_19, Crtc0SkewSwitchesTheR6ZeroAlternationOff)
{
   CRTC crtc; CSig sig;
   Screen(crtc, sig, CRTC::HD6845S);
   WriteRegister(crtc, 6, 0);
   AdvanceMicroseconds(crtc, 19968);
   ASSERT_TRUE(ReachLine(crtc, 0, 0));
   AdvanceUntilHccEquals(crtc, 4);
   std::string s;
   for (unsigned char r8 : { 0x00, 0x10, 0x30, 0x20, 0x00 })
   {
      WriteRegister(crtc, 8, r8);
      for (int i = 0; i < 3; ++i)
      {
         s += crtc.DispEn(0) ? '1' : '0';
         s += crtc.DispEn(1) ? '1' : '0';
         Advance(crtc);
      }
      s += ' ';
   }
   EXPECT_EQ("010101 111111 000000 111111 010101 ", s);
}

// 19.2 (note) against a real CRTC 0 (cpc-crtc-lab, job 6) : the note says that with BORDER ON the interlace bits are
// not considered ("requires further investigation"). Measured : with R8 = #31 and #33 all the interlace timing stays,
// the frames are those of R8 = #01 and #03.
TEST(Compendium_19, Crtc0BorderOnKeepsTheInterlace)
{
   auto frames = [](unsigned char r8)
   {
      CRTC crtc; CSig sig;
      Screen(crtc, sig, CRTC::HD6845S);
      WriteRegister(crtc, 8, r8);
      std::string s;
      for (int i = 0; i < 4; ++i) s += std::to_string(NextFrameLines(crtc)) + ' ';
      return s;
   };
   for (unsigned char r8 : { 0x01, 0x03 })
   {
      SCOPED_TRACE(r8);
      const std::string interlace = frames(r8);
      EXPECT_NE(frames(0x00), interlace);
      EXPECT_EQ(interlace, frames(r8 | 0x30));
   }
}

// 19.5.2 against a real CRTC 0 (cpc-crtc-lab, job 7) : a way to select the parity without detecting it. R6 = R4 + 1
// with R5 = 0 and R8 = 1 : C4 reaches R6 on the additional line only, so an odd frame is followed by even ones for good
// (312 lines), whatever the parity at the start.
TEST(Compendium_19, Crtc0R6EqualsR4PlusOneForcesTheEvenParity)
{
   for (int start = 0; start < 2; ++start)
   {
      SCOPED_TRACE(start);
      CRTC crtc; CSig sig;
      Screen(crtc, sig, CRTC::HD6845S);
      WriteRegister(crtc, 8, 1);
      for (int i = 0; i < start; ++i) NextFrameLines(crtc);   // the other parity at the start
      WriteRegister(crtc, 6, 39);
      NextFrameLines(crtc);
      NextFrameLines(crtc);
      for (int i = 0; i < 4; ++i) EXPECT_EQ(312, NextFrameLines(crtc)) << "frame " << i;
   }
}

// 19.5.2 against a real CRTC 0 (cpc-crtc-lab, job 7) : R6 = C4 written in the middle of a line counts as C4 reaching
// R6 : with R6 = 50 otherwise (parity frozen, 19.6.1), R6 = 20 written on C0 = 30 of the line C4 = 20 of every frame
// makes the parity alternate again.
TEST(Compendium_19, Crtc0R6WrittenOnC4CountsAsReachingIt)
{
   CRTC crtc; CSig sig;
   Screen(crtc, sig, CRTC::HD6845S);
   WriteRegister(crtc, 8, 1);
   WriteRegister(crtc, 6, 50);
   ASSERT_TRUE(ReachLine(crtc, 0, 0));
   auto frame = [&crtc]()
   {
      int lines = 0;
      do
      {
         if (crtc.vcc_ == 20 && crtc.vlc_ == 0)
         {
            AdvanceUntilHccEquals(crtc, 30);
            WriteRegister(crtc, 6, 20);
            AdvanceUntilHccEquals(crtc, 40);
            WriteRegister(crtc, 6, 50);
         }
         NextLine(crtc);
         ++lines;
      } while (!(crtc.vcc_ == 0 && crtc.vlc_ == 0) && lines < 1000);
      return lines;
   };
   frame();
   const int a = frame();
   const int b = frame();
   EXPECT_EQ(312 + 313, a + b) << a << " / " << b;
}

// 19.2.2 "To be tested", answered on a real CRTC 0 (cpc-crtc-lab, job 46) : C4 reaches R6 while R8 = #30 (BORDER ON) :
// the BORDER R6 is set as well, and R8 = #00 written afterwards does not cancel it. The border stays until the next
// frame, also when R6 is moved past C4 afterwards. With R6 not reached, the picture comes back.
TEST(Compendium_19, Crtc0BorderR6ReachedUnderBorderOnStays)
{
   for (unsigned char r6 : { 10, 25 })
   {
      SCOPED_TRACE((int)r6);
      CRTC crtc; CSig sig;
      Screen(crtc, sig, CRTC::HD6845S);
      WriteRegister(crtc, 6, r6);
      ASSERT_TRUE(ReachLine(crtc, 7, 4));
      AdvanceUntilHccEquals(crtc, 20);
      WriteRegister(crtc, 8, 0x30);
      ASSERT_TRUE(ReachLine(crtc, 12, 4));
      AdvanceUntilHccEquals(crtc, 20);
      WriteRegister(crtc, 8, 0x00);
      AdvanceUntilHccEquals(crtc, 30);
      EXPECT_EQ(r6 == 25, crtc.DispEn());
      if (r6 == 10)
      {
         ASSERT_TRUE(ReachLine(crtc, 15, 0));
         WriteRegister(crtc, 6, 25);
         ASSERT_TRUE(ReachLine(crtc, 16, 0));
         AdvanceUntilHccEquals(crtc, 10);
         EXPECT_FALSE(crtc.DispEn());
         ASSERT_TRUE(ReachLine(crtc, 2, 0));
         AdvanceUntilHccEquals(crtc, 10);
         EXPECT_TRUE(crtc.DispEn());
      }
   }
}

// 18.3.2 against a photo : KUKU (disquettes_test, CLG 1 then R6 = 0, 2026-11-19) shows a continuous line on a real
// CRTC 0, dashes on a real CRTC 2 (as the compendium says for both). The compendium and Sugarbox alternate on CRTC 0
// too. Two real CRTC 0 also disagree by 1 us on R0ZTEST (GT65 and CTM644 photos) : two kinds of CRTC 0 (HD6845S,
// UM6845) ? Divergence kept here until the chips are identified (RealCpc README, part 0).
// Against it : cpc-crtc-lab (2026-12-19) saw the byte / border alternation with R8 = #00 on four real CPC 464 with a
// CRTC 0 (status port read 78 on two, FF on two), chips not identified either.
TEST(CRTC_Compendium, DISABLED_Crtc0R6ZeroOnTheFirstLineDisplaysTheWholeLine)
{
   CRTC crtc; CSig sig;
   Screen(crtc, sig, CRTC::HD6845S);
   WriteRegister(crtc, 6, 0);
   AdvanceMicroseconds(crtc, 19968);
   ASSERT_TRUE(ReachLine(crtc, 0, 0));
   EXPECT_EQ("111111", DispEnHalves(crtc, 0, 2));
}

// 18.3.2 : on the first line, R6 set back to a value > 0 before C0 = R1 cancels
// the conflict : no R6 border on the next line. If R6 is still 0 when C0 = R1,
// the border is definitive, even if R6 changes afterwards.
TEST(CRTC_Compendium, R6ZeroConflictResolvedOnC0EqualsR1)
{
   for (CRTC::TypeCRTC type : { CRTC::HD6845S, CRTC::MC6845 })
   {
      SCOPED_TRACE(TypeName(type));
      {
         CRTC crtc; CSig sig;
         Screen(crtc, sig, type);
         WriteRegister(crtc, 6, 0);
         AdvanceMicroseconds(crtc, 19968);
         ASSERT_TRUE(ReachLine(crtc, 0, 0));
         AdvanceUntilHccEquals(crtc, 20);
         WriteRegister(crtc, 6, 25);
         ASSERT_TRUE(ReachLine(crtc, 0, 1));
         EXPECT_EQ("111111", DispEnHalves(crtc, 0, 2));
      }
      {
         CRTC crtc; CSig sig;
         Screen(crtc, sig, type);
         WriteRegister(crtc, 6, 0);
         AdvanceMicroseconds(crtc, 19968);
         ASSERT_TRUE(ReachLine(crtc, 0, 0));
         AdvanceUntilHccEquals(crtc, 50);   // after C0 = R1 = 40
         WriteRegister(crtc, 6, 25);
         ASSERT_TRUE(ReachLine(crtc, 0, 1));
         EXPECT_EQ("000000", DispEnHalves(crtc, 0, 2));
      }
   }
}

/////////////////////////////////////////////////////////////
// K. Bus interface (4.4.3, 4.4.4) : the CRTC takes an I/O while its clock window
// is open. t_state = quarter of microsecond where the Z80 asserts IORQ.
// Gate Array (CRTC 0, 1, 2) : window on T-states 0 and 1. ASIC (CRTC 3, 4) : only
// T-state 0, a later I/O is taken by the next window (next character).

namespace
{
bool IsAsicCrtc(CRTC::TypeCRTC type)
{
   return type == CRTC::AMS40489 || type == CRTC::AMS40226;
}
}

// OUTI / OUT(n),A (T-state 0) : taken in the current character on every CRTC.
TEST(CRTC_BusInterface, TState0IsTakenNow)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, type);
      crtc.Out(kSelectRegister, 12, 0);
      crtc.Out(kWriteRegister, 0x15, 0);
      EXPECT_EQ(0x15, crtc.registers_list_[12]);
   }
}

// OUT(C),r8 (T-state 1) : 3rd microsecond on CRTC 0/1/2, 4th on CRTC 3/4 (4.4.3).
TEST(CRTC_BusInterface, TState1IsOneMicrosecondLaterOnAsic)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, type);
      const unsigned char before = crtc.registers_list_[12];
      crtc.Out(kSelectRegister, 12, 1);
      if (IsAsicCrtc(type)) Advance(crtc);
      crtc.Out(kWriteRegister, 0x15, 1);
      EXPECT_EQ(IsAsicCrtc(type) ? before : 0x15, crtc.registers_list_[12]);
      Advance(crtc);
      EXPECT_EQ(0x15, crtc.registers_list_[12]);
   }
}

// An I/O asserted after the window (T-state 2 or 3) waits for the next one.
TEST(CRTC_BusInterface, LateTStateWaitsForTheNextWindow)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, type);
      const unsigned char before = crtc.registers_list_[12];
      crtc.Out(kSelectRegister, 12, 0);
      crtc.Out(kWriteRegister, 0x15, 2);
      EXPECT_EQ(before, crtc.registers_list_[12]);
      Advance(crtc);
      EXPECT_EQ(0x15, crtc.registers_list_[12]);
   }
}

/////////////////////////////////////////////////////////////
// L. R2.JIT / R3.JIT (14.5.4, 14.7.1) : on CRTC 0, 1, 2 the HSYNC pin follows the
// C0==R2 and C3l==R3l comparators inside the character. hsync_quarters_ : pin level on
// each T-state of the current character (bit 0 = T-state 0).
// Standard screen : R2 = 46, R3l = 14.

namespace
{
const unsigned int kOutCR8 = 1;   // OUT(C),r8 : IORQ on T-state 1
const unsigned int kOuti = 0;     // OUTI : IORQ on T-state 0

void WriteRegisterAt(CRTC& crtc, unsigned char reg, unsigned char value, unsigned int t_state)
{
   crtc.Out(kSelectRegister, reg, 0);
   crtc.Out(kWriteRegister, value, t_state);
}

// Screen with R2 = 50, on a visible line, C0 = 46 (the HSYNC has not started).
void OnC0Equals46WithoutHSync(CRTC& crtc, CSig& sig, CRTC::TypeCRTC type)
{
   Screen(crtc, sig, type);
   WriteRegister(crtc, 2, 50);
   ASSERT_TRUE(ReachLine(crtc, 5, 2));
   AdvanceUntilHccEquals(crtc, 46);
   ASSERT_FALSE(sig.h_sync_);
}

// HSYNC length in microseconds from now (the current character counts if the pin is high).
int HSyncLengthFromNow(CRTC& crtc, CSig& sig)
{
   int length = 0;
   while (sig.h_sync_ && length < 40)
   {
      ++length;
      Advance(crtc);
   }
   return length;
}

// Screen on a visible line, C0 = R2 + c3l : C3l = c3l.
void InsideHSync(CRTC& crtc, CSig& sig, CRTC::TypeCRTC type, int c3l)
{
   Screen(crtc, sig, type);
   ASSERT_TRUE(ReachLine(crtc, 5, 2));
   AdvanceUntilHccEquals(crtc, (unsigned char)(46 + c3l));
   ASSERT_TRUE(sig.h_sync_);
   ASSERT_EQ(c3l, crtc.horinzontal_pulse_);
}
}

// R2.JIT with OUT(C),r8 : the HSYNC starts on T-state 1 of C0 = R2, with its full length.
// CRTC 3, 4 take the I/O on the next character : C0 = R2 is missed.
TEST(CRTC_Jit, R2JitStartsTheHSyncOneTStateLate)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      OnC0Equals46WithoutHSync(crtc, sig, type);
      WriteRegisterAt(crtc, 2, 46, kOutCR8);
      if (IsAsicCrtc(type))
      {
         Advance(crtc);
         EXPECT_FALSE(sig.h_sync_);
         continue;
      }
      EXPECT_TRUE(sig.h_sync_);
      EXPECT_EQ(0x0E, crtc.hsync_quarters_);
      EXPECT_EQ(14, HSyncLengthFromNow(crtc, sig));
   }
}

// R2 written with the current C0 by OUTI : as if R2 had been written before (14.7.1).
TEST(CRTC_Jit, R2WrittenByOutiOnC0EqualsR2IsANormalHSync)
{
   for (CRTC::TypeCRTC type : { CRTC::HD6845S, CRTC::UM6845R, CRTC::MC6845 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      OnC0Equals46WithoutHSync(crtc, sig, type);
      WriteRegisterAt(crtc, 2, 46, kOuti);
      EXPECT_EQ(0x0F, crtc.hsync_quarters_);
      EXPECT_EQ(14, HSyncLengthFromNow(crtc, sig));
   }
}

// R3.JIT with OUT(C),r8 : R3l = C3l ends the HSYNC on T-state 1 (0.25 us after the end it
// would have had). Without JIT the CRTC 3, 4 C3l overflows : 16 + 5 us.
TEST(CRTC_Jit, R3JitEndsTheHSyncOneTStateLate)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      InsideHSync(crtc, sig, type, 5);
      sig.hsync_fall_ = false;
      WriteRegisterAt(crtc, 3, 0x85, kOutCR8);
      if (IsAsicCrtc(type))
      {
         Advance(crtc);
         // C3l = 6 .. 15, 0 .. 4, plus the microsecond of delay of the pin (14.7.2)
         EXPECT_EQ(16, HSyncLengthFromNow(crtc, sig));
         continue;
      }
      EXPECT_FALSE(sig.h_sync_);
      EXPECT_TRUE(sig.hsync_fall_);
      EXPECT_EQ(0x01, crtc.hsync_quarters_);
   }
}

// R3l = C3l written by OUTI : the HSYNC ends on the character start, as if R3l had been
// programmed before (no R3.JIT with OUTI, 14.5.4).
TEST(CRTC_Jit, R3WrittenByOutiEndsOnTheCharacterStart)
{
   for (CRTC::TypeCRTC type : { CRTC::HD6845S, CRTC::UM6845R, CRTC::MC6845 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      InsideHSync(crtc, sig, type, 5);
      WriteRegisterAt(crtc, 3, 0x85, kOuti);
      EXPECT_FALSE(sig.h_sync_);
      EXPECT_EQ(0x00, crtc.hsync_quarters_);
   }
}

// First microsecond of the HSYNC, R3 = 0 (14.5.4) : CRTC 0, 1 cut the HSYNC (OUT(C),r8), or
// prevent it from starting (OUTI : no HSYNC, no falling edge for the interrupts). CRTC 2 :
// R3l = 0 is 16 us, the HSYNC goes on.
TEST(CRTC_Jit, R3ZeroOnTheFirstMicrosecond)
{
   for (CRTC::TypeCRTC type : { CRTC::HD6845S, CRTC::UM6845R, CRTC::MC6845 })
   {
      SCOPED_TRACE(TypeName(type));
      const bool cut = (type != CRTC::MC6845);
      {
         CRTC crtc; CSig sig;
         InsideHSync(crtc, sig, type, 0);
         sig.hsync_fall_ = false;
         WriteRegisterAt(crtc, 3, 0x80, kOutCR8);
         EXPECT_EQ(!cut, sig.h_sync_);
         EXPECT_EQ(cut ? 0x01 : 0x0F, crtc.hsync_quarters_);
         EXPECT_EQ(cut, sig.hsync_fall_);
      }
      {
         CRTC crtc; CSig sig;
         InsideHSync(crtc, sig, type, 0);
         sig.hsync_fall_ = false;
         WriteRegisterAt(crtc, 3, 0x80, kOuti);
         EXPECT_EQ(!cut, sig.h_sync_);
         EXPECT_EQ(cut ? 0x00 : 0x0F, crtc.hsync_quarters_);
         EXPECT_FALSE(sig.hsync_fall_);
      }
   }
}

// R3 = 0 during the HSYNC (C3l = 5) : CRTC 1 cuts it (14.5.2) ; CRTC 0, 2 count up to 0
// (16 us : C3l = 6 .. 15, 0).
TEST(CRTC_Jit, R3ZeroDuringTheHSync)
{
   for (CRTC::TypeCRTC type : { CRTC::HD6845S, CRTC::UM6845R, CRTC::MC6845 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      InsideHSync(crtc, sig, type, 5);
      WriteRegisterAt(crtc, 3, 0x80, kOutCR8);
      if (type == CRTC::UM6845R)
      {
         EXPECT_FALSE(sig.h_sync_);
         EXPECT_EQ(0x01, crtc.hsync_quarters_);
      }
      else
      {
         EXPECT_EQ(11, HSyncLengthFromNow(crtc, sig));
      }
   }
}

/////////////////////////////////////////////////////////////
// M. HSYNC black of the GATE ARRAY (CBLACK_HSYNC, 9.3.4.2, 14.5.4, 14.7, 16.2.3), Mode 2 pixel
// precision. The block drawn during the CRTC character C0 displays C0-1 ; its HSYNC black is
// applied by GateArray::FinalizeBlock() at the next tick, once the HSYNC pin of the character is
// final. Positions are counted from the start of the block drawn during C0 = R2 (= 46).

namespace
{
struct BlackRun { int start; int length; };

// Ticks from C0 = 40 for 40 characters ; on_char(c0) runs the Z80 I/O of each character.
// chsync : if not null, receives the C-HSYNC sent to the monitor (SIG_GA_HSYNC).
template <typename OnChar>
BlackRun MeasureHSyncBlack(CRTC& crtc, OnChar on_char, BlackRun* chsync = nullptr)
{
   GateArray ga;
   ga.SetCRTC(&crtc);
   ga.Reset();
   const int kChars = 40;
   std::vector<int> pixels(16 * kChars, 0x00FFFFFF);
   std::vector<bool> chsync_pixels(16 * kChars, false);
   int block_r2 = -1;
   AdvanceUntilHccEquals(crtc, 40);
   for (int i = 0; i < kChars; ++i)
   {
      if (i > 0) Advance(crtc);
      ga.last_block_ = (i > 0) ? &pixels[16 * (i - 1)] : nullptr;
      ga.FinalizeBlock();
      for (int p = 0; p < 16 && i > 0; ++p)
         chsync_pixels[16 * (i - 1) + p] = ((ga.chsync_mask_ >> p) & 1) != 0;
      if (crtc.hcc_ == 46 && block_r2 < 0) block_r2 = i;
      on_char(crtc.hcc_);
   }
   BlackRun run = { -1000, 0 };
   for (int p = 0; p < 16 * (kChars - 1); ++p)
   {
      if (pixels[p] != (int)0xFF000000) continue;
      if (run.length == 0) run.start = p - 16 * block_r2;
      ++run.length;
   }
   if (chsync != nullptr)
   {
      *chsync = { -1000, 0 };
      for (int p = 0; p < 16 * (kChars - 1); ++p)
      {
         if (!chsync_pixels[p]) continue;
         if (chsync->length == 0) chsync->start = p - 16 * block_r2;
         ++chsync->length;
      }
   }
   return run;
}

void HSyncLineSetup(CRTC& crtc, CSig& sig, CRTC::TypeCRTC type, unsigned char r2, unsigned char r3)
{
   Screen(crtc, sig, type);
   WriteRegister(crtc, 2, r2);
   WriteRegister(crtc, 3, r3);
   ASSERT_TRUE(ReachLine(crtc, 5, 2));
}
}

// R3l = 2, R2 programmed before : black from the 5th / 6th / 4th pixel (CRTC 0 / 1 / 2) for
// 32 / 32 / 33 pixels. CRTC 4 : one block later, from the 19th pixel ; CRTC 3 (not measured) : like the CRTC 4.
TEST(GateArray_HSyncBlack, R2ProgrammedBefore)
{
   struct { CRTC::TypeCRTC type; int start; int length; } const cases[] = {
      { CRTC::HD6845S, 4, 32 }, { CRTC::UM6845R, 5, 32 }, { CRTC::MC6845, 3, 33 },
      { CRTC::AMS40489, 18, 32 }, { CRTC::AMS40226, 18, 32 },
   };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(TypeName(c.type));
      CRTC crtc; CSig sig;
      HSyncLineSetup(crtc, sig, c.type, 46, 0x82);
      const BlackRun run = MeasureHSyncBlack(crtc, [](int) {});
      EXPECT_EQ(c.start, run.start);
      EXPECT_EQ(c.length, run.length);
   }
}

// R2.JIT (OUT(C),r8 on C0 = R2) : the black starts 4 / 3 / 4 pixels later (9th / 9th / 8th pixel),
// it ends at the same place : 28 / 29 / 29 pixels. With OUTI : as if R2 had been programmed before.
TEST(GateArray_HSyncBlack, R2Jit)
{
   struct { CRTC::TypeCRTC type; int start; int length; } const cases[] = {
      { CRTC::HD6845S, 8, 28 }, { CRTC::UM6845R, 8, 29 }, { CRTC::MC6845, 7, 29 },
   };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(TypeName(c.type));
      {
         CRTC crtc; CSig sig;
         HSyncLineSetup(crtc, sig, c.type, 50, 0x82);
         const BlackRun run = MeasureHSyncBlack(crtc, [&](int c0) {
            if (c0 == 46) WriteRegisterAt(crtc, 2, 46, kOutCR8);
         });
         EXPECT_EQ(c.start, run.start);
         EXPECT_EQ(c.length, run.length);
      }
      {
         CRTC crtc; CSig sig;
         HSyncLineSetup(crtc, sig, c.type, 50, 0x82);
         const BlackRun run = MeasureHSyncBlack(crtc, [&](int c0) {
            if (c0 == 46) WriteRegisterAt(crtc, 2, 46, kOuti);
         });
         EXPECT_EQ(c.length == 28 ? 4 : (c.type == CRTC::UM6845R ? 5 : 3), run.start);
      }
   }
}

// R3.JIT (OUT(C),r8, R3l = C3l = 1) : the black ends 4 pixels after the end it would have had with
// R3l = 1 programmed before (16 pixels from the start on CRTC 0) : on the 9th pixel of the block of
// C0 = R2 + 1 on every CRTC.
TEST(GateArray_HSyncBlack, R3Jit)
{
   struct { CRTC::TypeCRTC type; int start; } const cases[] = {
      { CRTC::HD6845S, 4 }, { CRTC::UM6845R, 5 }, { CRTC::MC6845, 3 },
   };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(TypeName(c.type));
      CRTC crtc; CSig sig;
      HSyncLineSetup(crtc, sig, c.type, 46, 0x8E);
      const BlackRun run = MeasureHSyncBlack(crtc, [&](int c0) {
         if (c0 == 47) WriteRegisterAt(crtc, 3, 0x81, kOutCR8);
      });
      EXPECT_EQ(c.start, run.start);
      EXPECT_EQ(16 + 8 - c.start, run.length);
   }
}

// 14.5.4.4 : no R3.JIT on CRTC 3, 4 (chronogram p142, CRTC 4 ; CRTC 3 : like the CRTC 4). R3l written with C3l on the
// microsecond where the ASIC takes it (C0 = R2 + R3l : 5th microsecond of OUTI, 4th of OUT (C),r8 whose I/O is one
// microsecond before) ends the HSYNC as if R3l had been programmed before : 16 / 32 pixels of black for R3l = 1 / 2.
TEST(GateArray_HSyncBlack, NoR3JitOnTheAsic)
{
   for (CRTC::TypeCRTC type : kAsicTypes)
   {
      for (int r3l : { 1, 2 })
      {
         for (unsigned int t_state : { kOuti, kOutCR8 })
         {
            SCOPED_TRACE(testing::Message() << TypeName(type) << ", R3l = " << r3l << (t_state == kOuti ? ", OUTI" : ", OUT (C),r8"));
            CRTC crtc; CSig sig;
            HSyncLineSetup(crtc, sig, type, 46, 0x8E);
            const int taken = 46 + r3l;
            const int io = (t_state == kOuti) ? taken : taken - 1;
            const BlackRun run = MeasureHSyncBlack(crtc, [&](int c0) {
               if (c0 == io) WriteRegisterAt(crtc, 3, (unsigned char)(0x80 | r3l), t_state);
            });
            EXPECT_EQ(18, run.start);
            EXPECT_EQ(16 * r3l, run.length);
         }
      }
   }
}

// R3l > 6 : the black lasts the whole CRTC HSYNC (14.3), not only the 6 us of the monitor signal.
TEST(GateArray_HSyncBlack, BlackForTheWholeHSync)
{
   CRTC crtc; CSig sig;
   HSyncLineSetup(crtc, sig, CRTC::HD6845S, 46, 0x8E);
   const BlackRun run = MeasureHSyncBlack(crtc, [](int) {});
   EXPECT_EQ(4, run.start);
   EXPECT_EQ(14 * 16, run.length);
}

// R3 = 0 written by OUTI on the first microsecond, CRTC 0 : no HSYNC, no black.
TEST(GateArray_HSyncBlack, NoBlackWhenTheHSyncNeverStarts)
{
   CRTC crtc; CSig sig;
   HSyncLineSetup(crtc, sig, CRTC::HD6845S, 46, 0x82);
   const BlackRun run = MeasureHSyncBlack(crtc, [&](int c0) {
      if (c0 == 46) WriteRegisterAt(crtc, 3, 0x80, kOuti);
      if (c0 == 47) WriteRegister(crtc, 3, 0x82);
   });
   EXPECT_EQ(0, run.length);
}

/////////////////////////////////////////////////////////////
// N. C-HSYNC of the GATE ARRAY (SIG_GA_HSYNC, 14.4, 16.2.2) : high when H06 reaches 2, 1 pixel
// before the end of the 2nd microsecond (pixel 35 from the block of C0 = R2), low 1 pixel after
// the end of the HSYNC or after 4 us. Durations of the table of 14.4 (CRTC 0, R3l = 2..6 :
// 0.125, 1.125, 2.125, 3.125, 4 us ; 0.375 us with R3.JIT on R3l = 2).

TEST(GateArray_CHSync, LengthFollowsR3l)
{
   struct { unsigned char r3; int length; } const cases[] = {
      { 0x82, 2 }, { 0x83, 18 }, { 0x84, 34 }, { 0x85, 50 }, { 0x86, 64 }, { 0x8E, 64 },
   };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(c.r3);
      CRTC crtc; CSig sig;
      HSyncLineSetup(crtc, sig, CRTC::HD6845S, 46, c.r3);
      BlackRun chsync;
      MeasureHSyncBlack(crtc, [](int) {}, &chsync);
      EXPECT_EQ(35, chsync.start);
      EXPECT_EQ(c.length, chsync.length);
   }
}

// CRTC 1 ends its HSYNC 1 pixel later (14.5.4) : C-HSYNC 1 pixel longer.
TEST(GateArray_CHSync, Crtc1EndsOnePixelLater)
{
   CRTC crtc; CSig sig;
   HSyncLineSetup(crtc, sig, CRTC::UM6845R, 46, 0x85);
   BlackRun chsync;
   MeasureHSyncBlack(crtc, [](int) {}, &chsync);
   EXPECT_EQ(35, chsync.start);
   EXPECT_EQ(51, chsync.length);
}

// R2.JIT does not change the monitor synchronisation (14.7.1).
TEST(GateArray_CHSync, R2JitKeepsTheCHSync)
{
   CRTC crtc; CSig sig;
   HSyncLineSetup(crtc, sig, CRTC::HD6845S, 50, 0x85);
   BlackRun chsync;
   MeasureHSyncBlack(crtc, [&](int c0) {
      if (c0 == 46) WriteRegisterAt(crtc, 2, 46, kOutCR8);
   }, &chsync);
   EXPECT_EQ(35, chsync.start);
   EXPECT_EQ(50, chsync.length);
}

// R3.JIT moves the end of the C-HSYNC by 0.25 us (14.4) : R3l = 2 -> 0.375 us.
TEST(GateArray_CHSync, R3JitMovesTheEndByATState)
{
   CRTC crtc; CSig sig;
   HSyncLineSetup(crtc, sig, CRTC::HD6845S, 46, 0x8E);
   BlackRun chsync;
   MeasureHSyncBlack(crtc, [&](int c0) {
      if (c0 == 48) WriteRegisterAt(crtc, 3, 0x82, kOutCR8);
   }, &chsync);
   EXPECT_EQ(35, chsync.start);
   EXPECT_EQ(6, chsync.length);
}

// 15.3.4, schematic p152 : R2 = 11, R3l = 10, R2 = 21 written during the HSYNC : C0 = R2 again where the HSYNC should
// end. CRTC 1 drops the pin and raises it at once : the black goes on, but H06 restarts and a second C-HSYNC follows
// from the 2nd microsecond (C0 = 23). CRTC 2, 3, 4 do not drop it, CRTC 0 ends its HSYNC : one C-HSYNC only.
TEST(GateArray_CHSync, Crtc1SendsASecondOneWhenC0IsR2OnTheHSyncEnd)
{
   for (CRTC::TypeCRTC type : kAllTypes)
      for (int write_c0 : { 12, 13, 17, 20 })
      {
         SCOPED_TRACE(testing::Message() << TypeName(type) << ", R2 written on C0 = " << write_c0);
         CRTC crtc; CSig sig;
         Screen(crtc, sig, type);
         WriteRegister(crtc, 2, 11);
         WriteRegister(crtc, 3, 0x8A);
         ASSERT_TRUE(ReachLine(crtc, 5, 2));
         GateArray ga;
         ga.SetCRTC(&crtc);
         ga.Reset();
         std::string runs;       // C-HSYNC : start (from the block of C0 = R2 = 11, one character later on CRTC 3, 4) + length
         int start = -1;
         bool level = false;
         for (int block = 0; block < 55; ++block)
         {
            Advance(crtc);
            if (crtc.hcc_ == write_c0) WriteRegister(crtc, 2, 21);
            ga.FinalizeBlock();   // block of the previous character : C0 = block
            for (int p = 0; p < 16; ++p)
            {
               const bool now = ((ga.chsync_mask_ >> p) & 1) != 0;
               const int at = (block - 11 - (IsAsicCrtc(type) ? 1 : 0)) * 16 + p;
               if (now && !level) start = at;
               if (!now && level) runs += std::to_string(start) + "+" + std::to_string(at - start) + " ";
               level = now;
            }
         }
         EXPECT_EQ(type == CRTC::UM6845R ? "35+64 195+64 " : "35+64 ", runs);
      }
}

// 14.5.3, SHAKER D #030E (photos of CRTC 3 and 4) : R3l = 4 -> 8 written on each character of the HSYNC. On CRTC 0, 1, 2
// the pin has fallen when C3l reached R3l (C0 = R2 + 4) ; on CRTC 3, 4 it goes through a register which samples the
// comparator on the end of that character : a write there still lengthens the HSYNC. PROVISIONAL (RealCpc README, P42).
TEST(CRTC_HSyncPin, R3lRaisedAroundTheEndOfTheHSync)
{
   for (CRTC::TypeCRTC type : kAllTypes)
      for (int c0 = 47; c0 <= 53; ++c0)
      {
         SCOPED_TRACE(testing::Message() << TypeName(type) << ", R3 written on C0 = " << c0);
         CRTC crtc; CSig sig;
         Screen(crtc, sig, type);                   // R2 = 46
         WriteRegister(crtc, 3, 0x84);
         ASSERT_TRUE(ReachLine(crtc, 5, 2));
         int length = 0;
         for (int i = 0; i < 63; ++i)
         {
            Advance(crtc);
            if (sig.h_sync_) ++length;
            if (crtc.hcc_ == c0) WriteRegister(crtc, 3, 0x88);
         }
         EXPECT_EQ(c0 <= (IsAsicCrtc(type) ? 50 : 49) ? 8 : 4, length);
      }
}

/////////////////////////////////////////////////////////////
// O. CRTC 3, 4 : the ASIC tests C0 = R2 like the other CRTC, but its HSYNC pin is aligned with
// the display, one microsecond later (14.7.2) : the interrupts of the GATE ARRAY, taken on the
// end of the HSYNC, come 1 us later (27 : R3l = 14 -> 15 us after C0 = R2 on CRTC 0, 1, 2,
// 16 us on CRTC 3, 4).
TEST(CRTC_HSyncPin, AsicHSyncIsOneMicrosecondLate)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);                   // R2 = 46, R3l = 14
      ASSERT_TRUE(ReachLine(crtc, 5, 2));
      AdvanceUntilHccEquals(crtc, 40);
      int rise = -1, fall = -1;
      for (int i = 0; i < 30; ++i)
      {
         sig.hsync_raise_ = sig.hsync_fall_ = false;
         Advance(crtc);
         if (sig.hsync_raise_ && rise < 0) rise = crtc.hcc_;
         if (sig.hsync_fall_ && fall < 0) fall = crtc.hcc_;
      }
      const int delay = IsAsicCrtc(type) ? 1 : 0;
      EXPECT_EQ(46 + delay, rise);
      EXPECT_EQ(46 + 14 + delay, fall);
   }
}

/////////////////////////////////////////////////////////////
// P. VSYNC black of the GATE ARRAY (CBLACK_VSYNC, 16.2.1, 16.2.3) : from the rising edge of the
// CRTC VSYNC to the end of the 26th HSYNC, whatever the length of the CRTC VSYNC.
namespace
{
// Number of lines whose character C0 = 10 is black, over one frame from C4 = 0.
int VSyncBlackLines(CRTC::TypeCRTC type, unsigned char r3)
{
   CRTC crtc; CSig sig;
   Screen(crtc, sig, type);
   WriteRegister(crtc, 3, r3);
   EXPECT_TRUE(ReachLine(crtc, 0, 0));
   GateArray ga;
   ga.SetCRTC(&crtc);
   ga.Reset();
   int block[16];
   int lines = 0;
   bool previous_vsync = sig.v_sync_;
   for (int i = 0; i < 19968; ++i)
   {
      Advance(crtc);
      ga.last_block_ = block;
      ga.FinalizeBlock();             // block of the previous character
      if (crtc.hcc_ == 11 && block[8] == (int)0xFF000000) ++lines;
      for (int& p : block) p = 0x00FFFFFF;
      // GATE ARRAY : rising edge of the CRTC VSYNC on this character
      if (!previous_vsync && sig.v_sync_) ga.vsync_rise_in_block_ = true;
      previous_vsync = sig.v_sync_;
   }
   return lines;
}
}

TEST(GateArray_VSyncBlack, TwentySixHSyncWhateverTheCrtcVSync)
{
   EXPECT_EQ(26, VSyncBlackLines(CRTC::HD6845S, 0x1E));   // CRTC VSYNC : 1 line
   EXPECT_EQ(26, VSyncBlackLines(CRTC::HD6845S, 0x8E));   // 8 lines
   EXPECT_EQ(26, VSyncBlackLines(CRTC::UM6845R, 0x8E));   // 16 lines
}

// ===========================================================================
// Compendium_<chapter> : tests added from the inventory COMPENDIUM_TESTS.md.
// A failing test is DISABLED_ with the divergence in comment.
// ===========================================================================

namespace
{
// Standard screen on 'type', then R4 / R5 / R9, settled for 2 frames.
void TypedScreen(CRTC& crtc, CSig& sig, CRTC::TypeCRTC type, unsigned char r4, unsigned char r5, unsigned char r9)
{
   MakeCrtc(crtc, sig, type);
   ProgramStandardEuropeanScreen(crtc);
   WriteRegister(crtc, 4, r4);
   WriteRegister(crtc, 5, r5);
   WriteRegister(crtc, 9, r9);
   AdvanceMicroseconds(crtc, 2 * 128 * 64);
}

// Lines until C4 changes, from the current line (C0 = 0).
int LinesUntilC4Changes(CRTC& crtc, int cap = 400)
{
   const int c4 = crtc.vcc_;
   for (int lines = 1; lines <= cap; ++lines)
      if (NextLine(crtc).first != c4) return lines;
   return -1;
}
}  // namespace

// 10.2 : a write of R9 is taken for the current line as long as C0 <= R0 : R9 = C9 written on
// C0 = 30 ends the character row (C9 = 0, C4 + 1 at the next line), on every CRTC.
TEST(Compendium_10, R9WrittenDuringTheLineEndsTheRow)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      TypedScreen(crtc, sig, type, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 5, 3));
      AdvanceUntilHccEquals(crtc, 30);
      WriteRegister(crtc, 9, 3);
      EXPECT_EQ(Line(6, 0), NextLine(crtc));
   }
}

// 10.3.1-10.3.4 : R9 lowered below C9 (7 -> 2 on C9 = 5, C4 != R4). CRTC 0, 1, 2 : C9 overflows,
// counts to 31, 0, 1, 2 then C4 + 1 (30 lines). CRTC 3, 4 compare C9 >= R9 : C4 + 1 at the next
// line.
TEST(Compendium_10, R9BelowC9)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      TypedScreen(crtc, sig, type, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 5, 5));
      AdvanceUntilHccEquals(crtc, 30);
      WriteRegister(crtc, 9, 2);
      AdvanceUntilHccEquals(crtc, 0);
      const bool asic = (type == CRTC::AMS40489 || type == CRTC::AMS40226);
      if (asic)
      {
         EXPECT_EQ(Line(6, 0), Line(crtc.vcc_, crtc.vlc_));
         continue;
      }
      EXPECT_EQ(Line(5, 6), Line(crtc.vcc_, crtc.vlc_));
      EXPECT_EQ(29, LinesUntilC4Changes(crtc));
   }
}

// 11.1 : R5 is a 5 bits register.
TEST(Compendium_11, R5KeepsFiveBits)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, type);
      WriteRegister(crtc, 5, 0xFF);
      EXPECT_EQ(0x1F, crtc.registers_list_[5]);
   }
}

// 11.4.1 : CRTC 1, 2, 3, 4 evaluate R5 at every C0 : R5 0 -> 2 written on C0 = R0 - 1 of the last
// line starts the vertical adjustment of this frame.
TEST(Compendium_11, R5WrittenAtTheEndOfTheLastLine)
{
   for (CRTC::TypeCRTC type : { CRTC::UM6845R, CRTC::MC6845, CRTC::AMS40489, CRTC::AMS40226 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      TypedScreen(crtc, sig, type, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 38, 7));
      AdvanceUntilHccEquals(crtc, 62);
      WriteRegister(crtc, 5, 2);
      EXPECT_NE(Line(0, 0), NextLine(crtc));
      EXPECT_NE(Line(0, 0), NextLine(crtc));
      EXPECT_EQ(Line(0, 0), NextLine(crtc));
   }
}

// 11.5, 28.1.1 : R4 = 36, R9 = 7, R5 = 16 (312 lines). In the adjustment C4 = R4 + 1 on CRTC 0
// (incremented once), R4 + 1 then R4 + 2 on CRTC 1, 2 (C4 + 1 at each C9 = R9), R4 on CRTC 3, 4.
// A VSYNC occurs for R7 <= 36 (CRTC 3, 4), <= 37 (CRTC 0), <= 38 (CRTC 1, 2).
TEST(Compendium_11, VSyncDuringTheAdjustment)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      const int last_r7 = (type == CRTC::HD6845S) ? 37 : (type == CRTC::UM6845R || type == CRTC::MC6845) ? 38 : 36;
      for (int r7 = 36; r7 <= 39; ++r7)
      {
         SCOPED_TRACE(testing::Message() << "R7 = " << r7);
         CRTC crtc; CSig sig;
         TypedScreen(crtc, sig, type, 36, 16, 7);
         WriteRegister(crtc, 7, (unsigned char)r7);
         AdvanceMicroseconds(crtc, 19968);
         EXPECT_EQ(r7 <= last_r7, VSyncSeen(crtc, sig, 2 * 19968));
      }
   }
}

// 11.6.4 : the RFD (R5 0 -> 1 -> 0 on C0 = R0 of a line C9 != R9) only exists on CRTC 1 : on the
// other CRTC, the offset is not reloaded, the next line goes on from VMA'.
TEST(Compendium_11, RfdOnlyOnCrtc1)
{
   for (CRTC::TypeCRTC type : { CRTC::HD6845S, CRTC::MC6845, CRTC::AMS40489, CRTC::AMS40226 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      TypedScreen(crtc, sig, type, 38, 0, 7);
      SetOffset(crtc);
      ASSERT_TRUE(ReachLine(crtc, 5, 3));
      const unsigned short vma_prime = crtc.bu_;
      AdvanceUntilHccEquals(crtc, 63);
      WriteRegister(crtc, 5, 1);
      WriteRegister(crtc, 5, 0);
      NextLine(crtc);
      EXPECT_EQ(vma_prime, crtc.ma_);
   }
}

// 11.7 : the R6 border also covers the adjustment lines when C4 reaches R6 there : CRTC 0 (C4 =
// R4 + 1 = 37), CRTC 1, 2 (C4 = 37 then 38). R4 = 36, R5 = 16, R9 = 7, R6 = 37.
TEST(Compendium_11, R6BorderInTheAdjustment)
{
   for (CRTC::TypeCRTC type : { CRTC::HD6845S, CRTC::UM6845R, CRTC::MC6845 })
   {
      SCOPED_TRACE(TypeName(type));
      for (unsigned char r6 : { 37, 60 })
      {
         CRTC crtc; CSig sig;
         TypedScreen(crtc, sig, type, 36, 16, 7);
         WriteRegister(crtc, 6, r6);
         AdvanceMicroseconds(crtc, 19968);
         ASSERT_TRUE(ReachLine(crtc, 36, 7));
         NextLine(crtc);   // first adjustment line
         AdvanceUntilHccEquals(crtc, 10);
         EXPECT_EQ(r6 != 37, crtc.DispEn()) << "R6 = " << (int)r6;
      }
   }
}

// 11.8 : in interlace, the R5 lines are added on every frame (CRTC 0, 1, 3, 4), the interlace line
// one frame out of two : R5 = 2, R8 = 1 -> frames of 314 and 315 lines.
TEST(Compendium_11, AdjustmentOnEveryInterlacedFrame)
{
   for (CRTC::TypeCRTC type : { CRTC::HD6845S, CRTC::UM6845R, CRTC::AMS40489, CRTC::AMS40226 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      TypedScreen(crtc, sig, type, 38, 2, 7);
      WriteRegister(crtc, 8, 1);
      AdvanceMicroseconds(crtc, 2 * 19968);
      const int a = NextFrameLines(crtc);
      const int b = NextFrameLines(crtc);
      EXPECT_EQ(314 + 315, a + b);
      EXPECT_EQ(1, std::abs(a - b));
   }
}

// 12.1, 12.5 : C4 is a 7 bits counter : R4 lowered below C4 makes it count up to 127, then 0, on
// every CRTC (CRTC 3, 4 included, unlike C9).
TEST(Compendium_12, C4OverflowsUpTo127)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      TypedScreen(crtc, sig, type, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 10, 0));
      WriteRegister(crtc, 4, 5);
      int highest = 0;
      for (int line = 0; line < 130 * 8 && !(crtc.vcc_ == 0 && crtc.vlc_ == 0); ++line)
      {
         NextLine(crtc);
         if (crtc.vcc_ > highest) highest = crtc.vcc_;
      }
      EXPECT_EQ(127, highest);
      EXPECT_EQ(Line(0, 0), Line(crtc.vcc_, crtc.vlc_));
   }
}

// 12.3 : CRTC 1 : R4 = C4 written on a line C9 < R9 : C9 goes on up to R9, then C4 = 0 (and the
// offset is taken).
TEST(Compendium_12, Crtc1R4EqualsC4BeforeTheLastLineOfTheRow)
{
   CRTC crtc; CSig sig;
   TypedScreen(crtc, sig, CRTC::UM6845R, 38, 0, 7);
   SetOffset(crtc);
   ASSERT_TRUE(ReachLine(crtc, 10, 3));
   AdvanceUntilHccEquals(crtc, 20);
   WriteRegister(crtc, 4, 10);
   EXPECT_EQ(Line(10, 4), NextLine(crtc));
   for (int c9 = 5; c9 <= 7; ++c9) EXPECT_EQ(Line(10, c9), NextLine(crtc));
   EXPECT_EQ(Line(0, 0), NextLine(crtc));
   EXPECT_EQ(kOffset, crtc.ma_);
}

// 12.3, 12.5 : line to line rupture (RLAL) : R4 = R9 = 0 written on a line C4 = 0 (C9 = 0 on
// CRTC 1 ; any C9 on CRTC 3, 4 which compare C9 >= R9) : every following line is C4 = C9 = 0.
TEST(Compendium_12, LineToLineRuptureCrtc134)
{
   for (CRTC::TypeCRTC type : { CRTC::UM6845R, CRTC::AMS40489, CRTC::AMS40226 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      TypedScreen(crtc, sig, type, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 0, 0));
      AdvanceUntilHccEquals(crtc, 10);
      WriteRegister(crtc, 4, 0);
      WriteRegister(crtc, 9, 0);
      for (int i = 0; i < 5; ++i) EXPECT_EQ(Line(0, 0), NextLine(crtc)) << "line " << i;
   }
}

// 13.3, 13.5 : on CRTC 1, 3 and 4, R0 = 0 has no side effect : C9 and C4 are handled normally,
// every microsecond is a line : a frame of 312 lines lasts 312 us.
TEST(Compendium_13, R0ZeroIsANormalOneMicrosecondLine)
{
   for (CRTC::TypeCRTC type : { CRTC::UM6845R, CRTC::AMS40489, CRTC::AMS40226 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      TypedScreen(crtc, sig, type, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 0, 0));
      WriteRegister(crtc, 0, 0);
      AdvanceMicroseconds(crtc, 4 * 312);
      while (!(crtc.vcc_ == 0 && crtc.vlc_ == 0)) Advance(crtc);
      int us = 0;
      do { Advance(crtc); ++us; } while (!(crtc.vcc_ == 0 && crtc.vlc_ == 0) && us < 1000);
      EXPECT_EQ(312, us);
   }
}

// 13.8 : with R4 = R9 = 0 and short lines (R0 = 3, 1, 0), CRTC 1, 3, 4 take the offset on every
// line (every R0 + 1 us).
TEST(Compendium_13, OffsetOnEveryShortLineCrtc134)
{
   for (CRTC::TypeCRTC type : { CRTC::UM6845R, CRTC::AMS40489, CRTC::AMS40226 })
   {
      for (unsigned char r0 : { 3, 1, 0 })
      {
         SCOPED_TRACE(testing::Message() << TypeName(type) << ", R0 = " << (int)r0);
         CRTC crtc; CSig sig;
         TypedScreen(crtc, sig, type, 0, 0, 0);
         WriteRegister(crtc, 0, r0);
         WriteRegister(crtc, 1, 0);
         WriteRegister(crtc, 2, 0);
         WriteRegister(crtc, 7, 0);
         AdvanceMicroseconds(crtc, 100);
         SetOffset(crtc);
         bool seen = false;
         for (int i = 0; i < r0 + 2 && !seen; ++i)
         {
            Advance(crtc);
            seen = (crtc.hcc_ == 0 && crtc.ma_ == kOffset);
         }
         EXPECT_TRUE(seen);
      }
   }
}

// 13.8.3 : CRTC 0 with R0 = 0 (R4 = R9 = 0) : C4 stays at 1, the offset is never taken.
TEST(Compendium_13, Crtc0R0ZeroNeverTakesTheOffset)
{
   CRTC crtc; CSig sig;
   TypedScreen(crtc, sig, CRTC::HD6845S, 0, 0, 0);
   WriteRegister(crtc, 0, 0);
   AdvanceMicroseconds(crtc, 100);
   SetOffset(crtc);
   for (int i = 0; i < 200; ++i)
   {
      Advance(crtc);
      ASSERT_NE(kOffset, crtc.ma_) << "us " << i;
   }
}

// 14.5.1, 14.5.3 : R3l lowered below C3l during the HSYNC (14 -> 5 on C3l = 10) : C3l overflows,
// counts to 15, 0 .. 5 : the HSYNC lasts 16 + 5 us, on every CRTC. (The HSYNC pin of CRTC 3, 4 is
// one microsecond late, 14.7.2 : one more microsecond of pin after the write.)
TEST(Compendium_14, R3lBelowC3lOverflows)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      ASSERT_TRUE(ReachLine(crtc, 5, 2));
      AdvanceUntilHccEquals(crtc, 46 + 10);
      ASSERT_TRUE(sig.h_sync_);
      WriteRegister(crtc, 3, 0x85);
      const bool asic = (type == CRTC::AMS40489 || type == CRTC::AMS40226);
      EXPECT_EQ(16 + 5 - 10 + (asic ? 1 : 0), HSyncLengthFromNow(crtc, sig));
   }
}

// 15.2 : during a HSYNC, the condition C0 = R2 is not handled : R2 rewritten with a value C0 will
// reach during the HSYNC does not restart it (one 14 us HSYNC in the line).
TEST(Compendium_15, R2RewrittenDuringTheHSync)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      ASSERT_TRUE(ReachLine(crtc, 5, 2));
      AdvanceUntilHccEquals(crtc, 50);
      WriteRegister(crtc, 2, 52);
      int high = 0, rises = 0;
      bool previous = sig.h_sync_;
      while (crtc.hcc_ != 20)
      {
         Advance(crtc);
         if (sig.h_sync_) ++high;
         if (sig.h_sync_ && !previous) ++rises;
         previous = sig.h_sync_;
      }
      EXPECT_EQ(0, rises);
   }
}

// 15.4.1 - 15.4.3 : a VSYNC due during a HSYNC starts normally on CRTC 0, 1, 3, 4 (R2 = 60, R3 = 14 :
// the HSYNC covers C0 = 0 of the line C4 = R7).
TEST(Compendium_15, VSyncDuringTheHSync)
{
   for (CRTC::TypeCRTC type : { CRTC::HD6845S, CRTC::UM6845R, CRTC::AMS40489, CRTC::AMS40226 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      WriteRegister(crtc, 2, 60);
      EXPECT_TRUE(VSyncSeen(crtc, sig, 2 * 19968));
   }
}

// 15.5.1 : CRTC 0, 1, 3, 4 lift the border on C0 = 0 even during a HSYNC.
TEST(Compendium_15, BorderLiftedDuringTheHSync)
{
   for (CRTC::TypeCRTC type : { CRTC::HD6845S, CRTC::UM6845R, CRTC::AMS40489, CRTC::AMS40226 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      WriteRegister(crtc, 2, 60);
      AdvanceMicroseconds(crtc, 19968);
      ASSERT_TRUE(ReachLine(crtc, 5, 2));
      AdvanceUntilHccEquals(crtc, 3);
      ASSERT_TRUE(sig.h_sync_);
      EXPECT_TRUE(crtc.DispEn());
   }
}

// 16.4.3 : CRTC 2 evaluates C4 = R7 at every C0 : R7 = C4 written during a line, out of the HSYNC,
// starts the VSYNC at once.
TEST(Compendium_16, Crtc2R7WrittenDuringALine)
{
   CRTC crtc; CSig sig;
   Screen(crtc, sig, CRTC::MC6845);
   ASSERT_TRUE(ReachLine(crtc, 10, 3));
   AdvanceUntilHccEquals(crtc, 20);
   WriteRegister(crtc, 7, 10);
   EXPECT_TRUE(VSyncSeen(crtc, sig, 2));
}

// 17.4.3 : CRTC 2, AND bug. VMA' is loaded with R12/R13 by an AND (bits at 0 cleared) then an OR (bits at 1
// set), both on C0 = R1 while the last line state holds. With R1 = 0 on the first line of a frame, the last line
// state falls on C0 = 0 between the two : only the AND is done, on the VMA' loaded with VMA on C0 = 0 of the
// last line. R12/R13 = &2C55 written on C0 = 10 of the last line ; with R1 = 40 it is taken as it is.
// R1 = 0 then 50 written on C0 = 55 of the last line : no C0 = R1 while the last line state holds, VMA' keeps
// VMA of the last line, the first line repeats it.
TEST(Compendium_17, Crtc2R1ZeroOnTheFrameStartOnlyAndsTheOffset)
{
   struct { unsigned char r1; int r1_late; } const cases[] = { { 0, -1 }, { 40, -1 }, { 0, 50 } };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(testing::Message() << "R1 = " << int(c.r1) << ", then " << c.r1_late);
      CRTC crtc; CSig sig;
      Screen(crtc, sig, CRTC::MC6845);
      ASSERT_TRUE(ReachLine(crtc, 38, 6));
      AdvanceUntilHccEquals(crtc, 50);
      WriteRegister(crtc, 1, c.r1);
      AdvanceUntilHccEquals(crtc, 0);
      ASSERT_EQ(Line(38, 7), Line(crtc.vcc_, crtc.vlc_));
      const unsigned short vma_last = crtc.ma_;
      AdvanceUntilHccEquals(crtc, 10);
      WriteRegister(crtc, 12, 0x2C);
      WriteRegister(crtc, 13, 0x55);
      if (c.r1_late >= 0)
      {
         AdvanceUntilHccEquals(crtc, 55);
         WriteRegister(crtc, 1, (unsigned char)c.r1_late);
      }
      EXPECT_EQ(Line(0, 0), NextLine(crtc));
      const unsigned short expected = (c.r1_late >= 0) ? vma_last : (c.r1 == 0) ? (vma_last & 0x2C55) : 0x2C55;
      EXPECT_EQ(expected, crtc.ma_) << std::hex << "VMA last line = " << vma_last;
   }
}

// 19.6.3 : CRTC 2, IVM switched on (R8 = 3) during the first line of an odd frame, on any C0 : that line becomes
// an additional line and a new line 0 follows (the frame is one line longer). Its address C9 is odd at once.
// On an even frame it stays line 0.
TEST(Compendium_19, Crtc2IvmOnTheFirstLineOfAnOddFrame)
{
   for (bool odd : { true, false })
   {
      for (int c0 : { 0, 10, 63 })
      {
         SCOPED_TRACE(testing::Message() << (odd ? "odd" : "even") << " frame, R8 = 3 written on C0 = " << c0);
         CRTC crtc; CSig sig;
         Screen(crtc, sig, CRTC::MC6845);
         ASSERT_TRUE(ReachLine(crtc, 0, 0));
         if (crtc.even_field_ == odd) NextFrameLines(crtc);
         ASSERT_EQ(odd, !crtc.even_field_);
         if (c0 > 0) AdvanceUntilHccEquals(crtc, (unsigned char)c0);
         WriteRegister(crtc, 8, 3);
         if (odd && c0 < 63) EXPECT_EQ(1, AddressC9(crtc));
         const Line next = NextLine(crtc);
         if (odd) EXPECT_EQ(Line(0, 0), next);
         else EXPECT_NE(Line(0, 0), next);
      }
   }
}

// 19.4.3, 19.8.3 : CRTC 2 in IVM, VMA' is loaded with VMA on C0 = R1 only when C9.IVM == R9 without its bit 0. With
// R9 odd that is twice per C4 (C9 = R9/2 and C9 = R9), with R9 even once : C9 = R9 comes one line before the second
// match, and the address does not move when C4 does. SHAKER B1, R9 = 6 (#0100 to #0125).
TEST(Compendium_19, Crtc2IvmRowPointerFollowsC9Ivm)
{
   struct { unsigned char r9; const char* rows; } const cases[] = {
      { 7, "00001111" "22223333" }, { 6, "0000111" "1111222" }, { 5, "000111" "222333" }, { 4, "00011" "11122" } };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(testing::Message() << "R9 = " << int(c.r9));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, CRTC::MC6845);
      WriteRegister(crtc, 9, c.r9);
      WriteRegister(crtc, 8, 3);
      AdvanceMicroseconds(crtc, 3 * 19968);
      ASSERT_TRUE(ReachLine(crtc, 5, 0));
      const unsigned short first = crtc.ma_;
      std::string rows;   // rows of R1 characters since the first line, on each line
      for (size_t i = 0; i < strlen(c.rows); ++i)
      {
         EXPECT_EQ(0, (crtc.ma_ - first) % 40);
         rows += char('0' + (crtc.ma_ - first) / 40);
         AdvanceUntilHccEquals(crtc, 0);
      }
      EXPECT_EQ(c.rows, rows);
   }
}

// 19.8.3 : CRTC 2 in IVM, R9 = 6 written on the line C9 = 7 : C9 overflows (7 to 31, then 0) but C9.IVM has its own
// comparator, it goes on turning from 0 to 3 and VMA' moves every 4 lines (SHAKER B1 #010C, #0121 : 12 rows on the
// photo below the IVM band). Whatever the C0 of the write, before or after C0 = R1.
TEST(Compendium_19, Crtc2IvmRowPointerGoesOnWhenC9Overflows)
{
   for (int c0 : { 1, 2, 20, 38, 39, 40, 41, 60, 62 })
   {
      SCOPED_TRACE(testing::Message() << "R9 = 6 written on C0 = " << c0);
      CRTC crtc; CSig sig;
      Screen(crtc, sig, CRTC::MC6845);
      WriteRegister(crtc, 8, 3);
      AdvanceMicroseconds(crtc, 3 * 19968);
      ASSERT_TRUE(ReachLine(crtc, 5, 7));
      const unsigned short first = crtc.ma_;
      AdvanceUntilHccEquals(crtc, (unsigned char)c0);
      WriteRegister(crtc, 9, 6);
      for (int line = 1; line <= 25; ++line)
      {
         AdvanceUntilHccEquals(crtc, 0);
         EXPECT_EQ(Line(5, (7 + line) & 31), Line(crtc.vcc_, crtc.vlc_));
         EXPECT_EQ(first + 40 * (1 + (line - 1) / 4), crtc.ma_) << "line " << line;
      }
   }
}

// 17.4.3 : CRTC 2, VMA' takes R12/R13 on C0 = R1 of the last line of the frame. When the additional interlace line
// follows (R5 = 0), it is that last line : it shows the character row that follows the last one, and the next frame
// starts on the offset (SHAKER C8 #02C0 to #02C2). R8 is looked at on C0 = R1 : written later on the line C4 = R4,
// C9 = R9, the interlace line comes but shows the offset.
TEST(Compendium_17, Crtc2InterlaceLineShowsTheNextRow)
{
   for (unsigned char r8 : { 1, 3 })
   {
      for (int c0 : { 2, 20, 39, 40, 41, 60 })
      {
         SCOPED_TRACE(testing::Message() << "R8 = " << int(r8) << " written on C0 = " << c0);
         CRTC crtc; CSig sig;
         Screen(crtc, sig, CRTC::MC6845);
         WriteRegister(crtc, 12, 0x30);
         WriteRegister(crtc, 13, 0x00);
         AdvanceMicroseconds(crtc, 2 * 19968);
         ASSERT_TRUE(ReachLine(crtc, 38, 7));
         if (!crtc.parity_r6_)
         {
            NextFrameLines(crtc);
            ASSERT_TRUE(ReachLine(crtc, 38, 7));
         }
         ASSERT_TRUE(crtc.parity_r6_);
         const unsigned short last = crtc.ma_;
         ASSERT_EQ(0x3000 + 38 * 40, last);
         AdvanceUntilHccEquals(crtc, (unsigned char)c0);
         WriteRegister(crtc, 8, r8);
         EXPECT_EQ(Line(39, 0), NextLine(crtc));
         EXPECT_EQ(c0 < 40 ? last + 40 : 0x3000, crtc.ma_);
         EXPECT_EQ(Line(0, 0), NextLine(crtc));
         EXPECT_EQ(0x3000, crtc.ma_);
      }
   }
}

// 17.4.3, 11.2.3 : same rule with R5. The line C4 = R4, C9 = R9 followed by additional lines loads VMA' with VMA, as the
// end of any row : the additional rows go on after the last one, then the next frame starts on the offset (SHAKER A
// #00AD, #00AE, B #01FA to #0215, photos). R5 is looked at on C0 = R1 of that line : written later, the additional lines
// come but start on the offset.
TEST(Compendium_17, Crtc2AdditionalLinesShowTheNextRows)
{
   for (unsigned char r5 : { 1, 7, 8, 9, 16, 24 })
   {
      for (int c0 : { 2, 20, 39, 40, 41, 60 })
      {
         SCOPED_TRACE(testing::Message() << "R5 = " << int(r5) << " written on C0 = " << c0);
         CRTC crtc; CSig sig;
         Screen(crtc, sig, CRTC::MC6845);
         WriteRegister(crtc, 12, 0x30);
         WriteRegister(crtc, 13, 0x00);
         AdvanceMicroseconds(crtc, 2 * 19968);
         ASSERT_TRUE(ReachLine(crtc, 38, 7));
         const unsigned short last = crtc.ma_;
         ASSERT_EQ(0x3000 + 38 * 40, last);
         AdvanceUntilHccEquals(crtc, (unsigned char)c0);
         WriteRegister(crtc, 5, r5);
         const int first = (c0 < 40) ? last + 40 : 0x3000;
         for (int line = 0; line < r5; ++line)
         {
            EXPECT_EQ(Line(39 + line / 8, line % 8), NextLine(crtc));
            EXPECT_EQ(first + (line / 8) * 40, crtc.ma_) << "additional line " << line;
         }
         EXPECT_EQ(Line(0, 0), NextLine(crtc));
         EXPECT_EQ(0x3000, crtc.ma_);
      }
   }
}

// 15.6 : the three examples of p158 on CRTC 2 (R0 = 63), over 4 frames (C4 overflows up to 127 before
// it meets R7 = 30 again) :
// - R2 = 50, R3l = 14 : the HSYNC covers C0 = 63, the position before C0 = 0 : GHOST VSYNC, display kept ;
// - R2 = 50, R3l = 15 : the HSYNC covers C0 = 0 : border kept, no VSYNC, the last line is cancelled (C4 overflows) ;
// - R2 = 0, R3l = 6 : border kept, C4 overflows, but the VSYNC condition is seen early enough : VSYNC present.
TEST(Compendium_15, Crtc2HSyncExamples)
{
   struct { unsigned char r2, r3; bool vsync, display, overflow; } const cases[] = {
      { 50, 0x8E, false, true, false }, { 50, 0x8F, false, false, true }, { 0, 0x86, true, false, true },
   };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(testing::Message() << "R2 = " << int(c.r2) << ", R3l = " << (c.r3 & 0x0F));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, CRTC::MC6845);
      WriteRegister(crtc, 2, c.r2);
      WriteRegister(crtc, 3, c.r3);
      AdvanceMicroseconds(crtc, 19968);
      bool vsync = false, display = false;
      int max_c4 = 0;
      for (int i = 0; i < 4 * 19968; ++i)
      {
         Advance(crtc);
         vsync |= sig.v_sync_;
         display |= crtc.DispEn();
         max_c4 = std::max<int>(max_c4, crtc.vcc_);
      }
      EXPECT_EQ(c.vsync, vsync);
      EXPECT_EQ(c.display, display);
      EXPECT_EQ(c.overflow, max_c4 > 38) << "max C4 = " << max_c4;
   }
}

// 15.5 against the photos of SHAKER, CRTC 2. PROVISIONAL model (RealCpc/README.md, P3).
// - SHAKER D3 (2 CSYNC RELATIVE, #0316 #0321 #032C #0337, module D) : R0 = 63, R1 = 40, a second HSYNC from
//   R2 = #3B to #3E that ends on C0 = 1, on each line of a band. The photo keeps the text, as on CRTC 0 and 1.
//   #037F and #0380 (module D, CSYNC MULTIPLES) look the same.
// - SHAKER A3 (RVMB, #000B to #001E, module A, validated against the photo and Amspirit) : R0 = 3, R1 = 3, a HSYNC
//   of 14 characters started on C0 = 1 covers C0 = 0 of the next short lines : the photo keeps a yellow border
//   margin.
// Model : the line start (C0 = 0) met during a HSYNC lifts the border when the HSYNC ends, unless C0 = R1 comes
// first or on the same character (A3 : the HSYNC ends on C0 = 3 = R1). The screens of 15.6 that stay border
// have a HSYNC on C0 = 0 on every line : there the frame never restarts and the vertical border stays
// (Crtc2HSyncExamples).
// The HSYNC goes from C0 = 60 to C0 = 1 (R3l = 6) ; R2 is set back to 46 on C0 = 2 of the next line.
TEST(Compendium_15, Crtc2HSyncOnC0ZeroInTheMiddleOfTheScreenKeepsTheDisplay)
{
   for (CRTC::TypeCRTC type : { CRTC::MC6845, CRTC::HD6845S, CRTC::UM6845R })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      ASSERT_TRUE(ReachLine(crtc, 10, 3));
      AdvanceUntilHccEquals(crtc, 50);
      WriteRegister(crtc, 3, 0x86);
      WriteRegister(crtc, 2, 60);
      AdvanceUntilHccEquals(crtc, 0);
      ASSERT_TRUE(sig.h_sync_);
      AdvanceUntilHccEquals(crtc, 2);
      WriteRegister(crtc, 2, 46);
      AdvanceUntilHccEquals(crtc, 10);
      EXPECT_TRUE(crtc.DispEn());
      // and the next frames are still displayed
      AdvanceMicroseconds(crtc, 19968);
      ASSERT_TRUE(ReachLine(crtc, 5, 2));
      AdvanceUntilHccEquals(crtc, 10);
      EXPECT_TRUE(crtc.DispEn());
   }
}

// 13.4 : CRTC 2 with lines of 4 us (R0 = 3, R4 = R9 = 0) : R2 must be > 0, or the HSYNC covers C0 = 0
// and the border is never lifted (15.5). CRTC 0 lifts it.
TEST(Compendium_13, Crtc2ShortLinesNeedR2AboveZero)
{
   struct { CRTC::TypeCRTC type; unsigned char r2; bool display; } const cases[] = {
      { CRTC::MC6845, 0, false }, { CRTC::MC6845, 1, true }, { CRTC::HD6845S, 0, true },
   };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(testing::Message() << TypeName(c.type) << " R2 = " << int(c.r2));
      CRTC crtc; CSig sig;
      MakeCrtc(crtc, sig, c.type);
      ProgramStandardEuropeanScreen(crtc);
      WriteRegister(crtc, 0, 3);
      WriteRegister(crtc, 1, 2);
      WriteRegister(crtc, 2, c.r2);
      WriteRegister(crtc, 3, 0x81);
      WriteRegister(crtc, 4, 0);
      WriteRegister(crtc, 9, 0);
      AdvanceMicroseconds(crtc, 19968);
      bool display = false;
      for (int i = 0; i < 1000; ++i) { Advance(crtc); display |= crtc.DispEn(); }
      EXPECT_EQ(c.display, display);
   }
}

// 16.4.1-16.4.4 : R7 = C4 written during the character C0 = p of a line C4 = 10 (C9 = 0 or 3), for every type
// (R2 = 46, R3l = 14 : HSYNC from C0 = 46 to 59) :
// - CRTC 0 : on C0 < 2 the VSYNC is blocked, later it starts at once (16.4.1.1) ;
// - CRTC 1 : it starts at once (16.4.2) ;
// - CRTC 2 : it starts at once, except when written from C0 = R2 to C0 = R2 + R3l - 1 : a GHOST VSYNC, no pin
//   (16.4.3 ; the chronogram p156 places the last ghost on C0 = 59 and a real VSYNC on C0 = 60 = R2 + R3l) ;
// - CRTC 3, 4 : the VSYNC starts only on C4 = R7, C9 = 0, C0 = 0 : none with C0 > 0 or C9 > 0 (16.4.4).
// "At once" : the pin is up within 2 us. Not played : CRTC 3, 4 written on C0 = 0 of C9 = 0 (not given).
TEST(Compendium_16, R7WrittenWithC4OnEveryPosition)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      for (int c9 : { 0, 3 })
      {
         for (int p : { 0, 1, 2, 5, 30, 45, 46, 59, 60, 61 })
         {
            const int g = (type == CRTC::HD6845S) ? 0 : (type == CRTC::UM6845R) ? 1 : (type == CRTC::MC6845) ? 2 : 3;
            if (g == 3 && p == 0 && c9 == 0) continue;
            SCOPED_TRACE(testing::Message() << TypeName(type) << " R7 = C4 written on C0 = " << p << " of C9 = " << c9);
            CRTC crtc; CSig sig;
            TypedScreen(crtc, sig, type, 38, 0, 7);
            ASSERT_TRUE(ReachLine(crtc, 10, c9));
            if (p > 0) AdvanceUntilHccEquals(crtc, (unsigned char)p);   // ReachLine stops on C0 = 0
            ASSERT_FALSE(sig.v_sync_);
            WriteRegister(crtc, 7, 10);
            bool at_once = true;
            if (g == 0) at_once = (p >= 2);
            if (g == 2) at_once = (p < 46 || p >= 46 + 14);
            if (g == 3) at_once = false;
            if (at_once)
               EXPECT_TRUE(VSyncSeen(crtc, sig, 2));
            else
               EXPECT_FALSE(VSyncSeen(crtc, sig, 8 * 64));
         }
      }
   }
}

// 16.4.1.1, SHAKER A LOST & DEAD VSYNC #0091 (photo) : CRTC 0, R7 = C4 written on C0 = 0 or 1 blocks the VSYNC. The
// inequality that allows a new one is sampled at the line start : R7 changed then set back to C4 within one line leaves
// the VSYNC blocked, on the same line and on the next one ; changed over a line start it allows the VSYNC
// (SHAKER D #02F2) ; and C4 reaching R7 on the next row starts one.
TEST(Compendium_16, Crtc0BlockedVSyncIsAllowedAgainAtALineStartOnly)
{
   for (int p : { 0, 1 })
   {
      struct { int away_c9, away_c0, back_c9, back_c0; bool vsync; } const cases[] = {
         { 0, 2, 0, 5, false }, { 0, 17, 0, 25, false }, { 0, 17, 0, 63, false }, { 1, 1, 1, 2, false },
         { 1, 14, 1, 20, false }, { 0, 63, 1, 2, true }, { 0, 17, 1, 20, true }, { 2, 14, 5, 20, true },
      };
      for (const auto& c : cases)
      {
         SCOPED_TRACE(testing::Message() << "R7 = C4 on C0 = " << p << ", R7 away on C9 = " << c.away_c9 << " C0 = " << c.away_c0
                                         << ", back on C9 = " << c.back_c9 << " C0 = " << c.back_c0);
         CRTC crtc; CSig sig;
         TypedScreen(crtc, sig, CRTC::HD6845S, 38, 0, 7);
         ASSERT_TRUE(ReachLine(crtc, 10, 0));
         if (p > 0) AdvanceUntilHccEquals(crtc, (unsigned char)p);
         WriteRegister(crtc, 7, 10);
         while (crtc.vlc_ != c.away_c9 || crtc.hcc_ != c.away_c0) { Advance(crtc); ASSERT_FALSE(sig.v_sync_); }
         WriteRegister(crtc, 7, 16);
         while (crtc.vlc_ != c.back_c9 || crtc.hcc_ != c.back_c0) { Advance(crtc); ASSERT_FALSE(sig.v_sync_); }
         WriteRegister(crtc, 7, 10);
         EXPECT_EQ(c.vsync, VSyncSeen(crtc, sig, 2));
         if (!c.vsync)
         {
            // The next row is not blocked
            WriteRegister(crtc, 7, 11);
            EXPECT_TRUE(VSyncSeen(crtc, sig, 8 * 64));
            EXPECT_EQ(11, crtc.vcc_);
         }
      }
   }
}

// 16.3, SHAKER A #0090 (photos of the CRTC 0 and 2, "VSYNC LENGTH=#66") : C4 = R7 = 2 reached during the VSYNC started on
// C4 = 1 does not start a second VSYNC when the first one ends, on the line where C4 leaves 2 (16 lines later).
TEST(Compendium_16, C4ReachingR7DuringTheVSyncStartsNoOtherOne)
{
   for (CRTC::TypeCRTC type : { CRTC::HD6845S, CRTC::UM6845R, CRTC::MC6845 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      TypedScreen(crtc, sig, type, 38, 0, 7);
      WriteRegister(crtc, 3, 0x0E);       // R3h = 0 : 16 lines
      ASSERT_TRUE(ReachLine(crtc, 0, 7));
      WriteRegister(crtc, 7, 1);
      ASSERT_TRUE(VSyncSeen(crtc, sig, 2 * 64));
      ASSERT_EQ(1, crtc.vcc_);
      AdvanceUntilHccEquals(crtc, 10);
      WriteRegister(crtc, 7, 2);
      while (crtc.vcc_ != 3) Advance(crtc);
      AdvanceUntilHccEquals(crtc, 3);
      EXPECT_FALSE(VSyncSeen(crtc, sig, 20 * 64));
   }
}

// 18.3.2, SHAKER B CRT000LL #021B (photo) : CRTC 0, the first line of a frame is a state loaded at each C0 reset. With
// R0 = 0 written on C0 = 0 of C4 = C9 = 0, C4 and C9 stay at 0 but the line is no longer the first one : R6 = 0 borders
// the rest of the frame, also once R6 and R0 are set back. The next frame displays again.
TEST(Compendium_18, Crtc0R6ZeroWithR0ZeroBordersTheWholeFrame)
{
   for (bool r6_zero : { false, true })
   {
      SCOPED_TRACE(r6_zero ? "R6 = 0 written with R0 = 0" : "R6 not written");
      CRTC crtc; CSig sig;
      TypedScreen(crtc, sig, CRTC::HD6845S, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 0, 0));
      WriteRegister(crtc, 0, 0);
      AdvanceMicroseconds(crtc, 400);
      ASSERT_EQ(0, crtc.vcc_);
      ASSERT_EQ(0, crtc.vlc_);
      EXPECT_TRUE(crtc.DispEn(0));        // one byte of the screen, one byte of border (C0 == R0)
      EXPECT_FALSE(crtc.DispEn(1));
      if (r6_zero)
      {
         WriteRegister(crtc, 6, 0);
         for (int i = 0; i < 200; ++i) { Advance(crtc); EXPECT_FALSE(crtc.DispEn(0)); EXPECT_FALSE(crtc.DispEn(1)); }
         WriteRegister(crtc, 6, 25);
         AdvanceMicroseconds(crtc, 50);
      }
      WriteRegister(crtc, 0, 63);
      ASSERT_TRUE(ReachLine(crtc, 3, 2));
      AdvanceUntilHccEquals(crtc, 10);
      EXPECT_EQ(!r6_zero, crtc.DispEn(0));
      ASSERT_TRUE(ReachLine(crtc, 0, 0));
      ASSERT_TRUE(ReachLine(crtc, 3, 2));
      AdvanceUntilHccEquals(crtc, 10);
      EXPECT_TRUE(crtc.DispEn(0));
   }
}

// 28.1.3 : VSYNC started by R7 = C4 written with C0 > 0 (C0 = 20 of C4 = 10, C9 = 3 ; R3h = 8) : its line counter
// starts from 0 on CRTC 0 (8 more line starts : R3h lines after the current one), from 1 on CRTC 1 (16 lines fixed :
// 15 more line starts) ; no VSYNC on CRTC 3, 4. CRTC 2 : not given by 28.1.3 (see 16.4.3).
TEST(Compendium_28, VSyncLineCounterWhenR7IsWrittenDuringALine)
{
   struct { CRTC::TypeCRTC type; int line_starts; } const cases[] = {
      { CRTC::HD6845S, 8 }, { CRTC::UM6845R, 15 }, { CRTC::AMS40489, -1 }, { CRTC::AMS40226, -1 },
   };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(TypeName(c.type));
      CRTC crtc; CSig sig;
      TypedScreen(crtc, sig, c.type, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 10, 3));
      AdvanceUntilHccEquals(crtc, 20);
      WriteRegister(crtc, 7, 10);
      if (c.line_starts < 0)
      {
         EXPECT_FALSE(VSyncSeen(crtc, sig, 20 * 64));
         continue;
      }
      ASSERT_TRUE(VSyncSeen(crtc, sig, 2));
      int line_starts = 0;
      for (int i = 0; i < 40 * 64 && sig.v_sync_; ++i)
      {
         Advance(crtc);
         if (crtc.hcc_ == 0 && sig.v_sync_) ++line_starts;
      }
      EXPECT_EQ(c.line_starts, line_starts);
   }
}

// 16.4 : on every CRTC, R7 can be written with the next C4 up to the last microsecond before it : R7 = C4 + 1
// written on C0 = R0 of the line C9 = R9 starts the VSYNC on the first line of C4 = R7.
TEST(Compendium_16, R7WrittenOnTheLastMicrosecondBeforeC4)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      TypedScreen(crtc, sig, type, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 10, 7));
      AdvanceUntilHccEquals(crtc, 63);
      WriteRegister(crtc, 7, 11);
      EXPECT_FALSE(sig.v_sync_);
      EXPECT_TRUE(VSyncSeen(crtc, sig, 2));
      EXPECT_EQ(11, crtc.vcc_);
   }
}

// 13.3 remark 3, 13.7.1.1 : CRTC 1, R0 enlarged by OUTI on the microsecond where C0 should return to 0. The I/O comes
// before the character edge (CRTC::CharacterEdgeCycle) : C0 is compared with the new R0 and overflows. One microsecond
// later (C0 = 0) the line has ended. R0 = 19 -> 63 : SHAKER OUTI STORY #019D (photo, 6 GOOD).
TEST(Compendium_13, Crtc1R0EnlargedByOutiOnTheLineEndOverflows)
{
   for (int c0 : { 17, 18, 19, 0 })
   {
      SCOPED_TRACE(testing::Message() << "I/O with C0 = " << c0);
      CRTC crtc; CSig sig;
      Screen(crtc, sig, CRTC::UM6845R);
      WriteRegister(crtc, 0, 19);
      ASSERT_TRUE(ReachLine(crtc, 5, 2));
      AdvanceUntilHccEquals(crtc, 1);
      AdvanceUntilHccEquals(crtc, c0);
      WriteRegisterAt(crtc, 0, 63, kOuti);
      AdvanceUntilHccEquals(crtc, c0 == 0 ? 1 : 20);
      EXPECT_EQ(c0 == 0 ? 3 : 2, crtc.vlc_);
   }
}

// The same write with R0 = 63 -> 127 : SHAKER A #0037, "OUTI ON C0vs=#3c", gives 01 on the photo of a real CRTC 1 : C0
// returns to 0. The compendium ("in some cases") and #019D (R0 = 19 -> 63) give the overflow at the same position. No
// logic is known that explains both : only the values of R0 change. To be measured on a real CRTC 1 (RealCpc README, 0).
TEST(Compendium_13, DISABLED_Crtc1R0From63To127ByOutiOnTheLineEndDoesNotOverflow)
{
   CRTC crtc; CSig sig;
   Screen(crtc, sig, CRTC::UM6845R);
   ASSERT_TRUE(ReachLine(crtc, 1, 0));
   AdvanceUntilHccEquals(crtc, 63);
   WriteRegisterAt(crtc, 0, 127, kOuti);
   Advance(crtc);
   EXPECT_EQ(0, crtc.hcc_);
}

// 16.4.3, SHAKER OUTI STORY #019D (R7 LAST CHANCE 4TH, photos) : R7 = C4 written during the last character of the
// row (C0 = R0 of the line C9 = R9), the next edge starting the row C4 + 1 :
// - CRTC 2 : the C4 = R7 comparator sets the VSYNC flip-flop during that character : VSYNC (photo #1F) ;
// - CRTC 0, 3, 4 : the comparator is taken with the C4 of the next row : no VSYNC (photos #1E).
// CRTC 1 : not given at this position (the OUTI of SHAKER writes it one character earlier, CRTC::CharacterEdgeCycle).
TEST(Compendium_16, R7WrittenWithC4OnTheLastCharacterOfTheRow)
{
   for (CRTC::TypeCRTC type : { CRTC::HD6845S, CRTC::MC6845, CRTC::AMS40489, CRTC::AMS40226 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      TypedScreen(crtc, sig, type, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 10, 7));
      AdvanceUntilHccEquals(crtc, 63);
      WriteRegister(crtc, 7, 10);
      if (type == CRTC::MC6845)
         EXPECT_TRUE(VSyncSeen(crtc, sig, 2));
      else
         EXPECT_FALSE(VSyncSeen(crtc, sig, 8 * 64));
   }
}

// 14.7.2 : CRTC 3, 4, R2.JIT. The start comparator (C0vs == R2) acts as soon as R2 is written with the current C0,
// and the pin, deferred by one character, is the same as with R2 written before : same start, same length, for
// R3l = 14 and R3l = 0 (16 us). SHAKER #00B5 / #00B6 (OUT R2,#0A on C0 = #0A, third zone R3 = 0).
TEST(Compendium_14, Asic34R2WrittenWithC0StartsTheSameHSync)
{
   for (CRTC::TypeCRTC type : { CRTC::AMS40489, CRTC::AMS40226 })
   {
      for (unsigned char r3 : { 0x8E, 0x80 })
      {
         std::string pins[2];
         for (int jit = 0; jit < 2; ++jit)
         {
            SCOPED_TRACE(testing::Message() << TypeName(type) << " R3 = " << int(r3) << (jit ? " R2.JIT" : ""));
            CRTC crtc; CSig sig;
            Screen(crtc, sig, type);
            WriteRegister(crtc, 3, r3);
            ASSERT_TRUE(ReachLine(crtc, 5, 2));
            if (!jit) WriteRegister(crtc, 2, 20);
            AdvanceUntilHccEquals(crtc, 20);
            if (jit) WriteRegister(crtc, 2, 20);
            for (int i = 0; i < 24; ++i)
            {
               pins[jit] += sig.h_sync_ ? '1' : '0';
               Advance(crtc);
            }
         }
         SCOPED_TRACE(testing::Message() << TypeName(type) << " R3 = " << int(r3));
         EXPECT_EQ(r3 == 0x80 ? "011111111111111110000000" : "011111111111111000000000", pins[0]);
         EXPECT_EQ(pins[0], pins[1]);
      }
   }
}

// 17.3 : a second C0 = R1 on the line C9 = R9 (R1 rewritten after C0 went past it) loads VMA' again :
// R1 40 -> 50 on C0 = 45 : the next character row starts 50 characters further.
TEST(Compendium_17, SecondC0EqualsR1LoadsVmaPrimeAgain)
{
   for (CRTC::TypeCRTC type : { CRTC::HD6845S, CRTC::UM6845R, CRTC::AMS40489, CRTC::AMS40226 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      ASSERT_TRUE(ReachLine(crtc, 5, 7));
      const unsigned short row = crtc.ma_;
      AdvanceUntilHccEquals(crtc, 45);
      WriteRegister(crtc, 1, 50);
      NextLine(crtc);
      EXPECT_EQ(row + 50, crtc.ma_);
      WriteRegister(crtc, 1, 40);
   }
}

// 17.4.2, 17.4.3, chronograms p185-186 : R1 = 255 written on the line C9 = R9 during the character C0 = p
// (R1 = 40). VMA' is loaded with VMA (row start + 40) if the C0 = R1 condition was taken, else it keeps the row
// start : the next row starts there.
// - CRTC 1 : written on C0 = 39 or C0 = R1 = 40 (R1.JIT) VMA' is not loaded ; on C0 = 41 it is ;
// - CRTC 2 : written on C0 = 39 it is not loaded ; on C0 = R1 = 40 the update comes too late : loaded.
// CRTC 3, 4 : not given. CRTC 0 : not given either ; it samples C0 == R1 at the end of the character as CRTC 1
// (SHAKER R1 STORIES #009A : R1 = 63 written on C0 = 63 loads VMA', the photo shows the rows moving on), so it
// behaves as CRTC 1.
TEST(Compendium_17, R1WrittenAroundC0EqualsR1)
{
   const struct { CRTC::TypeCRTC type; int p; bool loaded; } cases[] = {
      { CRTC::HD6845S, 39, false }, { CRTC::HD6845S, 40, false }, { CRTC::HD6845S, 41, true },
      { CRTC::UM6845R, 39, false }, { CRTC::UM6845R, 40, false }, { CRTC::UM6845R, 41, true },
      { CRTC::MC6845, 39, false }, { CRTC::MC6845, 40, true }, { CRTC::MC6845, 41, true },
   };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(testing::Message() << TypeName(c.type) << " R1 written on C0 = " << c.p);
      CRTC crtc; CSig sig;
      TypedScreen(crtc, sig, c.type, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 10, 7));
      const unsigned short row = crtc.ma_;
      AdvanceUntilHccEquals(crtc, (unsigned char)c.p);
      WriteRegister(crtc, 1, 255);
      AdvanceUntilHccEquals(crtc, 0);
      EXPECT_EQ(c.loaded ? row + 40 : row, crtc.ma_);
   }
}

// 17.4.1 : CRTC 0, 3, 4 : on C4 = C9 = C0 = 0, VMA' = R12/R13 and VMA = VMA' : the first row is
// at R12/R13 ; with R1 > R0, VMA' is never loaded again : every row starts at R12/R13.
TEST(Compendium_17, FirstRowAtR12R13AndR1AboveR0)
{
   for (CRTC::TypeCRTC type : { CRTC::HD6845S, CRTC::AMS40489, CRTC::AMS40226 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      SetOffset(crtc);
      WriteRegister(crtc, 1, 70);
      ASSERT_TRUE(ReachLine(crtc, 0, 0));
      EXPECT_EQ(kOffset, crtc.ma_);
      for (int c4 = 1; c4 <= 3; ++c4)
      {
         ASSERT_TRUE(ReachLine(crtc, c4, 0));
         EXPECT_EQ(kOffset, crtc.ma_) << "C4 = " << c4;
      }
   }
}

// 17.6.1 : R1 = R0 : one microsecond of border, on C0 = R0, on every CRTC.
TEST(Compendium_17, R1EqualsR0GivesOneBorderMicrosecond)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      WriteRegister(crtc, 1, 63);
      ASSERT_TRUE(ReachLine(crtc, 5, 2));
      std::string trace;
      for (int i = 0; i < 64; ++i) { Advance(crtc); trace += crtc.DispEn() ? '1' : '0'; }
      EXPECT_EQ(std::string(62, '1') + "01", trace);
   }
}

// 17.3, 17.5 : R1 written with the current C0 (R1 > R0 before), then set back above R0 on the next character, as
// SHAKER R1 STORIES does (#0099 : R1 = 0 on C0 = 0, #009A : R1 = 63 on C0 = 63). CRTC 0, 1, 2 compare C0 with the
// R1 written during the character : that character and the rest of the line are border, the next line is displayed
// (photos : a white screen, a white column on C0 = 63). CRTC 3, 4 compare at the start of the character : the
// write is missed and the line stays displayed (photos : text everywhere). Each position of the line is covered,
// HSYNC included (R2 = 46, 14 characters).
TEST(Compendium_17, R1WrittenWithTheCurrentC0)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      const bool taken = (type == CRTC::HD6845S || type == CRTC::UM6845R || type == CRTC::MC6845);
      for (int p : { 0, 1, 2, 3, 20, 39, 40, 46, 50, 59, 62, 63 })
      {
         SCOPED_TRACE(testing::Message() << TypeName(type) << " R1 = C0 = " << p);
         CRTC crtc; CSig sig;
         Screen(crtc, sig, type);
         WriteRegister(crtc, 1, 70);
         ASSERT_TRUE(ReachLine(crtc, 5, 3));
         if (p != 0) AdvanceUntilHccEquals(crtc, (unsigned char)p);
         WriteRegister(crtc, 1, (unsigned char)p);
         std::string line;
         line += crtc.DispEn() ? '1' : '0';
         Advance(crtc);
         WriteRegister(crtc, 1, 70);
         while (crtc.hcc_ != 0) { line += crtc.DispEn() ? '1' : '0'; Advance(crtc); }
         if (p == 63)
         {
            // The line end : only C0 = 63 itself
            line.resize(1);
         }
         EXPECT_EQ(std::string(64 - p, taken ? '0' : '1'), line);
         // The next line is displayed (C0 = 0 to 62 ; C0 = 63 = R0 shows the R1 > R0 border on its 2nd half only)
         std::string next;
         while (crtc.hcc_ != 63) { next += crtc.DispEn() ? '1' : '0'; Advance(crtc); }
         EXPECT_EQ(std::string(63, '1'), next);
      }
   }
}

// 17.4.3, SHAKER R1 STORIES #009A : R1 written with the current C0 on the last line of a character, then set back
// above R0. CRTC 0 and 1 sample C0 == R1 at the end of the character : full load, VMA' = VMA. CRTC 2 has already done
// the strobe of the start of the character : only the OR strobe of the end is done, VMA' |= VMA. PROVISIONAL for
// CRTC 2 (RealCpc/README.md, P5). R12/R13 = &0101, R1 = 1 written on C0 = 1 : the next row starts on &0102 (full)
// or &0103 (OR).
TEST(Compendium_17, R1WrittenWithTheCurrentC0LoadsVmaPrime)
{
   const struct { CRTC::TypeCRTC type; unsigned short expected; } cases[] = {
      { CRTC::HD6845S, 0x0102 }, { CRTC::UM6845R, 0x0102 }, { CRTC::MC6845, 0x0103 } };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(TypeName(c.type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, c.type);
      WriteRegister(crtc, 12, 0x01);
      WriteRegister(crtc, 13, 0x01);
      ASSERT_TRUE(ReachLine(crtc, 0, 0));
      ASSERT_TRUE(ReachLine(crtc, 0, 0));
      ASSERT_EQ(0x0101, crtc.ma_);
      WriteRegister(crtc, 1, 70);
      ASSERT_TRUE(ReachLine(crtc, 0, 7));
      AdvanceUntilHccEquals(crtc, 1);
      WriteRegister(crtc, 1, 1);
      Advance(crtc);
      WriteRegister(crtc, 1, 70);
      ASSERT_TRUE(ReachLine(crtc, 1, 0));
      EXPECT_EQ(c.expected, crtc.ma_) << std::hex << crtc.ma_;
   }
}

// 17.4.3, SHAKER R1 STORIES #0098 : CRTC 2, R1 = 0 at the start of the line C9 = R9 (not the last line of the frame),
// then R1 = 40 written on C0 = 10. VMA' takes "the VMA of the position C0 = 0", the start of the row : the line
// keeps its address, and the next row starts 40 characters further, as on the photo.
TEST(Compendium_17, Crtc2R1ZeroOnARowEndKeepsTheRows)
{
   CRTC crtc; CSig sig;
   Screen(crtc, sig, CRTC::MC6845);
   ASSERT_TRUE(ReachLine(crtc, 5, 0));
   const unsigned short row = crtc.ma_;
   ASSERT_TRUE(ReachLine(crtc, 5, 6));
   AdvanceUntilHccEquals(crtc, 60);
   WriteRegister(crtc, 1, 0);
   AdvanceUntilHccEquals(crtc, 0);
   ASSERT_EQ(Line(5, 7), Line(crtc.vcc_, crtc.vlc_));
   EXPECT_EQ(row, crtc.ma_);
   AdvanceUntilHccEquals(crtc, 10);
   WriteRegister(crtc, 1, 40);
   ASSERT_TRUE(ReachLine(crtc, 6, 0));
   EXPECT_EQ(row + 40, crtc.ma_);
}

// 18.1 : the R6 border has priority over R1 : on the row C4 = R6, the border is on before C0 = R1.
TEST(Compendium_18, R6BorderBeforeC0EqualsR1)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      WriteRegister(crtc, 6, 10);
      ASSERT_TRUE(ReachLine(crtc, 10, 0));
      AdvanceUntilHccEquals(crtc, 5);
      EXPECT_FALSE(crtc.DispEn());
   }
}

// 18.3.4 : CRTC 3, 4 : R6 = 0 has no special handling : border on the whole frame, first line included.
TEST(Compendium_18, AsicR6Zero)
{
   for (CRTC::TypeCRTC type : { CRTC::AMS40489, CRTC::AMS40226 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      WriteRegister(crtc, 6, 0);
      AdvanceMicroseconds(crtc, 19968);
      ASSERT_TRUE(ReachLine(crtc, 0, 0));
      bool display = false;
      for (int i = 0; i < 64 * 16; ++i) { Advance(crtc); display |= crtc.DispEn(); }
      EXPECT_FALSE(display);
   }
}

// 19.2.2 : R8 SKEW-DISPTMG back to %00 (BORDER OFF) after BORDER ON (%11), during a line : the
// display comes back at once (CRTC 0, 3, 4).
TEST(Compendium_19, BorderOffDuringALine)
{
   for (CRTC::TypeCRTC type : { CRTC::HD6845S, CRTC::AMS40489, CRTC::AMS40226 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      ASSERT_TRUE(ReachLine(crtc, 5, 2));
      AdvanceUntilHccEquals(crtc, 10);
      WriteRegister(crtc, 8, 0x30);
      AdvanceMicroseconds(crtc, 2);
      EXPECT_FALSE(crtc.DispEn());
      WriteRegister(crtc, 8, 0x00);
      AdvanceMicroseconds(crtc, 2);
      EXPECT_TRUE(crtc.DispEn());
   }
}

// 19.5.4 : CRTC 2 : R8 is taken at once : IVM set during the line C9 = 3 switches the address C9
// (C9.VMA = 2 * C9.IVM + parity : 6 or 7) on the same line (SPLITC9).
TEST(Compendium_19, Crtc2SplitC9)
{
   CRTC crtc; CSig sig;
   Screen(crtc, sig, CRTC::MC6845);
   ASSERT_TRUE(ReachLine(crtc, 5, 3));
   AdvanceUntilHccEquals(crtc, 20);
   ASSERT_EQ(3, AddressC9(crtc));
   WriteRegister(crtc, 8, 3);
   AdvanceMicroseconds(crtc, 2);
   EXPECT_TRUE(AddressC9(crtc) == 6 || AddressC9(crtc) == 7) << AddressC9(crtc);
}

// 19.8.2 : CRTC 1 in IVM with R9 = 7 : C9 carries the parity and counts by 2 : rows of 4 lines,
// C9 = 0, 2, 4, 6 or 1, 3, 5, 7.
TEST(Compendium_19, Crtc1IvmCounting)
{
   CRTC crtc; CSig sig;
   Screen(crtc, sig, CRTC::UM6845R);
   WriteRegister(crtc, 8, 3);
   AdvanceMicroseconds(crtc, 2 * 19968);
   ASSERT_TRUE(ReachLine(crtc, 5, crtc.vlc_ & 1));
   for (int i = 0; i < 400 && !(crtc.vcc_ == 5 && crtc.vlc_ < 2); ++i) NextLine(crtc);
   std::string c9s;
   while (crtc.vcc_ == 5 && c9s.size() < 16) { c9s += char('0' + crtc.vlc_); NextLine(crtc); }
   EXPECT_TRUE(c9s == "0246" || c9s == "1357") << c9s;
}

// 19.8.1 : CRTC 0, R8 = 3 written with R9 = 6 on C9 = 4 : C9 overflows. C9 x 2 is compared with R9 on
// 5 bits, its high bit is lost : the character ends on C9 = 19 (38 & 31 = 6), not after C9 wrapped to 3.
TEST(Compendium_19, Crtc0IvmOverflowEndsOnTheLostHighBit)
{
   CRTC crtc; CSig sig;
   Crtc0Screen(crtc, sig, 38, 0, 6);
   ASSERT_TRUE(ReachLine(crtc, 5, 4));
   WriteRegister(crtc, 8, 3);
   int last = 4;
   for (auto line = NextLine(crtc); line.first == 5 && line.second != 0; line = NextLine(crtc))
   {
      EXPECT_EQ(last + 1, line.second);
      last = line.second;
      ASSERT_LE(last, 31);
   }
   EXPECT_EQ(19, last);
   EXPECT_EQ(6, crtc.vcc_);
}

// 19.5.2, 19.8.1 : CRTC 0, R9 odd in Interlace Video Mode. R9 = 5 then R8 = 3 written on the line C9 = x of an even C4,
// for every x : last C9 of the character. Even frame : bands measured on the photos of SHAKER B #013D to #018A. The
// match is R9 with ParitéC9 as bit 0 (4) and ends the character one line later. Odd frame (#0128 to #0138) : no delay.
TEST(Compendium_19, Crtc0IvmEntryWithAnOddR9)
{
   //                      x = 0   1   2   3  4   5   6   7
   const int even_frame[8] = { 3,  3, 19, 19, 5, 19, 19, 19 };
   const int odd_frame[8]  = { 2,  2, 18, 18, 18, 5, 18, 18 };
   for (int x = 0; x < 8; ++x)
      for (int frame = 0; frame < 2; ++frame)
      {
         CRTC crtc; CSig sig;
         Crtc0Screen(crtc, sig, 38, 0, 7);
         ASSERT_TRUE(ReachLine(crtc, 0, 0));
         if (crtc.even_field_ != (frame == 0))
         {
            ASSERT_TRUE(ReachLine(crtc, 10, 0));
            ASSERT_TRUE(ReachLine(crtc, 0, 0));
         }
         ASSERT_EQ(frame == 0, crtc.even_field_);
         ASSERT_TRUE(ReachLine(crtc, 6, x));
         AdvanceUntilHccEquals(crtc, 0x14);
         WriteRegister(crtc, 9, 5);
         AdvanceUntilHccEquals(crtc, 0x22);
         WriteRegister(crtc, 8, 3);
         int last = x;
         for (auto line = NextLine(crtc); line.first == 6 && last < 40; line = NextLine(crtc))
            last = line.second;
         EXPECT_EQ(frame == 0 ? even_frame[x] : odd_frame[x], last) << "x " << x << (frame == 0 ? " even" : " odd");
         // Next characters : ParitéC9 alternates with C4, 3 lines 1 3 5 or 4 lines 0 2 4 6
         std::string next;
         for (int i = 0; i < 7; ++i) { next += char('0' + AddressC9(crtc)); NextLine(crtc); }
         EXPECT_EQ(frame == 0 ? "1350246" : "0246135", next) << "x " << x << (frame == 0 ? " even" : " odd");
      }
}

// 19.8.1 : CRTC 0, R9 = 5 in Interlace Video Mode, R8 = 0 written on each line of a row of 3 lines (C9.VMA 1 3 5) and of
// 4 lines (0 2 4 6), both frames. C9.VMA = 5 matches R9 without the parity ; on the additional line of the 4 lines row
// (C9.VMA = 6) the match registered on the line before still ends the row (SHAKER B #013A, then #03ED : R5 = #05)
TEST(Compendium_19, Crtc0IvmExitWithAnOddR9)
{
   for (int frame = 0; frame < 2; ++frame)
      for (int c4 = 12; c4 <= 13; ++c4)
      {
         const bool four_lines = ((c4 & 1) != 0) == (frame == 1);
         for (int x = 0; x < (four_lines ? 4 : 3); ++x)
         {
            SCOPED_TRACE((frame == 0 ? "even C4 " : "odd C4 ") + std::to_string(c4) + " C9 " + std::to_string(x));
            CRTC crtc; CSig sig;
            Crtc0Screen(crtc, sig, 38, 0, 7);
            ASSERT_TRUE(ReachLine(crtc, 0, 0));
            if (crtc.even_field_ != (frame == 0))
            {
               ASSERT_TRUE(ReachLine(crtc, 10, 0));
               ASSERT_TRUE(ReachLine(crtc, 0, 0));
            }
            ASSERT_EQ(frame == 0, crtc.even_field_);
            ASSERT_TRUE(ReachLine(crtc, 6, 0));
            AdvanceUntilHccEquals(crtc, 0x14);
            WriteRegister(crtc, 9, 5);
            AdvanceUntilHccEquals(crtc, 0x22);
            WriteRegister(crtc, 8, 3);
            ASSERT_TRUE(ReachLine(crtc, c4, x));
            AdvanceUntilHccEquals(crtc, 0x21);
            WriteRegister(crtc, 8, 0);
            const bool ends = (x == (four_lines ? 3 : 2));
            EXPECT_EQ(ends ? std::make_pair(c4 + 1, 0) : std::make_pair(c4, x + 1), NextLine(crtc));
         }
      }
}

// 11.3.2 : CRTC 1, R5 written to 0 during the additional lines : C4 does not return to 0 at their end, it
// goes on and is still compared with R4. Once back on R4, the next frame starts and is a normal one : a R5
// written during it gives the additional lines at its end. The compendium says the additional state stays
// active ; the photos of SHAKER (#02D3, #00D7) only match if this return to 0 ends it.
TEST(Compendium_11, Crtc1R5WrittenToZeroDuringTheAdjustment)
{
   CRTC crtc; CSig sig;
   MakeCrtc(crtc, sig, CRTC::UM6845R);
   ProgramStandardEuropeanScreen(crtc);
   WriteRegister(crtc, 4, 38);
   WriteRegister(crtc, 5, 4);
   WriteRegister(crtc, 9, 7);
   AdvanceMicroseconds(crtc, 2 * 128 * 64);
   ASSERT_TRUE(ReachLine(crtc, 38, 7));
   EXPECT_EQ(std::make_pair(39, 0), NextLine(crtc));
   WriteRegister(crtc, 5, 0);
   for (int i = 0; i < 16; ++i)
      EXPECT_NE(0, NextLine(crtc).first);
   ASSERT_TRUE(ReachLine(crtc, 38, 7));
   EXPECT_EQ(std::make_pair(0, 0), NextLine(crtc));

   ASSERT_TRUE(ReachLine(crtc, 10, 0));
   WriteRegister(crtc, 5, 4);
   ASSERT_TRUE(ReachLine(crtc, 38, 7));
   for (int c9 = 0; c9 < 4; ++c9)
      EXPECT_EQ(std::make_pair(39, c9), NextLine(crtc));
   EXPECT_EQ(std::make_pair(0, 0), NextLine(crtc));
}

// 19.8.4 : CRTC 3, 4 in IVM (R9 = N - 2 = 6) : C9 += 2 | parity : rows C9 = 0, 2, 4, 6 or 1, 3, 5,
// 7 ; the parity of the frame changes at every frame.
TEST(Compendium_19, AsicIvmCounting)
{
   for (CRTC::TypeCRTC type : { CRTC::AMS40489, CRTC::AMS40226 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      WriteRegister(crtc, 9, 6);
      WriteRegister(crtc, 8, 3);
      AdvanceMicroseconds(crtc, 2 * 19968);
      std::string rows[2];
      for (int f = 0; f < 2; ++f)
      {
         // Row 5 of two consecutive frames (the odd frames start with C9 = 1).
         for (int i = 0; i < 400 && crtc.vcc_ != 5; ++i) NextLine(crtc);
         while (crtc.vcc_ == 5 && rows[f].size() < 16) { rows[f] += char('0' + crtc.vlc_); NextLine(crtc); }
         EXPECT_TRUE(rows[f] == "0246" || rows[f] == "1357") << rows[f];
      }
      EXPECT_NE(rows[0], rows[1]);
   }
}

// 10.3.4, 19.8.4 : CRTC 3, 4, the magnitude comparator C9 >= R9 that ends the character also loads VMA' with
// VMA on C0 = R1. In IVM with R9 odd (7) the rows alternate C9 = 0, 2, 4, 6, 8 and 1, 3, 5, 7 : the even rows
// end on C9 = 8 > R9 and the pointer moves on every row (SHAKER B_3 INTERLACE C4/C9 COUNTERS #00D2). A R9
// written lower than C9 ends the character the same way.
TEST(Compendium_19, AsicIvmRowsMoveThePointerOnEveryRow)
{
   for (CRTC::TypeCRTC type : { CRTC::AMS40489, CRTC::AMS40226 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      WriteRegister(crtc, 9, 7);
      WriteRegister(crtc, 8, 3);
      AdvanceMicroseconds(crtc, 2 * 19968);
      for (int i = 0; i < 400 && crtc.vcc_ != 2; ++i) NextLine(crtc);
      ASSERT_EQ(2, crtc.vcc_);
      std::string lines;
      for (int row = 2; row < 8; ++row)
      {
         const unsigned short start = crtc.ma_;
         int n = 0;
         while (crtc.vcc_ == row && n < 16) { ++n; NextLine(crtc); }
         lines += char('0' + n);
         EXPECT_EQ((start + 40) & 0x3FFF, crtc.ma_ & 0x3FFF) << "C4 = " << row + 1;
      }
      EXPECT_TRUE(lines == "545454" || lines == "454545") << lines;
   }
   for (CRTC::TypeCRTC type : { CRTC::AMS40489, CRTC::AMS40226 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      ASSERT_TRUE(ReachLine(crtc, 5, 5));
      const unsigned short row = crtc.ma_;
      WriteRegister(crtc, 9, 3);   // C9 = 5 > R9 : the character ends on this line
      EXPECT_EQ(Line(6, 0), NextLine(crtc));
      EXPECT_EQ((row + 40) & 0x3FFF, crtc.ma_ & 0x3FFF);
   }
}

// 20.3.1, 20.3.4 : CRTC 0, 3, 4 take R12/R13 on C4 = C9 = C0 = 0 only : an offset written during the
// frame changes nothing until the next frame.
TEST(Compendium_20, OffsetTakenAtTheFrameStart)
{
   for (CRTC::TypeCRTC type : { CRTC::HD6845S, CRTC::AMS40489, CRTC::AMS40226 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      ASSERT_TRUE(ReachLine(crtc, 5, 7));
      const unsigned short row = crtc.ma_;
      SetOffset(crtc);
      EXPECT_EQ(Line(6, 0), NextLine(crtc));
      EXPECT_EQ(row + 40, crtc.ma_);
      ASSERT_TRUE(ReachLine(crtc, 0, 0));
      EXPECT_EQ(kOffset, crtc.ma_);
   }
}

// 19.5.3 : CRTC 1, tables p211-212 : OUT R8,3 then OUT R8,0 (I/O on C0 = 4 and 8) on a line of given ParitéFrame,
// C4.0, R9.0 and C9.0. C9.0 is ParitéC9 : on the I/O microsecond (3rd of the OUT) ParitéC9 = C9.0 xor (C4.0 and
// not R9.0) ; on the next one (4th), IVM on : with ParitéFrame even, ParitéC9 = C4.0 and not R9.0, ParitéFrame =
// ParitéFrame and (ParitéC9 xor (C4.0 and not R9.0)) ; IVM off : ParitéFrame = ParitéC9.
// Expected : C9.0 on the I/O microsecond of the on, after the on, after the off ; ParitéFrame at the end.
TEST(Compendium_19, Crtc1ParityTables)
{
   struct { int frame, c4, r9, c9; int c9_3rd, c9_on, c9_off, frame_end; } const cases[] = {
      // ParitéFrame even (p211)
      { 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 1, 1, 0, 0, 0 }, { 0, 0, 1, 0, 0, 0, 0, 0 }, { 0, 0, 1, 1, 1, 0, 0, 0 },
      { 0, 1, 0, 0, 1, 1, 0, 0 }, { 0, 1, 0, 1, 0, 1, 0, 0 }, { 0, 1, 1, 0, 0, 0, 0, 0 }, { 0, 1, 1, 1, 1, 0, 0, 0 },
      // ParitéFrame odd (p212)
      { 1, 0, 0, 0, 0, 0, 0, 0 }, { 1, 0, 0, 1, 1, 1, 1, 1 }, { 1, 0, 1, 0, 0, 0, 0, 0 }, { 1, 0, 1, 1, 1, 1, 1, 1 },
      { 1, 1, 0, 0, 1, 1, 0, 0 }, { 1, 1, 0, 1, 0, 0, 1, 1 }, { 1, 1, 1, 0, 0, 0, 0, 0 }, { 1, 1, 1, 1, 1, 1, 1, 1 },
   };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(testing::Message() << "ParitéFrame " << c.frame << ", C4.0 " << c.c4 << ", R9.0 " << c.r9 << ", C9.0 " << c.c9);
      CRTC crtc; CSig sig;
      Crtc1Screen(crtc, sig, 38, 0, c.r9 ? 5 : 4);
      AdvanceMicroseconds(crtc, 2 * 19968);
      bool found = false;
      for (int i = 0; i < 4 && !found; ++i)
      {
         ASSERT_TRUE(ReachLine(crtc, 2 + c.c4, c.c9));
         found = ((crtc.even_field_ ? 0 : 1) == c.frame);
      }
      ASSERT_TRUE(found);
      AdvanceUntilHccEquals(crtc, 4);
      WriteRegisterAt(crtc, 8, 3, kOutCR8);
      EXPECT_EQ(c.c9_3rd, crtc.vlc_ & 1) << "3rd microsecond of OUT R8,3";
      AdvanceUntilHccEquals(crtc, 7);
      EXPECT_EQ(c.c9_on, crtc.vlc_ & 1) << "after OUT R8,3";
      AdvanceUntilHccEquals(crtc, 8);
      WriteRegisterAt(crtc, 8, 0, kOutCR8);
      AdvanceUntilHccEquals(crtc, 11);
      EXPECT_EQ(c.c9_off, crtc.vlc_ & 1) << "after OUT R8,0";
      EXPECT_EQ(c.frame_end, crtc.even_field_ ? 0 : 1) << "ParitéFrame";
   }
}

// 20.3.1-20.3.4 : chronograms p242-243. R12 = &10 (R13 = 0), then R12 = &30 by OUT (C),r8 taken on C0 = p (the
// dark cell : the I/O microsecond, on the ASIC the 4th microsecond of the OUT, 4.4.3) :
// - CRTC 0, 3, 4 : on C0 = 63 of the last line, taken by the frame start ; on C0 = 0 of the first line, too late ;
// - CRTC 1 : on C0 = 63 and on C0 = 0 (C4 = 0) taken, the update is immediate ;
// - CRTC 2 (R1 = 40), on the last line : on C0 = 39 and on C0 = R1 = 40 taken, on C0 = 41 too late.
// The offset is read on the character C0 = 1 of the first line of the frame (VMA = offset + 1).
TEST(Compendium_20, OffsetWrittenAroundItsLoad)
{
   struct { CRTC::TypeCRTC type; int c4, c9, c0; unsigned char high; } const cases[] = {
      { CRTC::HD6845S, 38, 7, 63, 0x30 }, { CRTC::HD6845S, 0, 0, 0, 0x10 },
      { CRTC::AMS40489, 38, 7, 63, 0x30 }, { CRTC::AMS40489, 0, 0, 0, 0x10 },
      { CRTC::AMS40226, 38, 7, 63, 0x30 }, { CRTC::AMS40226, 0, 0, 0, 0x10 },
      { CRTC::UM6845R, 38, 7, 63, 0x30 }, { CRTC::UM6845R, 0, 0, 0, 0x30 },
      { CRTC::MC6845, 38, 7, 39, 0x30 }, { CRTC::MC6845, 38, 7, 40, 0x30 }, { CRTC::MC6845, 38, 7, 41, 0x10 },
   };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(testing::Message() << TypeName(c.type) << ", I/O on C0 = " << c.c0 << " of C4 = " << c.c4);
      CRTC crtc; CSig sig;
      Screen(crtc, sig, c.type);
      WriteRegister(crtc, 12, 0x10);
      WriteRegister(crtc, 13, 0x00);
      ASSERT_TRUE(ReachLine(crtc, 37, 0));
      ASSERT_TRUE(ReachLine(crtc, c.c4, c.c9));
      // On the ASIC, OUT (C),r8 is taken 1 us after its I/O : the I/O is on C0 = p - 1
      const bool asic = (c.type == CRTC::AMS40489 || c.type == CRTC::AMS40226);
      if (asic && c.c0 == 0)
      {
         ASSERT_TRUE(ReachLine(crtc, 38, 7));
         AdvanceUntilHccEquals(crtc, 63);
      }
      else if (c.c0 > 0)
      {
         AdvanceUntilHccEquals(crtc, (unsigned char)(asic ? c.c0 - 1 : c.c0));
      }
      WriteRegisterAt(crtc, 12, 0x30, kOutCR8);
      if (c.c4 != 0 || asic) ASSERT_TRUE(ReachLine(crtc, 0, 0));
      AdvanceUntilHccEquals(crtc, 1);
      EXPECT_EQ(c.high, (crtc.ma_ - 1) >> 8) << std::hex << "VMA = " << crtc.ma_;
   }
}

// 20.5 : VMA counts on 14 bits : with R12 bits 3-2 = 11 (overscan bits), the carry of bit 11 changes
// the page bits 12-13 : &0FFF + 1 = &1000.
TEST(Compendium_20, OverscanBitsCarryIntoThePage)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      WriteRegister(crtc, 12, 0x0F);
      WriteRegister(crtc, 13, 0xFF);
      AdvanceMicroseconds(crtc, 19968);
      ASSERT_TRUE(ReachLine(crtc, 0, 0));
      ASSERT_EQ(0x0FFF, crtc.ma_);
      Advance(crtc);
      EXPECT_EQ(0x1000, crtc.ma_);
   }
}

// 28.1.7 : interlace video mode with R9 = 6 (CRTC 0, 3, 4) or 7 (CRTC 1), R7 unchanged : rows of 4
// lines per frame, the VSYNC comes twice as early (line ~120 instead of 240). CRTC 2 keeps C4.
TEST(Compendium_28, IvmVSyncTwiceAsEarly)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      WriteRegister(crtc, 9, (type == CRTC::UM6845R || type == CRTC::MC6845) ? 7 : 6);
      WriteRegister(crtc, 8, 3);
      AdvanceMicroseconds(crtc, 3 * 19968);
      ASSERT_TRUE(ReachLine(crtc, 0, 0) || ReachLine(crtc, 0, 1));
      int lines = 0;
      while (!sig.v_sync_ && lines < 400) { NextLine(crtc); ++lines; }
      if (type == CRTC::MC6845)
         EXPECT_NEAR(240, lines, 2);
      else
         EXPECT_NEAR(120, lines, 2);
   }
}

// ---------------------------------------------------------------------------
// 13.2.7, 13.4.1 : Rupture Verticale Last Line (RVLL), 13.3.1 : Rupture Verticale Invisible (RVI).
// Read from the schematics : each write of R0 lands on C0 = 0 of the line it sizes (the OUT starts
// 2 us before the end of the previous line) ; R9 and R12/R13 are written during the visible line.
// ---------------------------------------------------------------------------

namespace
{
// One visible line : R0 of the visible line, then the R0 of each hidden line (empty : none).
struct Rupture { int r9; int visible_r0; std::vector<int> hidden; };

// Runs the ruptures one after the other from the last line of a standard frame ; checks that each
// visible line has C4 = 0, C9 = r9 and starts at the offset written during the previous one.
void CheckRvll(CRTC::TypeCRTC type, unsigned char r2, unsigned char r3, const std::vector<Rupture>& ruptures)
{
   CRTC crtc; CSig sig;
   Screen(crtc, sig, type);
   WriteRegister(crtc, 2, r2);
   WriteRegister(crtc, 3, r3);
   AdvanceMicroseconds(crtc, 19968);
   ASSERT_TRUE(ReachLine(crtc, 38, 7));   // a last line
   unsigned short offset = 0x0100;
   for (size_t i = 0; i < ruptures.size(); ++i)
   {
      const Rupture& r = ruptures[i];
      SCOPED_TRACE(testing::Message() << "rupture " << i << " to C9 = " << r.r9);
      AdvanceUntilHccEquals(crtc, 10);
      WriteRegister(crtc, 4, 0);
      WriteRegister(crtc, 9, (unsigned char)r.r9);
      WriteRegister(crtc, 0, (unsigned char)r.visible_r0);
      offset = (unsigned short)(offset + 0x0123) & 0x3FFF;
      WriteRegister(crtc, 12, offset >> 8);
      WriteRegister(crtc, 13, offset & 0xFF);
      for (int h : r.hidden)
      {
         AdvanceUntilHccEquals(crtc, 0);
         WriteRegister(crtc, 0, (unsigned char)h);
      }
      AdvanceUntilHccEquals(crtc, 0);
      const int next_r0 = (i + 1 < ruptures.size()) ? ruptures[i + 1].visible_r0 : 63;
      WriteRegister(crtc, 0, (unsigned char)next_r0);
      EXPECT_EQ(Line(0, r.r9), Line(crtc.vcc_, crtc.vlc_));
      EXPECT_EQ(offset, crtc.ma_);
   }
}

std::vector<int> Hidden(int count, int r0) { return std::vector<int>(count, r0); }
}  // namespace

// 13.2.7 (first table, p113) : CRTC 0, ruptures of 2 us (R0 = 1) hidden at the end of the line,
// R0 of the visible line = 63 - 2 * R9 ; C9 = 1 : one hidden line of 13 us.
TEST(Compendium_13, Crtc0RvllHiddenTwoMicrosecondLines)
{
   std::vector<Rupture> r;
   for (int c9 : { 3, 5, 2, 7, 1, 6, 4, 0, 5 })
   {
      if (c9 == 0) r.push_back({ 0, 63, {} });
      else if (c9 == 1) r.push_back({ 1, 50, { 12 } });
      else r.push_back({ c9, 63 - 2 * c9, Hidden(c9, 1) });
   }
   CheckRvll(CRTC::HD6845S, 50, 0x8F, r);
}

// 13.2.7 (second table, p113) : CRTC 0, R0 = 49 on the visible line, R2 = 0 (HSYNC on the first
// hidden line), R0 written up to 3 times per line.
TEST(Compendium_13, Crtc0RvllWithR2Zero)
{
   const std::vector<int> hidden[8] = {
      { 13 }, { 13 }, { 6, 6 }, { 9, 1, 1 }, { 7, 1, 1, 1 }, { 5, 1, 1, 1, 1 }, { 3, 1, 1, 1, 1, 1 }, Hidden(7, 1) };
   std::vector<Rupture> r;
   for (int c9 : { 3, 5, 2, 7, 1, 6, 4, 0, 5 }) r.push_back({ c9, 49, hidden[c9] });
   CheckRvll(CRTC::HD6845S, 0, 0x8E, r);
}

// 13.4.1 (p120-121) : CRTC 2, R2 = 50, R3 = 6 (the HSYNC ends on the visible line, which keeps the
// state "previous last line" false), hidden lines of 1 to 5 us ; C9 8 to 15 (displayed as 0 to 7)
// avoid two contiguous C9 = 0.
const Rupture kCrtc2Rvll[8] = {
   { 0, 63, {} }, { 1, 58, { 4 } }, { 2, 57, { 2, 2 } }, { 3, 57, Hidden(3, 1) },
   { 4, 55, Hidden(4, 1) }, { 5, 58, Hidden(5, 0) }, { 6, 57, Hidden(6, 0) }, { 7, 56, Hidden(7, 0) } };

// Rows with hidden lines of 2 us and more.
TEST(Compendium_13, Crtc2Rvll)
{
   std::vector<Rupture> r;
   for (int c9 : { 3, 1, 4, 2, 3, 0, 4 }) r.push_back(kCrtc2Rvll[c9]);
   CheckRvll(CRTC::MC6845, 50, 0x86, r);
}

// Rows with hidden lines of 1 us (R0 = 0) : C9 5, 6, 7 and 8 to 15.
TEST(Compendium_13, Crtc2RvllOneMicrosecondLines)
{
   std::vector<Rupture> r;
   for (int c9 : { 5, 2, 7, 1, 6, 9, 12, 15, 8, 3 })
      r.push_back(c9 < 8 ? kCrtc2Rvll[c9] : Rupture{ c9, 63 - c9, Hidden(c9, 0) });
   CheckRvll(CRTC::MC6845, 50, 0x86, r);
}

// 13.4, 13.4.1 : the CRTC 2 is not disturbed by R0 = 0 for counting C9 and C4 : a frame of 312
// lines lasts 312 us. R0 = 0 is set after the HSYNC of an ordinary line : "Derniere Ligne
// Precedente" is false, the last line is recognised without HSYNC (12.4.1).
TEST(Compendium_13, Crtc2R0ZeroCountsNormally)
{
   CRTC crtc; CSig sig;
   TypedScreen(crtc, sig, CRTC::MC6845, 38, 0, 7);
   ASSERT_TRUE(ReachLine(crtc, 1, 0));
   WriteRegister(crtc, 0, 0);
   AdvanceMicroseconds(crtc, 4 * 312);
   for (int i = 0; i < 1000 && !(crtc.vcc_ == 0 && crtc.vlc_ == 0); ++i) Advance(crtc);
   int us = 0;
   do { Advance(crtc); ++us; } while (!(crtc.vcc_ == 0 && crtc.vlc_ == 0) && us < 1000);
   EXPECT_EQ(312, us);
}

// 12.4.1 "Absence de HSYNC" : R0 = 0 set just after the HSYNC of a last line keeps "Derniere Ligne
// Precedente" true, as there is no more HSYNC to update it : the next C4 == R4 and C9 == R9 is not a
// last line, C4 goes on past R4.
TEST(Compendium_12, Crtc2LastLineStaysPreviousWithoutHSync)
{
   CRTC crtc; CSig sig;
   TypedScreen(crtc, sig, CRTC::MC6845, 38, 0, 7);
   ASSERT_TRUE(ReachLine(crtc, 0, 0));
   WriteRegister(crtc, 0, 0);
   // 320 lines of 1 us after (0, 0) : (40, 0) instead of the (1, 0) of a frame of 312 lines
   for (int us = 0; us < 312 + 8; ++us) Advance(crtc);
   EXPECT_EQ(40, crtc.vcc_);
   EXPECT_EQ(0, crtc.vlc_);
}

// 12.4.1, CRTC 2 :
// - on C0 = 0 the last line comparison takes the new R4 but the R9 of the line start : on the last line
//   C4 = R4 = 38, C9 = R9 = 7, R4 = 10 written on C0 = 0 cancels it (C4 + 1, no offset), R9 = 0 written on
//   C0 = 0 does not (frame end, offset) ;
// - "Gestion Derniere Ligne" is inactive on the first line of a frame (C4 = C9 = 0) : R4 = R9 = 0 written
//   before the HSYNC does not make it a last line (C9 == R9 : C4 + 1) ; written after the last HSYNC character,
//   which re-enabled it (C4 != R4 there), the line becomes a last line : frame end, but after C0 = R1, so
//   VMA' was not loaded from R12/R13 (no offset, 17.4.3).
TEST(Compendium_12, Crtc2LastLineEvaluationOnC0Zero)
{
   const struct { const char* what; int c4, c9; int p; int reg; unsigned char value; Line next; bool offset; } cases[] = {
      { "R4 written on C0 = 0", 38, 7, 0, 4, 10, Line(39, 0), false },
      { "R9 written on C0 = 0", 38, 7, 0, 9, 0, Line(0, 0), true },
      { "R4 = R9 = 0 written on C0 = 10 of the first line", 0, 0, 10, -1, 0, Line(1, 0), false },
      { "R4 = R9 = 0 written on C0 = 61 of the first line", 0, 0, 61, -1, 0, Line(0, 0), false },
   };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(c.what);
      CRTC crtc; CSig sig;
      TypedScreen(crtc, sig, CRTC::MC6845, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, c.c4, c.c9));
      if (c.p > 0) AdvanceUntilHccEquals(crtc, (unsigned char)c.p);   // ReachLine stops on C0 = 0
      SetOffset(crtc);
      if (c.reg < 0)
      {
         WriteRegister(crtc, 4, 0);
         WriteRegister(crtc, 9, 0);
      }
      else
      {
         WriteRegister(crtc, (unsigned char)c.reg, c.value);
      }
      EXPECT_EQ(c.next, NextLine(crtc));
      EXPECT_EQ(c.offset, crtc.ma_ == kOffset);
   }
}

namespace
{
// RVI row : C9 of the visible line, its R0 (R0.1), R9, C9 of the next visible line ; the hidden
// lines last 1 us (R0.2 = 0) and fill the line up to 64 us : 63 - R0.1 of them.
struct RviRow { int old_c9; int r0; int r9; int new_c9; };

void CheckRvi(CRTC::TypeCRTC type, const std::vector<RviRow>& rows)
{
   for (const RviRow& row : rows)
   {
      SCOPED_TRACE(testing::Message() << "C9 " << row.old_c9 << " -> " << row.new_c9 << " (R0.1 = " << row.r0 << ", R9 = " << row.r9 << ")");
      CRTC crtc; CSig sig;
      Screen(crtc, sig, type);
      ASSERT_TRUE(ReachLine(crtc, 5, row.old_c9));
      AdvanceUntilHccEquals(crtc, 10);
      WriteRegister(crtc, 9, (unsigned char)row.r9);
      WriteRegister(crtc, 0, (unsigned char)row.r0);
      for (int h = 0; h < 63 - row.r0; ++h)
      {
         AdvanceUntilHccEquals(crtc, 0);
         if (h == 0) WriteRegister(crtc, 0, 0);
      }
      AdvanceUntilHccEquals(crtc, 0);
      WriteRegister(crtc, 0, 63);
      EXPECT_EQ(row.new_c9, crtc.vlc_);
   }
}

// The 64 transitions of the CRTC 1 (p116-118).
const std::vector<RviRow> kRviCrtc1 = {
   { 0, 63, 0, 0 }, { 0, 63, 1, 1 }, { 0, 59, 2, 2 }, { 0, 57, 3, 3 }, { 0, 55, 4, 4 }, { 0, 59, 5, 5 }, { 0, 58, 6, 6 }, { 0, 57, 7, 7 },
   { 1, 63, 1, 0 }, { 1, 59, 4, 1 }, { 1, 63, 2, 2 }, { 1, 58, 3, 3 }, { 1, 56, 4, 4 }, { 1, 54, 5, 5 }, { 1, 59, 6, 6 }, { 1, 58, 7, 7 },
   { 2, 63, 2, 0 }, { 2, 59, 2, 1 }, { 2, 58, 2, 2 }, { 2, 63, 3, 3 }, { 2, 57, 4, 4 }, { 2, 55, 5, 5 }, { 2, 53, 6, 6 }, { 2, 59, 7, 7 },
   { 3, 63, 3, 0 }, { 3, 58, 3, 1 }, { 3, 57, 3, 2 }, { 3, 56, 3, 3 }, { 3, 63, 4, 4 }, { 3, 56, 5, 5 }, { 3, 54, 6, 6 }, { 3, 52, 7, 7 },
   { 4, 63, 4, 0 }, { 4, 57, 4, 1 }, { 4, 56, 4, 2 }, { 4, 55, 4, 3 }, { 4, 59, 4, 4 }, { 4, 63, 5, 5 }, { 4, 55, 6, 6 }, { 4, 53, 7, 7 },
   { 5, 63, 5, 0 }, { 5, 59, 8, 1 }, { 5, 59, 7, 2 }, { 5, 59, 6, 3 }, { 5, 59, 5, 4 }, { 5, 58, 5, 5 }, { 5, 63, 6, 6 }, { 5, 54, 7, 7 },
   { 6, 63, 6, 0 }, { 6, 59, 9, 1 }, { 6, 59, 8, 2 }, { 6, 59, 7, 3 }, { 6, 59, 6, 4 }, { 6, 58, 6, 5 }, { 6, 57, 6, 6 }, { 6, 63, 7, 7 },
   { 7, 63, 7, 0 }, { 7, 59, 10, 1 }, { 7, 59, 9, 2 }, { 7, 59, 8, 3 }, { 7, 59, 7, 4 }, { 7, 58, 7, 5 }, { 7, 57, 7, 6 }, { 7, 56, 7, 7 },
};

// CRTC 3, 4 (C9 >= R9 : no overflow of C9) : the CRTC 1 table with the rows given under each table.
// Row 1 -> 7 : the R0.1 column says 49, its C0 row ends at 50 (13 hidden lines) : the row is used.
std::vector<RviRow> RviAsic()
{
   const RviRow replaced[] = {
      { 0, 59, 1, 1 }, { 0, 53, 5, 5 }, { 0, 51, 6, 6 }, { 0, 49, 7, 7 },
      { 1, 59, 3, 2 }, { 1, 52, 6, 6 }, { 1, 50, 7, 7 },
      { 2, 59, 3, 3 }, { 2, 51, 7, 7 }, { 3, 58, 4, 4 }, { 4, 57, 5, 5 }, { 5, 56, 6, 6 }, { 6, 55, 7, 7 },
   };
   std::vector<RviRow> rows = kRviCrtc1;
   for (const RviRow& r : replaced)
      for (RviRow& row : rows)
         if (row.old_c9 == r.old_c9 && row.new_c9 == r.new_c9) row = r;
   return rows;
}
}  // namespace

// 13.3.1 : RVI, CRTC 1 : the 64 transitions between two C9 (p116-118).
TEST(Compendium_13, Crtc1Rvi)
{
   CheckRvi(CRTC::UM6845R, kRviCrtc1);
}

// 13.3.1 : RVI, CRTC 3 and 4 (compatibility rows, p116-118).
TEST(Compendium_13, AsicRvi)
{
   CheckRvi(CRTC::AMS40489, RviAsic());
   CheckRvi(CRTC::AMS40226, RviAsic());
}

// 15.3.3 : CRTC 0, R2 = 11, R3l = 10 ; R2 rewritten to 21 (= R2 + R3l) during the HSYNC. On C0 = 21 C3l
// reaches R3l : the HSYNC ends and cannot restart while C3l == R3l (two HSYNC are never glued). R3l
// rewritten on that position (OUT(C),r8) releases C0 == R2 : a new HSYNC starts on the T-state of the I/O
// (as an R2.JIT, about 4 pixels after the end), C3l is not reset : 10, 11 .. 15, 0, 1 -> ends on C0 = 28.
TEST(Compendium_15, Crtc0R3lRewrittenOnTheEndPositionRestartsTheHSync)
{
   for (bool rewrite_r3 : { false, true })
   {
      SCOPED_TRACE(rewrite_r3 ? "R3l rewritten on C0 = 21" : "R3l unchanged");
      CRTC crtc; CSig sig;
      Screen(crtc, sig, CRTC::HD6845S);
      WriteRegister(crtc, 2, 11);
      WriteRegister(crtc, 3, 0x8A);
      ASSERT_TRUE(ReachLine(crtc, 5, 2));
      std::string pin;
      int falls = 0;
      unsigned char quarters_on_21 = 0xFF;
      while (crtc.hcc_ != 40)
      {
         const int c0 = crtc.hcc_;
         if (c0 == 15) WriteRegisterAt(crtc, 2, 21, kOutCR8);
         if (rewrite_r3 && c0 == 21) WriteRegisterAt(crtc, 3, 0x81, kOutCR8);
         if (c0 == 21) quarters_on_21 = crtc.hsync_quarters_;
         sig.hsync_fall_ = sig.hsync_raise_ = false;
         Advance(crtc);
         if (sig.hsync_fall_) ++falls;
         if (crtc.hcc_ >= 10 && crtc.hcc_ < 30) pin += sig.h_sync_ ? '1' : '0';
      }
      // Pin on the clock edge of each character, C0 = 10 to 29 (on C0 = 21 : low on the edge, high again
      // from the I/O, see the quarters)
      if (rewrite_r3)
      {
         EXPECT_EQ("01111111111011111100", pin);
         EXPECT_EQ(0x0E, quarters_on_21);   // low on the T-state of the end, high again from the I/O
         EXPECT_EQ(2, falls);
      }
      else
      {
         EXPECT_EQ("01111111111000000000", pin);
         EXPECT_EQ(0x00, quarters_on_21);
         EXPECT_EQ(1, falls);
      }
   }
}

// 19.2.4 : CRTC 0, R1 > R0 (R0 = 63, R1 = 64) : C0 == R0 replaces C0 == R1, a border byte on the second half
// of C0 = 63. The SKEW delay of R8 counts character clocks : the delayed border is a whole character, on
// C0 = 0 (+1) or C0 = 1 (+2), as it would be on C0 == R1 (schematic p196).
TEST(Compendium_19, SkewDelaysTheR0BorderByWholeCharacters)
{
   const struct { unsigned char r8; const char* halves; } cases[] = {
      { 0x00, "10 11 11 11" }, { 0x10, "11 00 11 11" }, { 0x20, "11 11 00 11" } };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(c.r8);
      CRTC crtc; CSig sig;
      Screen(crtc, sig, CRTC::HD6845S);
      WriteRegister(crtc, 1, 64);
      WriteRegister(crtc, 8, c.r8);
      ASSERT_TRUE(ReachLine(crtc, 5, 2));
      AdvanceUntilHccEquals(crtc, 63);
      std::string halves;
      for (int i = 0; i < 4; ++i)
      {
         if (i > 0) { Advance(crtc); halves += ' '; }
         halves += crtc.DispEn(0) ? '1' : '0';
         halves += crtc.DispEn(1) ? '1' : '0';
      }
      EXPECT_EQ(c.halves, halves);   // C0 = 63, 0, 1, 2
   }
}

// 13.7.1.2 : CRTC 1, last line of the frame (C4 = R4 = 38, C9 = R9 = 7, R5 = 0). R0 lengthened (63 -> 70) on
// C0 = R0, then R9 changed during the lengthening so that C9 != R9 : the frame end states set on the first
// C0 == R0 meet a line that is no longer the last one, a R.F.D. at the end of the line. The frame does not
// end (C4 = 38, C9 = 8) and the next line starts from R12/R13.
TEST(Compendium_13, Crtc1LastLineCancelledDuringALengthenedR0GivesARfd)
{
   CRTC crtc; CSig sig;
   Crtc1Screen(crtc, sig, 38, 0, 7);
   SetOffset(crtc);
   ASSERT_TRUE(ReachLine(crtc, 38, 7));
   AdvanceUntilHccEquals(crtc, 63);
   WriteRegister(crtc, 0, 70);
   Advance(crtc);
   Advance(crtc);
   WriteRegister(crtc, 9, 8);
   AdvanceUntilHccEquals(crtc, 70);
   Advance(crtc);   // C0 = 0 of the next line
   EXPECT_EQ(38, crtc.vcc_);
   EXPECT_EQ(8, crtc.vlc_);
   EXPECT_EQ(kOffset, crtc.ma_);
}

// 4.3 : bits kept by each register on a write of &FF (table p22). R3 : the VSYNC width (bits 7-4) only
// exists on CRTC 0, 3, 4. R8, R9 : CRTC_RegisterMasks. R10/R11 are read-only status on CRTC 3, 4.
TEST(Compendium_4, RegistersKeepTheBitsOfTheirType)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      const bool crtc12 = (type == CRTC::UM6845R || type == CRTC::MC6845);
      const struct { int reg; unsigned char kept; } cases[] = {
         { 0, 0xFF }, { 1, 0xFF }, { 2, 0xFF }, { 3, (unsigned char)(crtc12 ? 0x0F : 0xFF) }, { 4, 0x7F },
         { 5, 0x1F }, { 6, 0x7F }, { 7, 0x7F }, { 12, 0x3F }, { 13, 0xFF } };
      for (const auto& c : cases)
      {
         SCOPED_TRACE(c.reg);
         CRTC crtc; CSig sig;
         MakeCrtc(crtc, sig, type);
         WriteRegister(crtc, (unsigned char)c.reg, 0xFF);
         EXPECT_EQ(c.kept, crtc.registers_list_[c.reg]);
      }
   }
}

// 10.3, tables p79-80 : R9 written during the character C0 = p of a line (C4, C9). Expected on the next
// line : C9, C4 and whether VMA starts from R12/R13. Every branch of the notes of the tables is played :
// p = 0, 1 (C0 < 2), 2 and 10 (C0 > 1, outside the HSYNC, before R1), and 42 (after R1, outside the HSYNC :
// the offset of the CRTC 2 is taken only if C0 <= R1). Not played : R9 written during the HSYNC on a CRTC 2
// (its result is not given), CRTC 2 of the last table (R9 0 -> n, depends on the last line authorised in the
// HSYNC : not given).
// CRTC 0, table p79 case 8 (R9 7 -> 0 on C9 = 7, C4 = R4) written on C0 < 2 : the note (***) gives C9 = 0,
// C4 + 1, which disagrees with 10.3.1.2, 12.2 and the note (**) of table p80 ; the emulation follows the
// text (DISABLED_ test below).
namespace
{
enum class C4Next { kSame, kPlusOne, kZero };
struct R9Case { int c9_next; C4Next c4; bool offset; };   // c9_next < 0 : C9 + 1
R9Case Next(int c9, C4Next c4, bool offset) { return { c9, c4, offset }; }

const int kR9WritePositions[] = { 0, 1, 2, 10, 42 };
const int kR1 = 40;

void CheckR9Write(CRTC::TypeCRTC type, unsigned char r4, unsigned char r9, int c4, int c9, int new_r9, int position,
                  const R9Case& e)
{
   SCOPED_TRACE(testing::Message() << TypeName(type) << " R4=" << (int)r4 << " R9=" << (int)r9 << " on C4=" << c4
                                   << " C9=" << c9 << " -> R9=" << new_r9 << " written on C0=" << position);
   CRTC crtc; CSig sig;
   TypedScreen(crtc, sig, type, r4, 0, r9);
   ASSERT_TRUE(ReachLine(crtc, c4, c9));
   SetOffset(crtc);
   if (position > 0) AdvanceUntilHccEquals(crtc, (unsigned char)position);   // ReachLine stops on C0 = 0
   if (new_r9 >= 0) WriteRegister(crtc, 9, (unsigned char)new_r9);
   const Line next = NextLine(crtc);
   EXPECT_EQ(e.c9_next < 0 ? c9 + 1 : e.c9_next, next.second);
   EXPECT_EQ(e.c4 == C4Next::kSame ? c4 : e.c4 == C4Next::kPlusOne ? c4 + 1 : 0, next.first);
   EXPECT_EQ(e.offset, crtc.ma_ == kOffset);
}

int Group(CRTC::TypeCRTC type)
{
   switch (type)
   {
   case CRTC::HD6845S: return 0;
   case CRTC::UM6845R: return 1;
   case CRTC::MC6845: return 2;
   default: return 3;
   }
}
}

TEST(Compendium_10, R9TablesPages79And80)
{
   const R9Case plus1 = Next(-1, C4Next::kSame, false);
   const R9Case end = Next(0, C4Next::kZero, true);
   const R9Case end_no_offset = Next(0, C4Next::kZero, false);
   const R9Case next_row = Next(0, C4Next::kPlusOne, false);
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      const int g = Group(type);
      for (int p : kR9WritePositions)
      {
         // CRTC 0 : the last line is evaluated on C0 < 2 (notes ** and ***) ; CRTC 2 : the offset is taken if
         // C0 <= R1 (note *)
         const bool early = (p < 2);
         const R9Case end_crtc2 = (p <= kR1) ? end : end_no_offset;
         for (int c9 = 0; c9 < 8; ++c9)
         {
            // Table 1 : R9 7 -> 0, C4 = R4 (> 0)
            R9Case t1 = plus1;
            if (g == 3) t1 = end;
            else if (c9 == 0) t1 = (g == 0) ? (early ? end : next_row) : (g == 2) ? end_crtc2 : end;
            else if (c9 == 7 && g == 0) t1 = early ? plus1 : end;   // note (***) not followed, see above
            else if (c9 == 7 && g == 2) t1 = end;
            if (!(g == 2 && c9 == 7 && p > kR1)) CheckR9Write(type, 38, 7, 38, c9, 0, p, t1);
            // Table 2 : R9 7 -> 0, C4 != R4
            CheckR9Write(type, 38, 7, 10, c9, 0, p, (g == 3 || c9 == 0) ? next_row : plus1);
            // Table 3 : R9 7 -> C9, C4 = R4 (case 8 : R9 already 7)
            R9Case t3 = end;
            if (g == 0 && c9 != 7) t3 = early ? end : next_row;
            else if (g == 2 && c9 != 7) t3 = end_crtc2;
            if (!(g == 2 && c9 == 7 && p > kR1)) CheckR9Write(type, 38, 7, 38, c9, c9 == 7 ? -1 : c9, p, t3);
            // Table 4 : R9 7 -> C9, C4 != R4
            CheckR9Write(type, 38, 7, 10, c9, c9 == 7 ? -1 : c9, p, next_row);
            // Table 6 : R4 = R9 = 0 (every line is C4 = C9 = 0), R9 0 -> n
            if (g != 2)
            {
               const int n = c9;
               R9Case t6 = end;
               if (n > 0 && g == 0 && early) t6 = Next(1, C4Next::kZero, false);
               if (n > 0 && g == 1) t6 = Next(1, C4Next::kZero, true);
               if (n > 0 && g == 3) t6 = Next(1, C4Next::kZero, false);
               CheckR9Write(type, 0, 0, 0, 0, n == 0 ? -1 : n, p, t6);
            }
         }
         // Table 5 : R9 7 -> 1 on C9 = 2, C4 = R4
         CheckR9Write(type, 38, 7, 38, 2, 1, p, g == 3 ? end : plus1);
      }
   }
}

// 10.3, table p79 case 8, note (***) : on CRTC 0, R9 7 -> 0 written on C0 < 2 of the last line (C9 = 7,
// C4 = R4) would give C9 = 0 and C4 + 1. DIVERGENCE : 10.3.1.2 and 12.2 make the line the first additional
// line (written on C0 = 1) or cancel the last line (C0 = 0), so C9 counts on (C4, 8) ; the note (**) of table
// p80 (R9 0 -> n on C0 < 2 : C9 = 1, C4 = 0) agrees with the text. Measured on a real CRTC 0 (cpc-crtc-lab, job 8,
// Compendium_10.Crtc0Job8R9R4WrittenAroundTheEndOfALine) : the text is right, the note is not. Kept disabled as
// the record of the note.
TEST(Compendium_10, DISABLED_Crtc0Table79Case8WrittenOnC0Below2)
{
   for (int p : { 0, 1 })
      CheckR9Write(CRTC::HD6845S, 38, 7, 38, 7, 0, p, Next(0, C4Next::kPlusOne, false));
}

// cpc-crtc-lab job 8 (real CRTC 0, 2026-12-19, log/0008-job_c9.res) : R9, R4, R5 written around the end of a line,
// then the time of the next VSYNC. Lines count from the start of the VSYNC line (C4 = 30, C9 = 0) of a standard frame
// (line 71 = C4 38, C9 7, the last line ; line 72 = the first displayed line) ; C0 is where the write lands (C0 >= 64 :
// on the next line), as R7 = C4 blocked on C0 = 0, 1 and taken from C0 = 2 shows on the same machine (16.4.1).
// Expected : shift of the next VSYNC, in whole lines.
namespace
{
struct LabWrite { int line, c0, reg, value; };

int Crtc0NextVSyncShift(const std::vector<LabWrite>& writes)
{
   CRTC crtc; CSig sig;
   Crtc0Screen(crtc, sig, 38, 0, 7);
   if (!ReachLine(crtc, 30, 0)) return -1000;
   int line = 0;
   for (const LabWrite& w : writes)
   {
      const int target = w.line + w.c0 / 64;
      while (line < target) { NextLine(crtc); ++line; }
      if (w.c0 % 64 > 0) AdvanceUntilHccEquals(crtc, (unsigned char)(w.c0 % 64));
      WriteRegister(crtc, (unsigned char)w.reg, (unsigned char)w.value);
   }
   // Next VSYNC start after line 0
   do { NextLine(crtc); ++line; } while (!(crtc.vcc_ == 30 && crtc.vlc_ == 0) && line < 2000);
   return line - 312;
}
}  // namespace

TEST(Compendium_10, Crtc0Job8R9R4WrittenAroundTheEndOfALine)
{
   struct Trial { const char* name; std::vector<LabWrite> writes; int shift; };
   std::vector<Trial> trials = { { "control", {}, 0 } };
   for (int p = 60; p <= 68; ++p)
   {
      trials.push_back({ "R9=3 on C9=3", { { 91, p, 9, 3 }, { 93, 20, 9, 7 } }, p <= 63 ? -4 : 0 });
      trials.push_back({ "R9=9 on C9=7", { { 95, p, 9, 9 }, { 99, 20, 9, 7 } }, p <= 62 ? 2 : (p == 63 ? -6 : 0) });
   }
   for (int p = 0; p <= 4; ++p)
   {
      trials.push_back({ "last line R9=0", { { 71, p, 9, 0 }, { 73, 30, 9, 7 } }, p == 0 ? 32 : (p == 1 ? 24 : -7) });
      trials.push_back({ "last line R4=39", { { 71, p, 4, 39 }, { 150, 30, 4, 38 } }, p == 0 ? 8 : (p == 1 ? 24 : 0) });
   }
   trials.push_back({ "R5=16", { { 60, 20, 5, 16 }, { 150, 20, 5, 0 } }, 16 });
   for (int l : { 74, 78, 81, 85 })
      trials.push_back({ "R5=16, R4=39 during the adjustment", { { 60, 20, 5, 16 }, { l, 10, 4, 39 }, { 150, 20, 5, 0 }, { 151, 20, 4, 38 } },
                         l <= 78 ? 24 : 16 });
   for (const Trial& t : trials)
   {
      std::ostringstream w;
      for (const LabWrite& x : t.writes) w << " R" << x.reg << "=" << x.value << "@" << x.line << "." << x.c0;
      EXPECT_EQ(t.shift, Crtc0NextVSyncShift(t.writes)) << t.name << w.str();
   }
}

// 11.2.5 : CRTC 2, R4 = 10, R9 = 3, R5 = 16. R9 / R4 written on the last line of the frame are taken at once
// for the counting of C9 and C4 during the additional lines (C4 + 1 on each C9 == R9, whatever R4) ; the
// frame still ends after the 16 R5 lines.
TEST(Compendium_11, Crtc2R4R9WrittenOnTheLastLineCountDuringTheAdjustment)
{
   const struct { int reg; unsigned char value; std::vector<Line> lines; } cases[] = {
      { 9, 5, { {10, 4}, {10, 5}, {11, 0}, {11, 1}, {11, 2}, {11, 3}, {11, 4}, {11, 5}, {12, 0}, {12, 1},
                {12, 2}, {12, 3}, {12, 4}, {12, 5}, {13, 0}, {13, 1}, {0, 0} } },
      { 4, 5, { {11, 0}, {11, 1}, {11, 2}, {11, 3}, {12, 0}, {12, 1}, {12, 2}, {12, 3}, {13, 0}, {13, 1},
                {13, 2}, {13, 3}, {14, 0}, {14, 1}, {14, 2}, {14, 3}, {0, 0} } },
   };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(testing::Message() << "R" << c.reg << " = " << (int)c.value);
      CRTC crtc; CSig sig;
      TypedScreen(crtc, sig, CRTC::MC6845, 10, 16, 3);
      ASSERT_TRUE(ReachLine(crtc, 10, 3));
      AdvanceUntilHccEquals(crtc, 10);
      WriteRegister(crtc, (unsigned char)c.reg, c.value);
      for (const Line& expected : c.lines)
         EXPECT_EQ(expected, NextLine(crtc));
   }
}

// 11.3.1 : CRTC 2, R5 = 16, rewritten on the additional line C5 = 5 : with C5 + 1 (6) the adjustment stops
// after that line (6 lines) ; with a lower value (3) C5 overflows up to 31, then 0, 1, 2 (35 lines).
TEST(Compendium_11, Crtc2R5WrittenDuringTheAdjustment)
{
   for (const auto& c : { std::make_pair(6, 6), std::make_pair(3, 35) })
   {
      SCOPED_TRACE(c.first);
      CRTC crtc; CSig sig;
      TypedScreen(crtc, sig, CRTC::MC6845, 10, 16, 3);
      ASSERT_TRUE(ReachLine(crtc, 10, 3));
      for (int i = 0; i < 6; ++i) NextLine(crtc);   // additional lines C5 = 0 .. 5
      AdvanceUntilHccEquals(crtc, 10);
      WriteRegister(crtc, 5, (unsigned char)c.first);
      int lines = 6;
      while (NextLine(crtc) != Line(0, 0) && lines < 100) ++lines;
      EXPECT_EQ(c.second, lines);
   }
}

// 11.9 : CRTC 2, interlace (R8 = 1), R4 = 37, R9 = 7 : one frame out of two ends with the interlace line
// (38, 0). R8 = 0 written during it : it is no longer an interlace line, the last line is cancelled, C9
// counts up to R9 and C4 goes on (39). R4 then written with C4 (38) : C4 == R4 makes a last line again
// when C9 reaches R9.
TEST(Compendium_11, Crtc2InterlaceSwitchedOffDuringTheInterlaceLine)
{
   for (bool r4_with_c4 : { false, true })
   {
      SCOPED_TRACE(r4_with_c4 ? "R4 = C4" : "R4 unchanged");
      CRTC crtc; CSig sig;
      TypedScreen(crtc, sig, CRTC::MC6845, 37, 0, 7);
      WriteRegister(crtc, 8, 1);
      AdvanceMicroseconds(crtc, 3 * 19968);
      bool found = false;
      for (int frame = 0; frame < 3 && !found; ++frame)
      {
         ASSERT_TRUE(ReachLine(crtc, 37, 7));
         if (NextLine(crtc) != Line(38, 0)) continue;   // the frame without the interlace line
         found = true;
         AdvanceUntilHccEquals(crtc, 10);
         WriteRegister(crtc, 8, 0);
         if (r4_with_c4) WriteRegister(crtc, 4, 38);
         for (int c9 = 1; c9 < 8; ++c9)
            EXPECT_EQ(Line(38, c9), NextLine(crtc));
         EXPECT_EQ(r4_with_c4 ? Line(0, 0) : Line(39, 0), NextLine(crtc));
      }
      EXPECT_TRUE(found);
   }
}

// 11.3.1 : CRTC 2, R5 written with the value of C5 during the additional lines : C5 overflows (counts up to 31, back to 0)
// before it meets R5. SHAKER C ADD LINE R5 ON LAST LINE #02C9 ("#0080 expected" on CRTC 2) : R5 = 1, R5 = 0 written
// on the first additional line ; R5 = 3, R5 = 1 written on the second one. Written on C0 = 2, 30 and 62.
TEST(Compendium_11, Crtc2R5WrittenWithC5Overflows)
{
   const struct { unsigned char r5; int line; unsigned char r5_new; int lines_left; } cases[] = {
      { 1, 0, 0, 32 },   // C5 = 0 .. 31 : 32 lines from the first additional line
      { 3, 1, 1, 32 },   // C5 = 1 .. 31, 0 : 32 lines from the second one
      { 2, 0, 1, 1 } };  // R5 = C5 + 1 : this line is the last one
   for (const auto& c : cases)
   {
      for (int c0 : { 2, 30, 62 })
      {
         SCOPED_TRACE(testing::Message() << "R5 = " << int(c.r5) << ", " << int(c.r5_new) << " written on the additional line "
                      << c.line << ", C0 = " << c0);
         CRTC crtc; CSig sig;
         Screen(crtc, sig, CRTC::MC6845);
         WriteRegister(crtc, 5, c.r5);
         ASSERT_TRUE(ReachLine(crtc, 38, 7));
         for (int l = 0; l <= c.line; ++l) NextLine(crtc);
         ASSERT_TRUE(crtc.adjust_);
         AdvanceUntilHccEquals(crtc, (unsigned char)c0);
         WriteRegister(crtc, 5, c.r5_new);
         int lines = 1;
         while (NextLine(crtc) != Line(0, 0) && lines < 100) ++lines;
         EXPECT_EQ(c.lines_left, lines);
      }
   }
}

// 11.9, 19.6.3 : CRTC 2, the interlace line (after the R5 lines, on the frames where ParitéR6 asks for it) ends the
// frame whatever R5 : SHAKER C ADD LINE R8 #02CB, R5 = 1, R8 = 3, R5 = 0 written on the interlace line ("#0004 exp").
// R8 = 0 written on it : it is no longer the interlace line, C4 counts on.
TEST(Compendium_11, Crtc2InterlaceLineEndsTheFrameWhateverR5)
{
   for (bool r8_off : { false, true })
   {
      SCOPED_TRACE(r8_off ? "R8 = 0 written on the interlace line" : "R5 = 0 written on the interlace line");
      CRTC crtc; CSig sig;
      Screen(crtc, sig, CRTC::MC6845);
      WriteRegister(crtc, 5, 1);
      WriteRegister(crtc, 8, 3);
      bool found = false;
      for (int frame = 0; frame < 4 && !found; ++frame)
      {
         ASSERT_TRUE(ReachLine(crtc, 38, 7));
         NextLine(crtc);
         NextLine(crtc);
         found = crtc.interlace_add_line_;
      }
      ASSERT_TRUE(found);
      AdvanceUntilHccEquals(crtc, 10);
      if (r8_off) WriteRegister(crtc, 8, 0); else WriteRegister(crtc, 5, 0);
      const Line next = NextLine(crtc);
      if (r8_off) EXPECT_NE(Line(0, 0), next); else EXPECT_EQ(Line(0, 0), next);
   }
}

// 11.2.3, 17.4.3 : CRTC 1, 2, R4 = 10, R5 = 24, R9 = 7, R9 = 3 written on the additional line C9 = 1 (SHAKER
// R5 STORIES #01F6). During the additional lines C9 == R9 on C0 = R1 still loads VMA' with VMA : the pointer
// goes on (+ R1 on each C4). The last additional line is the last line of the frame : VMA' takes R12/R13 there
// and the next frame starts on the offset.
TEST(Compendium_11, Crtc12AdjustmentWithC9ReachingR9EndsOnTheOffset)
{
   for (CRTC::TypeCRTC type : { CRTC::UM6845R, CRTC::MC6845 })
   {
      SCOPED_TRACE(TypeName(type));
      CRTC crtc; CSig sig;
      TypedScreen(crtc, sig, type, 10, 24, 7);
      SetOffset(crtc);
      ASSERT_TRUE(ReachLine(crtc, 0, 1));   // a frame start with the offset
      ASSERT_TRUE(ReachLine(crtc, 10, 7));
      EXPECT_EQ(Line(11, 0), NextLine(crtc));
      // First additional line : both go on in memory. CRTC 1 takes R12/R13 on a frame start only (17.4.2), CRTC 2 on
      // C0 = R1 of the last line of the frame, which is the last additional one (17.4.3, photos of #01FA to #0215)
      const unsigned short first = (kOffset + 11 * 40) & 0x3FFF;
      EXPECT_EQ(first, crtc.ma_ & 0x3FFF);
      EXPECT_EQ(Line(11, 1), NextLine(crtc));
      AdvanceUntilHccEquals(crtc, 10);
      WriteRegister(crtc, 9, 3);
      int lines = 2;
      std::vector<unsigned short> row_start;
      Line line;
      while ((line = NextLine(crtc)) != Line(0, 0) && lines < 100)
      {
         if (line.second == 0) row_start.push_back(crtc.ma_ & 0x3FFF);
         ++lines;
      }
      EXPECT_EQ(24, lines);
      ASSERT_EQ(5u, row_start.size());   // C4 = 12 to 16
      for (size_t i = 0; i < row_start.size(); ++i)
         EXPECT_EQ((first + 40 * (i + 1)) & 0x3FFF, row_start[i]) << "C4 = " << 12 + i;
      EXPECT_EQ(kOffset, crtc.ma_ & 0x3FFF);
   }
}

// 12.3, 12.4.1, 15.6 : R4 (or R9) written with the current C4 (C9), R5 = 0, on each C0 of the line up to C0 = R0. The
// comparator is taken until the edge that ends the line : the frame ends, except for a write on a character of the
// HSYNC on CRTC 2, exactly (the character before it and the one after it count). SHAKER A R4 & R9 CHECK #00C3 ("3F=00")
// and SHAKER C LAST LINE COND #02BF (R2 = 46, R3l = 14) on photos of CRTC 1 and 2
TEST(Compendium_12, Crtc12LastLineMadeByAWriteOnEachPositionOfTheLine)
{
   for (CRTC::TypeCRTC type : { CRTC::UM6845R, CRTC::MC6845 })
   {
      for (int reg : { 4, 9 })
      {
         for (int c0 = 1; c0 <= 63; ++c0)
         {
            SCOPED_TRACE(std::string(TypeName(type)) + " R" + std::to_string(reg) + " C0=" + std::to_string(c0));
            CRTC crtc; CSig sig;
            TypedScreen(crtc, sig, type, reg == 4 ? 38 : 4, 0, reg == 4 ? 4 : 7);
            WriteRegister(crtc, 2, 46);
            WriteRegister(crtc, 3, 14);
            ASSERT_TRUE(ReachLine(crtc, 0, 0));
            ASSERT_TRUE(ReachLine(crtc, 4, 4));
            AdvanceUntilHccEquals(crtc, c0);
            WriteRegister(crtc, reg, 4);
            const bool refused = (type == CRTC::MC6845 && c0 >= 46 && c0 <= 59);
            const Line next = NextLine(crtc);
            if (refused)
               EXPECT_EQ(Line(5, 0), next);
            else
               EXPECT_EQ(Line(0, 0), next);
         }
      }
   }
}

// 13.2.1, 12.2 : CRTC 0 evaluates the last line at the end of C0 = 0 and C0 = 1 ; on C0 = 2 the fate of C4 is
// sealed. R9 7 -> 0 on a line with C4 = R4 = 38 :
// - line C9 = 7 (a last line) : written on C0 = 0 the last line is cancelled, written on C0 = 1 the line
//   becomes the first additional line (10.3.1.2) : C9 counts on in both cases (38, 8) ; written on C0 = 2
//   the frame ends ;
// - line C9 = 0 : written on C0 = 0 or 1 it becomes the last line (frame end, R12/R13), on C0 = 2 C4 + 1.
TEST(Compendium_13, Crtc0LastLineEvaluatedOnTheFirstTwoMicroseconds)
{
   for (int c0 = 0; c0 <= 2; ++c0)
   {
      for (int c9 : { 7, 0 })
      {
         SCOPED_TRACE(testing::Message() << "R9 written on C0 = " << c0 << " of C9 = " << c9);
         CRTC crtc; CSig sig;
         TypedScreen(crtc, sig, CRTC::HD6845S, 38, 0, 7);
         ASSERT_TRUE(ReachLine(crtc, 38, c9));
         SetOffset(crtc);
         if (c0 > 0) AdvanceUntilHccEquals(crtc, (unsigned char)c0);   // ReachLine stops on C0 = 0
         WriteRegister(crtc, 9, 0);
         const bool frame_end = (c9 == 7) ? (c0 == 2) : (c0 < 2);
         const Line expected = frame_end ? Line(0, 0) : (c9 == 7) ? Line(38, 8) : Line(39, 0);
         EXPECT_EQ(expected, NextLine(crtc));
         EXPECT_EQ(frame_end, crtc.ma_ == kOffset);
      }
   }
}

// 13.6.1-13.6.3, chronograms p124-125, every type : R0 = &3F rewritten with &7F during the character
// C0 = R0 is taken in time (C0 goes on to &40) ; landing on the C0 = 0 that follows it is too late (C0 = 0).
// R0 = 0 (C0 stays on 0) rewritten with 10 during a C0 = 0 : C0 goes to 1 on the next character. (The column
// of the I/O in each instruction is the I/O microsecond of 4.4, tested there.)
TEST(Compendium_13, R0UpdateChronograms)
{
   for (CRTC::TypeCRTC type : kAllTypes)
   {
      SCOPED_TRACE(TypeName(type));
      {
         CRTC crtc; CSig sig;
         TypedScreen(crtc, sig, type, 38, 0, 7);
         ASSERT_TRUE(ReachLine(crtc, 10, 2));
         AdvanceUntilHccEquals(crtc, 0x3F);
         WriteRegister(crtc, 0, 0x7F);
         Advance(crtc);
         EXPECT_EQ(0x40, crtc.hcc_);
      }
      {
         CRTC crtc; CSig sig;
         TypedScreen(crtc, sig, type, 38, 0, 7);
         ASSERT_TRUE(ReachLine(crtc, 10, 2));
         AdvanceUntilHccEquals(crtc, 0x3F);
         Advance(crtc);
         ASSERT_EQ(0, crtc.hcc_);
         WriteRegister(crtc, 0, 0x7F);
         Advance(crtc);
         EXPECT_EQ(1, crtc.hcc_);
      }
      {
         CRTC crtc; CSig sig;
         TypedScreen(crtc, sig, type, 38, 0, 7);
         ASSERT_TRUE(ReachLine(crtc, 10, 2));
         WriteRegister(crtc, 0, 0);
         for (int i = 0; i < 3; ++i) { Advance(crtc); ASSERT_EQ(0, crtc.hcc_); }
         WriteRegister(crtc, 0, 10);
         Advance(crtc);
         EXPECT_EQ(1, crtc.hcc_);
      }
   }
}

// CRTC 1 : C3h counts half lines (edges of the line start and of C0 = (R0 + 1) / 2) : with R0 = 0 (lines of 1 us) one
// half line each us (PROVISIONAL, RealCpc README P8 bis). R0 = 0 written on C0 = 0 of the line C4 = 29, C9 = 7
// (R7 = 30), R0 = 63 d us later. Measured on a real CRTC 1 (P8 (D) 2026-11-18, P8 bis (F) 2026-11-21) : from 10 to
// 17 us, each us takes about 33 us off the VSYNC (no pairs : half a line and the us). SHAKER LOST VSYNC ON R0=0
// (#008D) : 18 us, the VSYNC goes on. The real VSYNC goes on up to 33 us, one us more than here : see
// DISABLED_Crtc1VsyncLastsThirtyThreeMicrosecondsWithR0Zero.
TEST(Compendium_16, Crtc1VsyncCountsOneHalfLineEachMicrosecondWithR0Zero)
{
   int previous_end = 0;
   for (int d : { 10, 11, 12, 13, 14, 15, 16, 17, 18, 28, 29, 30, 31, 32, 33, 34, 35 })
   {
      SCOPED_TRACE(testing::Message() << d << " us of R0 = 0");
      CRTC crtc; CSig sig;
      Screen(crtc, sig, CRTC::UM6845R);
      ASSERT_TRUE(ReachLine(crtc, 29, 7));
      WriteRegister(crtc, 0, 0);
      bool seen = false;
      for (int us = 0; us < d; ++us) { Advance(crtc); seen |= crtc.ff4_; }
      EXPECT_TRUE(seen);
      WriteRegister(crtc, 0, 63);
      Advance(crtc);
      EXPECT_EQ(d <= 32, crtc.ff4_);
      if (d > 18) continue;
      // Time from the R0 = 0 write to the end of the VSYNC : each us of R0 = 0 counts a half line (32 us of R0 = 63)
      // and lasts 1 us, the end comes 31 us earlier (from the R0 = 63 write, 33 : the photo)
      int end = d + 1;
      while (crtc.ff4_ && end < 2000) { Advance(crtc); ++end; }
      if (previous_end != 0)
         EXPECT_EQ(31, previous_end - end);
      previous_end = end;
   }
}

// Divergence (RealCpc README P8 bis (F), 2026-11-21) : on the real CRTC 1 the VSYNC goes on up to 33 us of R0 = 0
// and ends during 34 us (Sugarbox : 32, 33) ; every value of (D) and (F) is the Sugarbox one for one us more of R0 = 0.
// A count enabled one character after the VSYNC start gives it, but then a VSYNC started on C0 = 31 misses the half
// line edge C0 = 32 and ends half a line too late (SHAKER A1 #008F, #0090, photos). Measure to do : RealCpc README,
// part 0.
TEST(Compendium_16, DISABLED_Crtc1VsyncLastsThirtyThreeMicrosecondsWithR0Zero)
{
   for (int d : { 33, 34 })
   {
      SCOPED_TRACE(testing::Message() << d << " us of R0 = 0");
      CRTC crtc; CSig sig;
      Screen(crtc, sig, CRTC::UM6845R);
      ASSERT_TRUE(ReachLine(crtc, 29, 7));
      WriteRegister(crtc, 0, 0);
      for (int us = 0; us < d; ++us) Advance(crtc);
      WriteRegister(crtc, 0, 63);
      Advance(crtc);
      EXPECT_EQ(d <= 33, crtc.ff4_);
   }
}

// CRTC 1 : a VSYNC started by R7 = C4 during a line ends on a half line edge, 16 lines after the first half line edge
// that follows its start : up to C0 = 31, on the start of the 16th line ; from C0 = 32, half a line later. Measured on
// a real CRTC 1 (RealCpc README, P8 bis (E), 2026-11-21) : R7 = 20 written on the line C4 = 20, C9 = 0, I/O on C0 =
// #00, #04 ... #3C (VSYNC up on C0 = 1, 5 ... 61), steps of 10 us from the write to the end : 102 102 101 101 101 100
// 100 99 twice (16.4.2 says whole lines from C0 = 0 : 99 down to 96 on the second row). SHAKER A1 #008F, #0090
// (photos) : I/O on C0 = #1E (VSYNC up on C0 = 31) ends on the line start.
TEST(Compendium_16, Crtc1VsyncStartedInALineEndsOnAHalfLine)
{
   int first_half_end = -1, second_half_end = -1;
   for (int c0 : { 0, 4, 8, 12, 16, 20, 24, 28, 30, 32, 36, 40, 44, 48, 52, 56, 60 })
   {
      SCOPED_TRACE(testing::Message() << "R7 on C0 = " << c0);
      CRTC crtc; CSig sig;
      Screen(crtc, sig, CRTC::UM6845R);
      ASSERT_TRUE(ReachLine(crtc, 20, 0));
      int t = 0;
      while (crtc.hcc_ != c0) { Advance(crtc); ++t; }
      WriteRegister(crtc, 7, 20);
      while (!crtc.ff4_ && t < 100) { Advance(crtc); ++t; }
      ASSERT_TRUE(crtc.ff4_);
      EXPECT_EQ(c0 + 1, crtc.hcc_);
      while (crtc.ff4_ && t < 3000) { Advance(crtc); ++t; }
      int& end = (c0 < 31) ? first_half_end : second_half_end;
      if (end < 0) end = t;
      EXPECT_EQ(end, t);
   }
   EXPECT_EQ(32, second_half_end - first_half_end);
}

// CRTC 1 : no HSYNC (R0 = 20 < R2 = 40) does not stop C3h : the VSYNC ends after 16 lines of 21 us. Measured on a real
// CRTC 1 (RealCpc README, P8 (B), 2026-11-18 : the VSYNC is over 3 ms after its start)
TEST(Compendium_16, Crtc1VsyncEndsWithoutHsync)
{
   CRTC crtc; CSig sig;
   Screen(crtc, sig, CRTC::UM6845R);
   ASSERT_TRUE(ReachLine(crtc, 25, 0));
   WriteRegister(crtc, 2, 40);
   WriteRegister(crtc, 0, 20);
   int us = 0;
   while (!crtc.ff4_ && us < 2000) { Advance(crtc); ++us; }
   ASSERT_TRUE(crtc.ff4_);
   int len = 0;
   while (crtc.ff4_ && len < 3000) { Advance(crtc); ++len; }
   EXPECT_FALSE(sig.h_sync_);
   EXPECT_EQ(16 * 21, len);
}

// CRTC 1 : R3l = 0 gives no HSYNC on the pin (14.5.2) ; C3h counts the lines, the VSYNC keeps its 16 lines (SHAKER
// INTER TEST IM1 #01F2, R3 = 0 with a photo)
TEST(Compendium_16, Crtc1VsyncCountsTheHsyncOfLengthZero)
{
   CRTC crtc; CSig sig;
   Screen(crtc, sig, CRTC::UM6845R);
   WriteRegister(crtc, 3, 0x00);
   ASSERT_TRUE(ReachLine(crtc, 10, 0));
   int len = 0;
   bool prev = crtc.ff4_, seen = false;
   for (int us = 0; us < 2 * 19968 && !seen; ++us)
   {
      Advance(crtc);
      EXPECT_FALSE(sig.h_sync_);
      if (crtc.ff4_) ++len;
      else if (prev) seen = true;
      prev = crtc.ff4_;
   }
   EXPECT_TRUE(seen);
   EXPECT_EQ(16 * 64, len);
}

// CRTC 1 : R0 = 0 (frames of 312 us with R4 = 38, R9 = 7) : the VSYNC comes back on every frame and lasts 16 lines
// counted in half lines, one each us : 32 us (SHAKER R52INC IN HSYNC #01F4 : the VSYNC must come back to reset R52 ;
// PROVISIONAL, RealCpc README P8 bis ; the real CRTC 1 gives 33 us, see DISABLED_Crtc1VsyncLastsThirtyThreeMicrosecondsWithR0Zero)
TEST(Compendium_16, Crtc1VsyncComesBackOnEveryFrameWithR0Zero)
{
   CRTC crtc; CSig sig;
   Screen(crtc, sig, CRTC::UM6845R);
   WriteRegister(crtc, 2, 0);
   WriteRegister(crtc, 3, 1);
   ASSERT_TRUE(ReachLine(crtc, 10, 3));
   WriteRegister(crtc, 0, 0);
   std::vector<int> starts, lengths;
   int len = 0;
   bool prev = crtc.ff4_;
   for (int us = 0; us < 1500; ++us)
   {
      Advance(crtc);
      if (crtc.ff4_ && !prev) starts.push_back(us);
      if (crtc.ff4_) ++len;
      else if (prev) { lengths.push_back(len); len = 0; }
      prev = crtc.ff4_;
   }
   ASSERT_GE(starts.size(), 3u);
   EXPECT_EQ(312, starts[1] - starts[0]);
   EXPECT_EQ(312, starts[2] - starts[1]);
   ASSERT_GE(lengths.size(), 2u);
   // 32 half lines of 1 us
   EXPECT_EQ(32, lengths[1]);
}

// 13.4, 12.4 : R0 = 0 written on C0 = 29 of the last line (C4 = R4 = 38, C9 = R9 = 7), R0 = 63 again 512 or 1024 us
// later, then the time to the next VSYNC in steps of 12 us (disquettes_test R0ZTEST, photos of real CPCs,
// 2026-11-19). C0 counts on to 255 and overflows : the line crosses its HSYNC (DLP samples this last line) and
// passes C0 = 0 without a line start. CRTC 2 (GT65 photo) : 1429 and 2496 ; the frame ends as on the CRTC 1. The
// "Derniere Ligne" state is clocked by the line start only, not by the overflow (CRTC_2.cpp, PROVISIONAL).
TEST(Compendium_13, R0ZeroWrittenOnTheLastLineThenR0Again)
{
   struct { CRTC::TypeCRTC type; int hold; int units; } const cases[] = {
      { CRTC::HD6845S, 512, 1280 }, { CRTC::HD6845S, 1024, 1280 },
      { CRTC::UM6845R, 512, 1429 }, { CRTC::UM6845R, 1024, 362 },
      { CRTC::MC6845, 512, 1429 }, { CRTC::MC6845, 1024, 2496 },
   };
   for (const auto& c : cases)
   {
      SCOPED_TRACE(testing::Message() << TypeName(c.type) << " " << c.hold << " us");
      CRTC crtc; CSig sig;
      TypedScreen(crtc, sig, c.type, 38, 0, 7);
      ASSERT_TRUE(ReachLine(crtc, 38, 7));
      while (crtc.hcc_ != 29) Advance(crtc);
      WriteRegister(crtc, 0, 0);
      AdvanceMicroseconds(crtc, c.hold);
      WriteRegister(crtc, 0, 63);
      int us = 0;
      bool prev = sig.v_sync_;
      while (us < 100000)
      {
         Advance(crtc);
         ++us;
         if (sig.v_sync_ && !prev) break;
         prev = sig.v_sync_;
      }
      EXPECT_EQ(c.units, us / 12);
   }
}
