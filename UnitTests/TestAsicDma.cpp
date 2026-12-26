#include "gtest/gtest.h"

#include "TestUtils.h"
#include "TestWorkspace.h"
#include "Motherboard.h"
#include "MachineState.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <sstream>
#include <vector>

// DMA sequencer of the ASIC (VGA.cpp, GateArray::HandleDMA ; DMA.cpp, HsyncTick), against the measures of
// plusdma (CLAUDESTRAD, tools/plusdma) on a real 6128 Plus (photo of 2026-11-20, UnitTests/disquettes_test/
// PLUSDMA) :
// - section A : the INT flag of DCSR, read d us after a synchro : one channel alone sets it 3 us after the
//   HSYNC rise, any of the three ; the 3 channels together 5, 6 and 7 us after it, channel 0 first ;
// - section C : PAUSE 16, prescaler p1, then p2 written after k lines : lines until the STOP.

namespace
{

struct PlusMachine
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = nullptr;

   PlusMachine()
   {
      machine = new EmulatorEngine();
      display.Init(false);
      display.Show(false);
      machine->SetDirectories(&dirImp);
      machine->SetLog(&log);
      machine->SetConfigurationManager(&conf_manager);
      machine->Init(&display, &soundFactory);
      machine->GetMem()->Initialisation();
      machine->LoadConfiguration("CONF/CPC6128PLUSFR.cfg");
      machine->Reinit();
      machine->SetFixedSpeed(true);
      machine->SetSpeedLimit(EmulatorEngine::E_FULL);
      for (int i = 0; i < 10; ++i)
         machine->RunTimeSlice(true);
      // RMR2 : ASIC registers in 4000-7FFF
      machine->GetMem()->SetRmr2(0x18);
      // The Z80 waits on DI : HALT, the firmware does not run
      machine->GetMem()->Set(0x8000, 0xF3);
      machine->GetMem()->Set(0x8001, 0x76);
      machine->GetProc()->PrepareForFetch(0x8000);
      Step(8);
      // DMA stopped, flags cleared, prescalers 0
      Write(0x6C0F, 0x00);
      Write(0x6C0F, 0x70);
      Write(0x6C02, 0); Write(0x6C06, 0); Write(0x6C0A, 0);
   }
   ~PlusMachine() { delete machine; }

   void Write(unsigned short address, unsigned char data) { machine->GetMem()->Set(address, data); }
   unsigned char Dcsr() { return machine->GetMem()->GetDCSR(); }

   // One microsecond ; true if the HSYNC pin rose during it
   bool Step(int us = 1)
   {
      bool rise = false;
      for (int i = 0; i < us; ++i)
      {
         const bool before = machine->GetMotherboard()->GetSig()->h_sync_;
         machine->GetMotherboard()->DebugNew(4);
         rise |= !before && machine->GetMotherboard()->GetSig()->h_sync_;
      }
      return rise;
   }
   void ToNextHsync() { while (!Step()) {} }

   // DMA program of the channel, at 0x9000 + 0x100 * channel
   void Program(int channel, std::initializer_list<unsigned short> instructions)
   {
      unsigned short address = 0x9000 + 0x100 * channel;
      Write(0x6C00 + 4 * channel, address & 0xFF);
      Write(0x6C01 + 4 * channel, address >> 8);
      for (unsigned short instruction : instructions)
      {
         Write(address++, instruction & 0xFF);
         Write(address++, instruction >> 8);
      }
   }
};

const unsigned short kInt = 0x4010, kStop = 0x4020;

// Microseconds from the HSYNC rise to the INT flag of each channel of the mask, enabled 10 us after an HSYNC
std::vector<int> IntFlagDelays(unsigned char mask)
{
   PlusMachine m;
   for (int c = 0; c < 3; ++c)
      m.Program(c, { kInt | kStop });
   m.ToNextHsync();
   m.Step(10);
   m.Write(0x6C0F, mask);
   m.ToNextHsync();
   std::vector<int> delays(3, -1);
   for (int us = 0; us < 20; ++us)
   {
      for (int c = 0; c < 3; ++c)
         if (delays[c] < 0 && (m.Dcsr() & (0x40 >> c)))
            delays[c] = us;
      m.Step();
   }
   return delays;
}

}

// Section A, one channel alone : 3 us after the HSYNC rise, for each of the three
TEST(AsicDma, OneChannelAloneExecutesThreeMicrosecondsAfterTheHsync)
{
   EXPECT_EQ(3, IntFlagDelays(0x1)[0]);
   EXPECT_EQ(3, IntFlagDelays(0x2)[1]);
   EXPECT_EQ(3, IntFlagDelays(0x4)[2]);
}

// Section A, the three channels : fetched one after the other, then executed one after the other
TEST(AsicDma, ThreeChannelsExecuteAfterTheThreeFetches)
{
   const std::vector<int> d = IntFlagDelays(0x7);
   EXPECT_EQ(5, d[0]);
   EXPECT_EQ(6, d[1]);
   EXPECT_EQ(7, d[2]);
}

// Two channels : two fetches, then two executions, whatever the channels
TEST(AsicDma, TwoChannelsExecuteAfterTheTwoFetches)
{
   const std::vector<int> d01 = IntFlagDelays(0x3);
   EXPECT_EQ(4, d01[0]);
   EXPECT_EQ(5, d01[1]);
   const std::vector<int> d12 = IntFlagDelays(0x6);
   EXPECT_EQ(4, d12[1]);
   EXPECT_EQ(5, d12[2]);
}

namespace
{
// HSYNC from the one of the INT to the one of the STOP : INT, PAUSE 16, STOP, prescaler p1, p2 written
// `write_at` us after the k-th HSYNC after the INT
int LinesToStop(int p1, int p2, int k, int write_at)
{
   PlusMachine m;
   m.Write(0x6C02, (unsigned char)p1);
   m.Program(0, { kInt, 0x1000 | 16, kStop });
   m.ToNextHsync();
   m.Step(10);
   m.Write(0x6C0F, 0x01);
   m.ToNextHsync();                                         // HSYNC of the INT
   int lines = 0;
   for (int us = 0; lines < 400; ++us)
   {
      if (lines == k && us == write_at)
         m.Write(0x6C02, (unsigned char)p2);
      if (m.Step())
      {
         ++lines;
         us = 0;
      }
      if ((m.Dcsr() & 0x01) == 0)
         return lines;
   }
   return -1;
}

// plusdma, section C, real 6128 Plus : lines counted by the program from its write to the STOP
const char* kPause16[][2] = {
   { "4>4", "081 076 076 076 076 076 071 071 071 071 071 066 066 066 066 066" },
   { "4>1", "033 031 031 031 031 031 029 029 029 029 029 027 027 027 027 027" },
   { "4>8", "145 136 136 136 136 136 127 127 127 127 127 118 118 118 118 118" },
   { "1>1", "033 031 031 029 029 027 027 025 025 023 023 021 021 019 019 017" },
   { "1>4", "081 076 076 071 071 066 066 061 061 056 056 051 051 046 046 041" },
   { "0>0", "017 016 015 014 013 012 011 010 009 008 007 006 005 004 003 002" },
   { "0>3", "065 061 057 053 049 045 041 037 033 029 025 021 017 013 009 005" },
   { "3>0", "017 016 016 016 016 015 015 015 015 014 014 014 014 013 013 013" },
};
}

// Section C : the whole table. The program counts the lines from its write, in the line k : k + its count is
// the HSYNC of the STOP after the one of the INT.
// The write is latched until the next HSYNC : the same result 1 us after the HSYNC, in the middle of the
// line, and 1 us before the next one.
TEST(AsicDma, PauseAndPrescalerWritesGiveTheTableOfTheRealPlus)
{
   for (const auto& row : kPause16)
   {
      const int p1 = row[0][0] - '0', p2 = row[0][2] - '0';
      std::istringstream values(row[1]);
      for (int k = 0; k < 16; ++k)
      {
         int expected;
         values >> expected;
         for (int write_at : { 1, 30, 62 })
            EXPECT_EQ(expected + k, LinesToStop(p1, p2, k, write_at))
               << row[0] << " k=" << k << " write " << write_at << " us after the HSYNC";
      }
   }
}

// Interrupt controller of the ASIC (Arnold V 2.7 ; CSig::Propagate, CSig::AcqInt) : one request flip-flop per
// source (raster, DMA 2, 1, 0), /INT low while one is set, a fixed priority encoder sampled by the acknowledge
// gives the vector and resets the flip-flop of that source only (a DMA one when IVR D0 = 0).
namespace
{
// IM 2, I = #A0, IVR = #00 : DMA 2 -> #A000, DMA 1 -> #A002, DMA 0 -> #A004, raster -> #A006. The DMA handlers
// store their vector (#00, #02, #04) at (HL) and go on, the raster one only returns.
// #8000 : DI, IM 2, I = #A0, HL = #B000, then waits with interrupts disabled (JR $) ;
// #8020 : EI, HALT, loop.
struct VectoredMachine : public PlusMachine
{
   VectoredMachine(unsigned char ivr)
   {
      const unsigned char code[] = { 0xF3, 0xED, 0x5E, 0x3E, 0xA0, 0xED, 0x47, 0x21, 0x00, 0xB0, 0x18, 0xFE };
      for (unsigned i = 0; i < sizeof(code); ++i) Write(0x8000 + i, code[i]);
      const unsigned char loop[] = { 0xFB, 0x76, 0x18, 0xFC };
      for (unsigned i = 0; i < sizeof(loop); ++i) Write(0x8020 + i, loop[i]);
      for (int v = 0; v < 4; ++v)
      {
         Write(0xA000 + 2 * v, 0x10 * v);
         Write(0xA001 + 2 * v, 0xA1);
         const unsigned short h = 0xA100 + 0x10 * v;
         if (v < 3)
         {
            const unsigned char handler[] = { 0x3E, (unsigned char)(2 * v), 0x77, 0x23, 0xFB, 0xC9 };
            for (unsigned i = 0; i < sizeof(handler); ++i) Write(h + i, handler[i]);
         }
         else
         {
            Write(h, 0xFB); Write(h + 1, 0xC9);
         }
      }
      for (int i = 0; i < 0x100; ++i) Write(0xB000 + i, 0xFF);
      Write(0x6805, ivr);
      machine->GetProc()->PrepareForFetch(0x8000);
      Step(20);
   }
   void EnableInterrupts() { machine->GetProc()->PrepareForFetch(0x8020); }
   // The DMA vectors received, in order (the raster ones are not stored)
   std::vector<int> Served()
   {
      std::vector<int> v;
      for (unsigned short a = 0xB000; a < 0xB100 && machine->GetMem()->Get(a) != 0xFF; ++a)
         v.push_back(machine->GetMem()->Get(a));
      return v;
   }
   bool Int() { return machine->GetMotherboard()->GetSig()->int_; }
};
}

// Sonic GX : the DMA 0 INT (end of the screen) and the DMA 1 one come 1 us apart, the second during the
// acknowledge of the first. Each one is served once, whatever the order (the encoder picks DMA 1 if both are set
// when the Z80 acknowledges) : the first acknowledge does not take the other away.
TEST(AsicDma, TwoRequestsOneMicrosecondApartAreBothServed)
{
   VectoredMachine m(0x00);
   m.Program(0, { kInt | kStop });
   m.Program(1, { kInt | kStop });
   m.EnableInterrupts();
   m.Step(4);
   m.ToNextHsync();
   m.Step(10);
   m.Write(0x6C0F, 0x03);
   m.ToNextHsync();
   m.Step(60);
   std::vector<int> served = m.Served();
   std::sort(served.begin(), served.end());
   EXPECT_EQ((std::vector<int>{ 2, 4 }), served);
   EXPECT_EQ(0, m.Dcsr() & 0x70);
}

// Two requests set with interrupts disabled : served by priority, DMA 1 before DMA 0, then DMA 2 before both
TEST(AsicDma, PendingRequestsAreServedByPriority)
{
   {
      VectoredMachine m(0x00);
      m.Program(0, { kInt | kStop });
      m.Program(1, { kInt | kStop });
      m.Write(0x6C0F, 0x03);
      m.Step(130);
      EXPECT_EQ(0x60, m.Dcsr() & 0x70);
      m.EnableInterrupts();
      m.Step(60);
      EXPECT_EQ((std::vector<int>{ 2, 4 }), m.Served());
   }
   {
      VectoredMachine m(0x00);
      for (int c = 0; c < 3; ++c)
         m.Program(c, { kInt | kStop });
      m.Write(0x6C0F, 0x07);
      m.Step(130);
      EXPECT_EQ(0x70, m.Dcsr() & 0x70);
      m.EnableInterrupts();
      m.Step(90);
      EXPECT_EQ((std::vector<int>{ 0, 2, 4 }), m.Served());
   }
}

// DCSR : a 0 written to D6-D4 keeps the request (writing the enables does not take it away), a 1 resets it and
// releases /INT when no other request is left
TEST(AsicDma, DcsrWriteResetsOnlyTheRequestsWrittenToOne)
{
   VectoredMachine m(0x01);
   m.Program(0, { kInt | kStop });
   m.Write(0x6C0F, 0x01);
   m.Step(130);
   EXPECT_EQ(0x40, m.Dcsr() & 0x70);
   EXPECT_TRUE(m.Int());
   m.Write(0x6C0F, 0x02);
   m.Step(2);
   EXPECT_EQ(0x40, m.Dcsr() & 0x70);
   EXPECT_TRUE(m.Int());
   m.Write(0x6C0F, 0x42);
   EXPECT_EQ(0x00, m.Dcsr() & 0x70);
   m.Step(1);
   EXPECT_FALSE(m.Int());
}

// IVR D0 = 1 : the acknowledge does not reset the request, the channel goes on interrupting until the DCSR write
TEST(AsicDma, WithoutAutomaticClearTheRequestInterruptsUntilTheDcsrWrite)
{
   VectoredMachine m(0x01);
   m.Program(0, { kInt | kStop });
   m.Write(0x6C0F, 0x01);
   m.Step(130);
   m.EnableInterrupts();
   m.Step(100);
   const size_t served = m.Served().size();
   EXPECT_GT(served, 3u);
   EXPECT_EQ(0x40, m.Dcsr() & 0x70);
   m.Write(0x6C0F, 0x40);
   m.Step(100);
   EXPECT_LE(m.Served().size(), served + 1);
   EXPECT_EQ(0x00, m.Dcsr() & 0x70);
}

namespace
{

// P35 (RealCpc README, plusp35.cpr, real 6128 Plus 2026-12-14) : up to which microsecond does a write of DCSR start
// the channel on an HSYNC ? DCSR written k us after the microsecond of an HSYNC rise (k < 0 : before the next one),
// channel 2 alone, INT|STOP : HSYNC rises seen after the write before its INT flag (0 : it started on the rise
// before the write), and microseconds from that rise to the flag.
struct DcsrStart { int rises; int delay; };
DcsrStart StartAfterDcsrWrite(int k)
{
   PlusMachine m;
   m.Program(2, { kInt | kStop });
   m.ToNextHsync();
   m.Step(k < 0 ? 64 + k : k);
   m.Write(0x6C0F, 0x04);
   int rises = 0, since = k < 0 ? 0 : k;
   for (int us = 0; us < 300; ++us)
   {
      if (m.Dcsr() & 0x10)
         return { rises, since };
      if (m.Step())
      {
         ++rises;
         since = 0;
      }
      else
      {
         ++since;
      }
   }
   return { -1, -1 };
}

}

// The request flip-flop of a channel samples DCSR 2 us after the HSYNC rise (VGA.cpp, GateArray::LatchDMARequests) :
// a write in the microsecond of the rise or in the next one still starts the channel on it (P35 : 2 us later than
// a sampling on the rise ; Sonic GX bonus stage). The fetch and the execution keep their microseconds : the INT
// flag 3 us after the rise.
TEST(AsicDma, DcsrWrittenUpToTwoMicrosecondsAfterTheHsyncRiseStartsTheChannelOnIt)
{
   for (int k : { -10, -3, -2, -1 })
   {
      const DcsrStart s = StartAfterDcsrWrite(k);
      EXPECT_EQ(1, s.rises) << "k = " << k;
      EXPECT_EQ(3, s.delay) << "k = " << k;
   }
   for (int k : { 0, 1 })
   {
      const DcsrStart s = StartAfterDcsrWrite(k);
      EXPECT_EQ(0, s.rises) << "k = " << k;
      EXPECT_EQ(3, s.delay) << "k = " << k;
   }
   for (int k : { 2, 3, 10, 40 })
   {
      const DcsrStart s = StartAfterDcsrWrite(k);
      EXPECT_EQ(1, s.rises) << "k = " << k;
      EXPECT_EQ(3, s.delay) << "k = " << k;
   }
}

// andy.bin (res/plus ; not on asic.dsk : real 6128 Plus run from the cartridge RealCpc/plusandy.cpr, video
// RealCpc/PXL_20261216_085101248.mp4). PRI on line 1 starts channel 0 once ; its list is REPEAT 291 / LOOP, INT,
// PAUSE 2, INT, PAUSE 4, INT, PAUSE 8, INT, STOP and each DMA interrupt (handler #2099) rotates the border colour.
// The handler of the 4th INT rewrites SAR0 before the channel reaches its STOP : the list runs again, 310 lines a
// pass in a 312-line frame. Real Plus : one group of red bands (pink 5 lines, red 9) that climbs the border, back at
// the same place every 3.1 s (2 lines a frame : 156 frames).
TEST(AsicDma, AndyListRestartsBeforeItsStopAndClimbsTwoLinesAFrame)
{
   PlusMachine m;
   std::ifstream file(TestWorkspace::Fixture("./res/plus/andy.bin"), std::ios::binary);
   ASSERT_TRUE(file.good());
   std::vector<unsigned char> bin((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
   ASSERT_GT(bin.size(), 128u);
   for (size_t i = 128; i < bin.size(); ++i)
      m.Write(static_cast<unsigned short>(0x2000 + i - 128), bin[i]);
   // As the cartridge : LD BC,#7F8C / OUT (C),C (lower ROM off) / JP #2000
   const unsigned char trampoline[] = { 0x01, 0x8C, 0x7F, 0xED, 0x49, 0xC3, 0x00, 0x20 };
   for (size_t i = 0; i < sizeof(trampoline); ++i)
      m.Write(static_cast<unsigned short>(0x8800 + i), trampoline[i]);
   m.machine->GetProc()->PrepareForFetch(0x8800);

   // Line of the frame (R9 = 7) each time the Z80 enters the DMA handler
   CRTC* crtc = m.machine->GetCRTC();
   std::vector<int> lines;
   bool in_handler = false;
   for (int us = 0; us < 64 * 312 * 40 && lines.size() < 16; ++us)
   {
      m.Step();
      const bool at = m.machine->GetProc()->GetPC() == 0x2099;
      if (at && !in_handler)
         lines.push_back(crtc->vcc_ * 8 + crtc->vlc_);
      in_handler = at;
   }
   ASSERT_EQ(16u, lines.size());
   for (size_t g = 0; g < 4; ++g)
   {
      EXPECT_EQ(3, lines[4 * g + 1] - lines[4 * g]) << "group " << g;
      EXPECT_EQ(5, lines[4 * g + 2] - lines[4 * g + 1]) << "group " << g;
      EXPECT_EQ(9, lines[4 * g + 3] - lines[4 * g + 2]) << "group " << g;
      if (g > 0)
         EXPECT_EQ(310, (lines[4 * g] - lines[4 * (g - 1)] + 312) % 312) << "group " << g;   // 2 lines higher
   }
}

// The DMA 0 and DMA 1 requests are set, the Z80 leaves DI for EI : HALT. A state saved on any T-state of what follows
// (the acknowledges, the reads of the vectors, the handlers) gives the same interrupts when it is loaded, also in a
// machine that is itself between its acknowledge and the read of its vector.
namespace
{
void RequestDma0And1(VectoredMachine& m)
{
   m.Program(0, { kInt | kStop });
   m.Program(1, { kInt | kStop });
   m.Write(0x6C0F, 0x03);
   m.Step(130);
   m.EnableInterrupts();
}

void StepToTheVectorPending(VectoredMachine& m)
{
   for (int i = 0; i < 100 && !m.machine->GetMotherboard()->GetSig()->dma_vector_pending_; ++i)
      m.machine->GetMotherboard()->DebugNew(1);
}
}

TEST(AsicDma, StateSavedDuringAnAcknowledgeKeepsTheRequests)
{
   for (int cycles = 0; cycles < 60; ++cycles)
   {
      VectoredMachine m(0x00);
      RequestDma0And1(m);
      m.machine->GetMotherboard()->DebugNew(cycles);
      std::vector<unsigned char> state;
      ASSERT_TRUE(MachineState::Save(m.machine, state));

      m.Step(120);
      ASSERT_EQ((std::vector<int>{ 2, 4 }), m.Served());
      ASSERT_TRUE(MachineState::Load(m.machine, state.data(), state.size()));
      m.Step(120);
      EXPECT_EQ((std::vector<int>{ 2, 4 }), m.Served()) << "saved after " << cycles << " cycles";
   }
}

TEST(AsicDma, StateLoadedDuringAnAcknowledgeKeepsTheRequests)
{
   VectoredMachine m(0x00);
   RequestDma0And1(m);
   std::vector<unsigned char> state;
   ASSERT_TRUE(MachineState::Save(m.machine, state));

   StepToTheVectorPending(m);
   ASSERT_TRUE(m.machine->GetMotherboard()->GetSig()->dma_vector_pending_);
   ASSERT_TRUE(MachineState::Load(m.machine, state.data(), state.size()));
   EXPECT_FALSE(m.machine->GetMotherboard()->GetSig()->dma_vector_pending_);
   m.Step(120);
   EXPECT_EQ((std::vector<int>{ 2, 4 }), m.Served());
}
