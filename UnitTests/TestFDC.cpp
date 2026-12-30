#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#define _CRT_NONSTDC_NO_DEPRECATE
#endif

#include <iostream>

#include "gtest/gtest.h"
#include "Machine.h"
#include "Display.h"
#include "FDC.h"
#include "DskTypeManager.h"
#include "TestWorkspace.h"
#include "FormatTypeEDSK.h"
#include <filesystem>
#include <algorithm>

/////////////////////////////////////////////////////////////
/// Helper functions


class SoundFactory : public ISoundFactory
{
   virtual ISound* GetSound(const char* pName) { return nullptr; };
   virtual const char* GetSoundName(ISound*) { return "Mock sound"; };

   virtual const char* GetFirstSoundName() { return nullptr; };
   virtual const char* GetNextSoundName() { return nullptr; };
};

class DirectoriesImp : public IDirectories
{
public:
   virtual const char* GetBaseDirectory()
   {
      return ".";
   }
};


/*void InitBinary(char* binary_to_load, unsigned short addr_ok, unsigned short addr_ko)
{
   // Creation dela machine
   DirectoriesImp dirImp;
   CDisplay display;
   display.Init();
   display.Show(true);

   SoundFactory soundFactory;
   EmulatorEngine* machine = new EmulatorEngine("."));
   machine->SetDirectories(&dirImp);

   machine->SetLog(NULL);
   machine->Init(&display, &soundFactory);
   machine->GetMem()->Initialisation();
   machine->SetFixedSpeed(true);
   machine->GetMem()->Initialisation();

   machine->LoadConfiguration("6128", ".\\TestConf.ini");
   machine->Reinit();

   // Load binary
   machine->LoadBinInt(binary_to_load);

   // Set breakpoints : To OK, KO, finisehd
   machine->AddBreakpoint(addr_ok);  // KO
   machine->AddBreakpoint(addr_ko);  // Error at the end

   bool finished = false;
   while (!finished)
   {
      machine->RunTimeSlice(false); // Run debug
                                    // Check next break : OK = continue
      if (machine->GetProc()->GetPC() == addr_ko)
      {
         finished = true; FAIL() << "Error at the end !"; break;
      }
      else if (machine->GetProc()->GetPC() == addr_ok)
      {
         finished = true; SUCCEED();
      }
   }
}*/

/////////////////////////////////////////////////////////////
// Head load timings
//
// The FDC is driven alone, one Tick = 2 us (one MFM impulse). References :
// - uPD765 datasheet : HUT in 16 ms steps at 8 MHz ; the CPC clocks it at 4 MHz, every time is doubled ;
// - 64nops, "A la decouverte du FDC" (episodes 2 and 3), measured on a CPC : a command waits 1800 to 3800 NOPs
//   before its execution, only 90 to 100 NOPs when it follows the previous one by less than 28000 to 31000 NOPs.
namespace
{
class FdcBench
{
public:
   FdcBench(unsigned char hut = 1)
   {
      fdc_.Init(&types_);
      fdc_.Reset();
      fdc_.LoadDisk(0, TestWorkspace::Fixture("./res/DSK/Bad Cat (UK) (Face A) (1987) [Original] (Weak Sectors) (GAPS).dsk").c_str(), false);
      fdc_.Out(0xFA7E, 1);    // motor on
      Run(600000);
      Command({ 0x03, (unsigned char)(0xA0 | hut), 0x03 });    // Specify, as AMSDOS
      Command({ 0x07, 0x00 });                                  // Recalibrate
      Run(200000);
      Command({ 0x08 });                                        // Sense interrupt status
      ReadResults();
   }

   void Tick() { fdc_.Tick(); ticks_++; }
   void Run(unsigned int ticks) { for (unsigned int i = 0; i < ticks; i++) Tick(); }
   unsigned char Status() { return fdc_.In(0xFB7E); }

   void Command(std::initializer_list<unsigned char> bytes)
   {
      for (unsigned char b : bytes)
      {
         WaitStatus(0xC0, 0x80);
         fdc_.Out(0xFB7F, b);
         Tick();
      }
   }

   // Ticks until (status & mask) == value
   unsigned int WaitStatus(unsigned char mask, unsigned char value)
   {
      unsigned int ticks = 0;
      while ((Status() & mask) != value && ticks < 1000000) { Tick(); ticks++; }
      return ticks;
   }

   void ReadResults()
   {
      for (unsigned int guard = 0; guard < 1000000; guard++)
      {
         const unsigned char s = Status();
         if ((s & 0xD0) == 0xD0) fdc_.In(0xFB7F);
         else if ((s & 0x90) == 0x80) return;
         Tick();
      }
      ADD_FAILURE() << "no end of the result phase";
   }

   // Read ID : ticks from its last byte to the start of the execution (EXM)
   unsigned int ReadIdStart()
   {
      Command({ 0x4A, 0x00 });
      const unsigned int ticks = WaitStatus(0x20, 0x20);
      ReadResults();
      return ticks;
   }

   unsigned int ticks_ = 0;    // since the start
   DskTypeManager types_;
   FDC fdc_;
};
}

// acid fdctest (Kevin Thacker, disquettes_test/ACID/disc_fdctest3) empties the interrupts until SENSE INTERRUPT STATUS
// gives #80 : without a pending interrupt the command is invalid and ST0 is exactly #80, also when the drive is not ready
TEST(FDC_SenseInterrupt, WithoutInterruptGivesExactly80)
{
   FdcBench bench;
   bench.Command({ 0x4A, 0x00 });    // Read ID : a read command, then the motor off
   bench.ReadResults();
   bench.fdc_.Out(0xFA7E, 0);
   bench.Run(3000000);
   unsigned char st0 = 0;
   for (int i = 0; i < 5; i++)
   {
      bench.Command({ 0x08 });
      bench.WaitStatus(0xC0, 0xC0);
      st0 = bench.fdc_.In(0xFB7F);
      bench.ReadResults();
   }
   EXPECT_EQ(0x80, st0);
}

// acid fdctest, "scan equal (sector not found)" : the FDC never went from the write direction to the result phase
TEST(FDC_Scan, SectorNotFoundReachesTheResultPhase)
{
   FdcBench bench;
   bench.Command({ 0x51, 0x00, 0x00, 0x00, 0x7F, 0x02, 0x7F, 0x2A, 0x01 });
   bench.WaitStatus(0xC0, 0xC0);
   ASSERT_EQ(0xC0, bench.Status() & 0xC0);
   EXPECT_EQ(0x40, bench.fdc_.In(0xFB7F));    // ST0 : abnormal end
   bench.fdc_.Tick();
   bench.WaitStatus(0xC0, 0xC0);
   EXPECT_EQ(0x04, bench.fdc_.In(0xFB7F));    // ST1 : no data
   bench.ReadResults();
}

TEST(FDC_HeadLoad, ReadIdWithTheHeadUnloadedWaitsTwoToFourMilliseconds)
{
   FdcBench bench;
   unsigned int shortest = 0xFFFFFFFF, longest = 0;
   for (unsigned int i = 0; i < 8; i++)
   {
      bench.Run(50000 + i * 137);    // 100 ms : the head is unloaded
      const unsigned int ticks = bench.ReadIdStart();
      SCOPED_TRACE(testing::Message() << "read id " << i);
      EXPECT_GE(ticks, 900u);        // 1.8 ms : a timer event of the command phase counts
      EXPECT_LE(ticks, 2048u);       // two periods of the timer, 2.048 ms each
      shortest = std::min(shortest, ticks);
      longest = std::max(longest, ticks);
   }
   // The phase of the internal timer is free : the wait varies
   EXPECT_GT(longest - shortest, 400u);
}

TEST(FDC_HeadLoad, ChainedReadIdStartsAfterAboutOneHundredMicroseconds)
{
   FdcBench bench;
   bench.ReadIdStart();
   const unsigned int ticks = bench.ReadIdStart();
   EXPECT_GE(ticks, 45u);   // 90 us
   EXPECT_LE(ticks, 50u);   // 100 us
}

TEST(FDC_HeadLoad, HeadUnloadsThirtyTwoMillisecondsAfterTheExecution)
{
   FdcBench bench;   // HUT = 1 : 16 ms at 8 MHz, 32 ms at 4 MHz
   bench.ReadIdStart();
   bench.Run(14000);                      // 28 ms : still loaded
   EXPECT_LE(bench.ReadIdStart(), 50u);
   bench.Run(16500);                      // 33 ms : unloaded
   EXPECT_GE(bench.ReadIdStart(), 1000u);
}

TEST(FDC_HeadLoad, HeadUnloadTimeComesFromSpecify)
{
   FdcBench bench(2);   // HUT = 2 : 64 ms
   bench.ReadIdStart();
   bench.Run(20000);                      // 40 ms : still loaded
   EXPECT_LE(bench.ReadIdStart(), 50u);
}

TEST(FDC_HeadLoad, StatusIsBusyThenExecutionThenDirection)
{
   FdcBench bench;
   bench.Run(50000);
   bench.Command({ 0x4A, 0x00 });
   bench.Run(500);                                  // during the head load
   EXPECT_EQ(0x10, bench.Status());
   bench.WaitStatus(0x20, 0x20);
   EXPECT_EQ(0x30, bench.Status());                 // EXM first
   bench.Run(1);
   EXPECT_EQ(0x70, bench.Status());                 // then DIO, until the ID is found
   bench.ReadResults();
}

// A disk saved as "name.dsk" is written to that name, not "name.dsk.DSK" (the extension is compared
// whatever its case)
TEST(FDC_SaveDisk, KeepsAnExtensionWrittenInLowerCase)
{
   FdcBench bench;
   const std::filesystem::path dir = std::filesystem::temp_directory_path() / "cpccore_savedisk_test";
   std::filesystem::create_directories(dir);
   const std::filesystem::path lower = dir / "saved.dsk";
   const std::filesystem::path none = dir / "saved_no_extension";
   std::filesystem::remove(lower);
   std::filesystem::remove(dir / "saved.dsk.DSK");
   std::filesystem::remove(dir / "saved_no_extension.DSK");
   FormatTypeEDSK edsk;
   bench.fdc_.WriteDiskAs(0, lower.string().c_str(), &edsk);
   bench.fdc_.WriteDiskAs(0, none.string().c_str(), &edsk);
   EXPECT_TRUE(std::filesystem::exists(lower));
   EXPECT_FALSE(std::filesystem::exists(dir / "saved.dsk.DSK"));
   EXPECT_TRUE(std::filesystem::exists(dir / "saved_no_extension.DSK"));
   std::filesystem::remove_all(dir);
}

namespace
{
// Read Data of the sector &41 of the track 0, the data and the result bytes read as soon as the status
// allows it (every tick) ; returns the result bytes.
std::vector<unsigned char> ReadDataResultsAtOnce(FdcBench& bench)
{
   bench.Command({ 0x46, 0x00, 0x00, 0x00, 0x41, 0x02, 0x41, 0x2A, 0xFF });
   std::vector<unsigned char> results;
   for (unsigned int g = 0; g < 3000000; g++)
   {
      const unsigned char st = bench.Status();
      if ((st & 0xF0) == 0xF0) bench.fdc_.In(0xFB7F);                         // data
      else if ((st & 0xF0) == 0xD0) results.push_back(bench.fdc_.In(0xFB7F)); // result
      else if (!results.empty() && (st & 0x10) == 0) break;                   // end of the command
      bench.fdc_.Tick();
   }
   return results;
}
}

// The result phase of a read gives its 7 bytes once, even read on the first tick it is offered
TEST(FDC_Result, ReadDataGivesSevenResultBytesReadAtOnce)
{
   FdcBench bench;
   const std::vector<unsigned char> r = ReadDataResultsAtOnce(bench);
   ASSERT_EQ(7u, r.size());
   EXPECT_EQ(0x40, r[0] & 0xC0);   // ST0 : abnormal termination (no TC on the CPC)
   EXPECT_EQ(0x80, r[1]);          // ST1 : end of cylinder
   EXPECT_EQ(0x41, r[5]);          // R
   EXPECT_EQ(0x02, r[6]);          // N
}

namespace
{
// Read Data of the sector &41 of the track 0, each data byte read 'delay' ticks (2 us) after it is
// offered ; returns ST1, and ST2 and the number of bytes read when asked.
unsigned char St1WhenServedAfter(unsigned int delay, unsigned char* st2 = nullptr, unsigned int* bytes = nullptr)
{
   FdcBench bench;
   bench.Command({ 0x46, 0x00, 0x00, 0x00, 0x41, 0x02, 0x41, 0x2A, 0xFF });
   std::vector<unsigned char> results;
   unsigned int waiting = 0;
   for (unsigned int g = 0; g < 3000000; g++)
   {
      const unsigned char st = bench.Status();
      if ((st & 0xF0) == 0xF0)
      {
         if (++waiting > delay) { bench.fdc_.In(0xFB7F); waiting = 0; if (bytes) ++*bytes; }
      }
      else if ((st & 0xF0) == 0xD0) results.push_back(bench.fdc_.In(0xFB7F));
      else if (!results.empty() && (st & 0x10) == 0) break;
      bench.fdc_.Tick();
   }
   if (st2) *st2 = results.size() > 2 ? results[2] : 0xFF;
   return results.size() > 1 ? results[1] : 0xFF;
}
}

// The datasheet asks for a read within 13 us at 8 MHz (26 us on the CPC, 64nops) : that is the safe time. A byte read
// later is still in time up to the next byte (32 us) ; past it, the next byte is dropped and the sector ends with a
// data CRC error (DE + DD) ; one cell later (34 us), OR (FDC.cpp, kDataServiceTicks ; FDCTEMPS, real 6128 : a CPU loop
// reading a byte every 33 / 34 us gives &20 &20, every 35 us or more &10 &00).
TEST(FDC_Overrun, ADataByteReadLateDropsTheNextOneThenOverruns)
{
   unsigned char st2 = 0;
   unsigned int bytes = 0;
   EXPECT_EQ(0x80, St1WhenServedAfter(13, &st2, &bytes));   // 26 us : in time
   EXPECT_EQ(0x00, st2);
   EXPECT_EQ(512u, bytes);
   bytes = 0;
   EXPECT_EQ(0x80, St1WhenServedAfter(15, &st2, &bytes));   // 30 us : still in time
   EXPECT_EQ(0x00, st2);
   EXPECT_EQ(512u, bytes);
   bytes = 0;
   EXPECT_EQ(0x20, St1WhenServedAfter(16, &st2, &bytes));   // 32 us : about one byte in two dropped, DE
   EXPECT_EQ(0x20, st2);                                      // DD
   EXPECT_GT(bytes, 250u);
   EXPECT_LT(bytes, 300u);
   EXPECT_EQ(0x10, St1WhenServedAfter(17, &st2));           // 34 us : OR, the data CRC is not checked
   EXPECT_EQ(0x00, st2);
}

namespace
{
// FORMAT of the current track with 'sc' sectors of size 'n' : IDs C = &14, H = 0, R = &C1.., N = n ; returns the result
std::vector<unsigned char> Format(FdcBench& bench, unsigned char n, unsigned char sc)
{
   bench.Command({ 0x4D, 0x00, n, sc, 0x2A, 0xE5 });
   std::vector<unsigned char> ids;
   for (unsigned char k = 0; k < sc; k++) ids.insert(ids.end(), { 0x14, 0x00, (unsigned char)(0xC1 + k), n });
   size_t next = 0;
   std::vector<unsigned char> results;
   for (unsigned int g = 0; g < 3000000; g++)
   {
      const unsigned char st = bench.Status();
      if ((st & 0xF0) == 0xB0 && next < ids.size()) bench.fdc_.Out(0xFB7F, ids[next++]);   // execution, CPU -> FDC
      else if ((st & 0xF0) == 0xD0) results.push_back(bench.fdc_.In(0xFB7F));             // result
      else if (!results.empty() && (st & 0x10) == 0) break;
      bench.fdc_.Tick();
   }
   return results;
}

std::vector<unsigned char> ReadId(FdcBench& bench)
{
   bench.Command({ 0x4A, 0x00 });
   std::vector<unsigned char> results;
   for (unsigned int g = 0; g < 3000000; g++)
   {
      const unsigned char st = bench.Status();
      if ((st & 0xF0) == 0xD0) results.push_back(bench.fdc_.In(0xFB7F));
      else if (!results.empty() && (st & 0x10) == 0) break;
      bench.fdc_.Tick();
   }
   return results;
}
}

// FORMAT on a real CPC (disquettes de test FDCRES, 2026-11-19) : result C = the C of the IDs, H = 2^N, R = the number of
// sectors, N = N ; the GAP 4B goes up to the index, a READ ID after it finds the first new sector with the new N (the old
// sectors of a longer track are gone).
TEST(FDC_Format, ResultAndReadIdFollowTheNewFormat)
{
   FdcBench bench;
   bench.Command({ 0x0F, 0x00, 0x14 });   // Seek track 20
   bench.Run(300000);
   bench.Command({ 0x08 });
   bench.ReadResults();
   struct Case { unsigned char n, sc; };
   for (const Case c : { Case{ 1, 4 }, Case{ 3, 2 }, Case{ 2, 9 } })
   {
      SCOPED_TRACE(testing::Message() << "N = " << (int)c.n << ", SC = " << (int)c.sc);
      const std::vector<unsigned char> f = Format(bench, c.n, c.sc);
      ASSERT_EQ(7u, f.size());
      EXPECT_EQ(0x14, f[3]);
      EXPECT_EQ(1 << c.n, f[4]);
      EXPECT_EQ(c.sc, f[5]);
      EXPECT_EQ(c.n, f[6]);
      const std::vector<unsigned char> id = ReadId(bench);
      ASSERT_EQ(7u, id.size());
      EXPECT_EQ(0xC1, id[5]);
      EXPECT_EQ(c.n, id[6]);
   }
}

namespace
{
// FORMAT of the current track with the IDs given (4 bytes a sector) ; returns the result
std::vector<unsigned char> FormatIds(FdcBench& bench, unsigned char n, unsigned char gpl, const std::vector<unsigned char>& ids)
{
   bench.Command({ 0x4D, 0x00, n, (unsigned char)(ids.size() / 4), gpl, 0xE5 });
   size_t next = 0;
   std::vector<unsigned char> results;
   for (unsigned int g = 0; g < 3000000; g++)
   {
      const unsigned char st = bench.Status();
      if ((st & 0xF0) == 0xB0 && next < ids.size()) bench.fdc_.Out(0xFB7F, ids[next++]);
      else if ((st & 0xF0) == 0xD0) results.push_back(bench.fdc_.In(0xFB7F));
      else if (!results.empty() && (st & 0x10) == 0) break;
      bench.fdc_.Tick();
   }
   return results;
}

// READ TRACK of the current track ; the data and the results read at once
std::vector<unsigned char> ReadTrack(FdcBench& bench, unsigned char n, unsigned char eot, std::vector<unsigned char>& results)
{
   bench.Command({ 0x42, 0x00, 0x00, 0x00, 0x01, n, eot, 0x2A, 0xFF });
   std::vector<unsigned char> data;
   for (unsigned int g = 0; g < 6000000; g++)
   {
      const unsigned char st = bench.Status();
      if ((st & 0xF0) == 0xF0) data.push_back(bench.fdc_.In(0xFB7F));
      else if ((st & 0xF0) == 0xD0) results.push_back(bench.fdc_.In(0xFB7F));
      else if (!results.empty() && (st & 0x10) == 0) break;
      bench.fdc_.Tick();
   }
   return data;
}

void SeekTrack20(FdcBench& bench)
{
   bench.Command({ 0x0F, 0x00, 0x14 });
   bench.Run(300000);
   bench.Command({ 0x08 });
   bench.ReadResults();
}
}

// acid fdctest, "format (all GPL)" : a FORMAT with GPL = 0 never ended (the GAP 3 counter wrapped). It ends now, the GAP 3
// read back by READ TRACK is the GPL given (256 bytes for 0, PROVISIONAL)
TEST(FDC_Format, AnyGplEndsAndGivesTheGap3)
{
   FdcBench bench;
   SeekTrack20(bench);
   for (unsigned int gpl : { 0x52, 0x00, 0x01, 0x10 })
   {
      SCOPED_TRACE(testing::Message() << "GPL = " << gpl);
      ASSERT_EQ(7u, FormatIds(bench, 2, (unsigned char)gpl, { 0x14, 0, 1, 2, 0x14, 0, 2, 2 }).size());
      std::vector<unsigned char> results;
      const std::vector<unsigned char> data = ReadTrack(bench, 3, 1, results);
      ASSERT_EQ(0x400u, data.size());
      unsigned int gap3 = 0;
      for (size_t i = 0x202; i < data.size() && data[i] == 0x4E; i++) gap3++;
      EXPECT_EQ(gpl == 0 ? 256u : gpl, gap3);
   }
}

// acid fdctest, "format (not ready)" : without a disk, C H R N are the ones of a FORMAT done (track, 2^N, SC, N)
TEST(FDC_Format, NotReadyGivesTheTrackTwoPowerNAndSc)
{
   FdcBench bench;
   SeekTrack20(bench);
   bench.fdc_.Out(0xFA7E, 0);   // motor off, as the acid test
   bench.Run(600000);
   const std::vector<unsigned char> f = FormatIds(bench, 2, 0x52, { 0, 0, 0x41, 2 });
   ASSERT_EQ(7u, f.size());
   EXPECT_EQ(0x08, f[0] & 0x08);   // not ready
   EXPECT_EQ(0x14, f[3]);
   EXPECT_EQ(0x04, f[4]);
   EXPECT_EQ(0x01, f[5]);
   EXPECT_EQ(0x02, f[6]);
}

// acid fdctest, "format (ss)" : on a single sided drive, ST0 gives the head of the command (READ ID with HD = 1 : #04),
// though the side read stays 0
TEST(FDC_ReadId, St0GivesTheHeadOfTheCommandOnASingleSidedDisk)
{
   FdcBench bench;
   bench.Command({ 0x4A, 0x04 });
   std::vector<unsigned char> results;
   for (unsigned int g = 0; g < 3000000; g++)
   {
      const unsigned char st = bench.Status();
      if ((st & 0xF0) == 0xD0) results.push_back(bench.fdc_.In(0xFB7F));
      else if (!results.empty() && (st & 0x10) == 0) break;
      bench.fdc_.Tick();
   }
   ASSERT_EQ(7u, results.size());
   EXPECT_EQ(0x04, results[0] & 0x04);
   EXPECT_EQ(0x00, results[1]);   // the sector is found : the side read is 0
}

// uPD765 datasheet, acid fdctest "scan ... (cpu=ff, sector=pattern)" : a byte #FF from the CPU matches any byte of the
// sector, the three scans end with ST2 = #08 (scan hit)
TEST(FDC_Scan, CpuBytesFFMatchAnySector)
{
   for (unsigned char cmd : { 0x51, 0x59, 0x5D })
   {
      SCOPED_TRACE(testing::Message() << "command " << std::hex << (int)cmd);
      FdcBench bench;
      bench.Command({ cmd, 0x00, 0x00, 0x00, 0x41, 0x02, 0x41, 0x2A, 0x01 });
      std::vector<unsigned char> results;
      for (unsigned int g = 0; g < 3000000; g++)
      {
         const unsigned char st = bench.Status();
         if ((st & 0xF0) == 0xB0) bench.fdc_.Out(0xFB7F, 0xFF);
         else if ((st & 0xF0) == 0xD0) results.push_back(bench.fdc_.In(0xFB7F));
         else if (!results.empty() && (st & 0x10) == 0) break;
         bench.fdc_.Tick();
      }
      ASSERT_EQ(7u, results.size());
      EXPECT_EQ(0x08, results[2] & 0x0C);
   }
}


// A FORMAT whose IDs are not given in time ends in overrun : ST1 OR, with a result phase
TEST(FDC_Format, IdsNotGivenEndInOverrunWithAResultPhase)
{
   FdcBench bench;
   SeekTrack20(bench);
   bench.Command({ 0x4D, 0x00, 0x02, 0x02, 0x52, 0xE5 });
   std::vector<unsigned char> results;
   for (unsigned int g = 0; g < 3000000; g++)
   {
      const unsigned char st = bench.Status();
      if ((st & 0xF0) == 0xD0) results.push_back(bench.fdc_.In(0xFB7F));
      else if (!results.empty() && (st & 0x10) == 0) break;
      bench.fdc_.Tick();
   }
   ASSERT_EQ(7u, results.size());
   EXPECT_EQ(0x10, results[1] & 0x10);
}

/////////////////////////////////////////////////////////////
// Microcode of the uPD765, read on the die (https://github.com/dbalsom/uPD765, December 2026)
namespace
{
// Any command : gives 'cpu' to every byte asked for, returns the results, and the data read
std::vector<unsigned char> RunCommand(FdcBench& bench, std::initializer_list<unsigned char> command,
                                      unsigned char cpu = 0xE5, std::vector<unsigned char>* data = nullptr,
                                      unsigned int* asked = nullptr)
{
   bench.Command(command);
   std::vector<unsigned char> results;
   for (unsigned int g = 0; g < 4000000; g++)
   {
      const unsigned char st = bench.Status();
      if ((st & 0xF0) == 0xB0) { bench.fdc_.Out(0xFB7F, cpu); if (asked) ++*asked; }
      else if ((st & 0xF0) == 0xF0) { const unsigned char b = bench.fdc_.In(0xFB7F); if (data) data->push_back(b); }
      else if ((st & 0xC0) == 0xC0) results.push_back(bench.fdc_.In(0xFB7F));
      else if (!results.empty() && (st & 0x10) == 0) break;
      bench.Tick();
   }
   return results;
}

typedef std::vector<unsigned char> Bytes;

Bytes SenseInterrupt(FdcBench& bench) { return RunCommand(bench, { 0x08 }); }

// SENSE INTERRUPT until a seek ends ; ticks since the call
unsigned int WaitSeekEnd(FdcBench& bench, Bytes& result)
{
   const unsigned int start = bench.ticks_;
   while (bench.ticks_ - start < 1000000)
   {
      result = SenseInterrupt(bench);
      if (result.size() == 2) return bench.ticks_ - start;
   }
   return 0;
}
}

// 08B, 16F to 179, 1B2 : between two commands the FDC polls READY ; a change gives an interrupt with IC = 11. US1 is not
// connected on the CPC, the drive 2 answers as the drive 0
TEST(FDC_Microcode, AChangeOfReadyGivesAnInterruptForTheDrivesZeroAndTwo)
{
   FdcBench bench;
   for (int i = 0; i < 5; i++) SenseInterrupt(bench);
   EXPECT_EQ(Bytes({ 0x80 }), SenseInterrupt(bench));
   bench.fdc_.Out(0xFA7E, 0);
   bench.Run(600000);
   EXPECT_EQ(Bytes({ 0xC8, 0x00 }), SenseInterrupt(bench));
   EXPECT_EQ(Bytes({ 0xCA, 0x00 }), SenseInterrupt(bench));
   EXPECT_EQ(Bytes({ 0x80 }), SenseInterrupt(bench));
   bench.fdc_.Out(0xFA7E, 1);
   bench.Run(600000);
   EXPECT_EQ(Bytes({ 0xC0, 0x00 }), SenseInterrupt(bench));
   EXPECT_EQ(Bytes({ 0xC2, 0x00 }), SenseInterrupt(bench));
   EXPECT_EQ(Bytes({ 0x80 }), SenseInterrupt(bench));
}

// 17B, 14F : the drives seek together, each has its present cylinder
TEST(FDC_Microcode, TwoDrivesSeekAtTheSameTime)
{
   FdcBench bench;
   for (int i = 0; i < 5; i++) SenseInterrupt(bench);
   bench.Command({ 0x0F, 0x00, 0x05 });
   bench.Command({ 0x0F, 0x02, 0x03 });
   bench.Run(100);
   EXPECT_EQ(0x85, bench.Status());
   bench.Run(100000);
   EXPECT_EQ(Bytes({ 0x20, 0x05 }), SenseInterrupt(bench));
   EXPECT_EQ(0x84, bench.Status() & 0x8F);
   EXPECT_EQ(Bytes({ 0x22, 0x03 }), SenseInterrupt(bench));
   EXPECT_EQ(0x80, bench.Status());
}

// 012, 14F : the steps follow the free running timer (2.048 ms) : the first one waits for its next event, 0 to 2.048 ms
// after the command, then (16 - SRT) events a step, the last one included
TEST(FDC_Microcode, ASeekLastsItsStepsPlusTheWaitForTheTimer)
{
   FdcBench bench;   // SRT = A : 6 events
   for (int i = 0; i < 5; i++) SenseInterrupt(bench);
   unsigned int shortest = 0xFFFFFFFF, longest = 0;
   for (unsigned int i = 0; i < 12; i++)
   {
      bench.Run(1000 + i * 171);
      const unsigned char target = (i & 1) ? 0 : 3;
      bench.Command({ 0x0F, 0x00, target });
      Bytes r;
      const unsigned int ticks = WaitSeekEnd(bench, r);
      EXPECT_EQ(Bytes({ 0x20, target }), r);
      EXPECT_GE(ticks, 3 * 6 * 1024u);
      EXPECT_LE(ticks, (3 * 6 + 1) * 1024u + 200);
      shortest = std::min(shortest, ticks);
      longest = std::max(longest, ticks);
   }
   EXPECT_GT(longest - shortest, 400u);
}

// Basun (runs on a real CPC) : a SEEK of one track just after the motor is stopped ends normally, READY lasts long enough.
// Later the drive is not ready : NR, the head does not move
TEST(FDC_Microcode, ASeekJustAfterTheMotorStopsEndsNormally)
{
   FdcBench bench;
   for (int i = 0; i < 5; i++) SenseInterrupt(bench);
   bench.fdc_.Out(0xFA7E, 0);
   bench.Run(20);
   bench.Command({ 0x0F, 0x00, 0x01 });
   Bytes r;
   WaitSeekEnd(bench, r);
   EXPECT_EQ(Bytes({ 0x20, 0x01 }), r);
   bench.Run(600000);
   bench.Command({ 0x0F, 0x00, 0x02 });
   bench.Run(20000);
   EXPECT_EQ(Bytes({ 0x68, 0x01 }), SenseInterrupt(bench));
}

// 181 : a SEEK that moves the head unloads it, one to the present cylinder does not
TEST(FDC_Microcode, ASeekUnloadsTheHead)
{
   FdcBench bench;
   bench.ReadIdStart();
   EXPECT_LE(bench.ReadIdStart(), 50u);
   bench.Command({ 0x0F, 0x00, 0x01 });
   EXPECT_GE(bench.ReadIdStart(), 900u);
}

// 114 : the head load time is the HLT of SPECIFY
TEST(FDC_Microcode, TheHeadLoadTimeComesFromSpecify)
{
   FdcBench bench;
   bench.Command({ 0x03, 0xA1, 0x0B });   // HLT = 5 : 10 events
   bench.Run(50000);
   const unsigned int ticks = bench.ReadIdStart();
   EXPECT_GE(ticks, 9 * 1024u - 100);
   EXPECT_LE(ticks, 10 * 1024u + 100);
}

// 021 : SENSE DRIVE STATUS answers for the drive it is given, not for the last one used
TEST(FDC_Microcode, SenseDriveStatusAnswersForItsOwnDrive)
{
   FdcBench bench;
   EXPECT_EQ(0x30, RunCommand(bench, { 0x04, 0x00 })[0] & 0x37);
   EXPECT_EQ(0x01, RunCommand(bench, { 0x04, 0x01 })[0] & 0x27);   // no disk in B : not ready
   EXPECT_EQ(0x36, RunCommand(bench, { 0x04, 0x06 })[0] & 0x37);   // drive 2 : the drive 0
}

// 102 : a drive not ready gives ST0 = &48 with the drive and the head, ST1 = ST2 = 0, C H R N as given
TEST(FDC_Microcode, ADriveNotReadyGivesTheParametersBack)
{
   FdcBench bench;
   EXPECT_EQ(Bytes({ 0x49, 0, 0, 1, 2, 3, 4 }), RunCommand(bench, { 0x46, 0x01, 1, 2, 3, 4, 5, 0x2A, 0xFF }));
   EXPECT_EQ(Bytes({ 0x49, 0, 0, 1, 2, 3, 4 }), RunCommand(bench, { 0x45, 0x01, 1, 2, 3, 4, 5, 0x2A, 0xFF }));
}

// 0F6 to 0FD : write protected, WRITE and FORMAT end at once with ST0 = &40, ST1 = NW
TEST(FDC_Microcode, AWriteProtectedDiskIsNotWritten)
{
   FdcBench bench;
   bench.fdc_.SetWriteProtection(true, 0);
   unsigned int asked = 0;
   EXPECT_EQ(Bytes({ 0x40, 0x02, 0, 0, 0, 0x41, 2 }),
             RunCommand(bench, { 0x45, 0, 0, 0, 0x41, 2, 0x42, 0x2A, 0xFF }, 0x55, nullptr, &asked));
   const Bytes f = RunCommand(bench, { 0x4D, 0, 2, 9, 0x2A, 0xE5 }, 0x55, nullptr, &asked);
   ASSERT_EQ(7u, f.size());
   EXPECT_EQ(0x40, f[0]);
   EXPECT_EQ(0x02, f[1]);
   EXPECT_EQ(0u, asked);
}

// 29D to 2A1 : C = &FF gives BC alone, another C gives WC ; WRITE as READ
TEST(FDC_Microcode, WrongAndBadCylinderAreExclusive)
{
   FdcBench bench;
   SeekTrack20(bench);
   for (unsigned char cmd : { 0x46, 0x45 })
   {
      SCOPED_TRACE(testing::Message() << "command " << std::hex << (int)cmd);
      ASSERT_EQ(7u, FormatIds(bench, 2, 0x52, { 0xFF, 0, 1, 2 }).size());
      Bytes r = RunCommand(bench, { cmd, 0, 0x14, 0, 1, 2, 1, 0x2A, 0xFF });
      EXPECT_EQ(Bytes({ 0x40, 0x04, 0x02 }), Bytes(r.begin(), r.begin() + 3));
      ASSERT_EQ(7u, FormatIds(bench, 2, 0x52, { 0x15, 0, 1, 2 }).size());
      r = RunCommand(bench, { cmd, 0, 0x14, 0, 1, 2, 1, 0x2A, 0xFF });
      EXPECT_EQ(Bytes({ 0x40, 0x04, 0x10 }), Bytes(r.begin(), r.begin() + 3));
   }
}

// 294 to 2B0, 2CA, 2EB : a deleted sector met by READ DATA is read and ends the command normally (CM) ; with SK it is passed
// over, the next one is read
TEST(FDC_Microcode, DeletedSectors)
{
   FdcBench bench;
   SeekTrack20(bench);
   ASSERT_EQ(7u, FormatIds(bench, 2, 0x52, { 0x14, 0, 1, 2, 0x14, 0, 2, 2, 0x14, 0, 3, 2 }).size());
   EXPECT_EQ(Bytes({ 0x40, 0x80, 0, 0x14, 0, 2, 2 }), RunCommand(bench, { 0x49, 0, 0x14, 0, 2, 2, 2, 0x2A, 0xFF }, 0x77));
   Bytes data;
   EXPECT_EQ(Bytes({ 0x00, 0x00, 0x40, 0x14, 0, 2, 2 }), RunCommand(bench, { 0x46, 0, 0x14, 0, 1, 2, 3, 0x2A, 0xFF }, 0, &data));
   EXPECT_EQ(1024u, data.size());
   data.clear();
   EXPECT_EQ(Bytes({ 0x40, 0x80, 0x40, 0x14, 0, 3, 2 }), RunCommand(bench, { 0x66, 0, 0x14, 0, 1, 2, 3, 0x2A, 0xFF }, 0, &data));
   EXPECT_EQ(1024u, data.size());
   EXPECT_EQ(0, std::count(data.begin(), data.end(), 0x77));
   // The sector after the one passed over is not there : ND
   ASSERT_EQ(7u, FormatIds(bench, 2, 0x52, { 0x14, 0, 2, 2 }).size());
   RunCommand(bench, { 0x49, 0, 0x14, 0, 2, 2, 2, 0x2A, 0xFF });
   EXPECT_EQ(Bytes({ 0x40, 0x04, 0x40, 0x14, 0, 3, 2 }), RunCommand(bench, { 0x66, 0, 0x14, 0, 2, 2, 4, 0x2A, 0xFF }));
}

// 2D2 : between two sectors GPL bytes go by unseen. With a GPL longer than the GAP 3 the next ID is missed on the first turn
TEST(FDC_Microcode, GplIsPassedOverBetweenTwoSectors)
{
   FdcBench bench;
   SeekTrack20(bench);
   ASSERT_EQ(7u, FormatIds(bench, 2, 0x52, { 0x14, 0, 1, 2, 0x14, 0, 2, 2 }).size());
   unsigned int ticks[2] = { 0, 0 };
   const unsigned char gpl[2] = { 0x2A, 0x70 };
   for (int i = 0; i < 2; i++)
   {
      bench.Command({ 0x46, 0, 0x14, 0, 1, 2, 2, gpl[i], 0xFF });
      unsigned int bytes = 0;
      while (bytes < 1024 && ticks[i] < 1000000)
      {
         if ((bench.Status() & 0xF0) == 0xF0) { bench.fdc_.In(0xFB7F); ++bytes; }
         bench.fdc_.Tick();
         if (bytes >= 512) ++ticks[i];
      }
      EXPECT_EQ(1024u, bytes);
      bench.ReadResults();
   }
   EXPECT_LT(ticks[0], 20000u);
   EXPECT_GT(ticks[1], 100000u);   // one turn later
}

// 3C4, 23B, 3CF : N = 0, DTL = 0 : WRITE asks for no byte
TEST(FDC_Microcode, WriteWithNZeroAndDtlZeroAsksForNoByte)
{
   FdcBench bench;
   SeekTrack20(bench);
   ASSERT_EQ(7u, FormatIds(bench, 0, 0x52, { 0x14, 0, 1, 0 }).size());
   for (unsigned char dtl : { 0x00, 0x01, 0x40 })
   {
      unsigned int asked = 0;
      EXPECT_EQ(0x80, RunCommand(bench, { 0x45, 0, 0x14, 0, 1, 0, 1, 0x2A, dtl }, 0x55, nullptr, &asked)[1]);
      EXPECT_EQ(dtl, asked);
   }
}

// 328 to 335 : a SCAN ends on the first sector that meets its condition, SH if equal ; otherwise SN after the last sector.
// Both are normal ends
TEST(FDC_Microcode, AScanEndsOnTheFirstSectorThatMatches)
{
   FdcBench bench;
   SeekTrack20(bench);
   ASSERT_EQ(7u, FormatIds(bench, 2, 0x52, { 0x14, 0, 1, 2, 0x14, 0, 2, 2, 0x14, 0, 3, 2 }).size());
   RunCommand(bench, { 0x45, 0, 0x14, 0, 2, 2, 2, 0x2A, 0xFF }, 0x20);
   EXPECT_EQ(Bytes({ 0x00, 0x00, 0x08, 0x14, 0, 2, 2 }), RunCommand(bench, { 0x51, 0, 0x14, 0, 1, 2, 3, 0x2A, 1 }, 0x20));
   EXPECT_EQ(Bytes({ 0x00, 0x00, 0x00, 0x14, 0, 2, 2 }), RunCommand(bench, { 0x59, 0, 0x14, 0, 1, 2, 3, 0x2A, 1 }, 0x21));
   EXPECT_EQ(Bytes({ 0x00, 0x00, 0x04, 0x14, 0, 3, 2 }), RunCommand(bench, { 0x51, 0, 0x14, 0, 1, 2, 3, 0x2A, 2 }, 0x20));
}

// 398, 3A5 to 3AD : READ TRACK counts the sectors from 1 up to EOT, whatever R ; ND if an ID is not the one expected
TEST(FDC_Microcode, ReadTrackCountsFromOne)
{
   FdcBench bench;
   SeekTrack20(bench);
   ASSERT_EQ(7u, FormatIds(bench, 1, 0x52, { 0x14, 0, 1, 1, 0x14, 0, 2, 1 }).size());
   Bytes data;
   EXPECT_EQ(Bytes({ 0x40, 0x80, 0x00, 0x14, 0, 2, 1 }), RunCommand(bench, { 0x42, 0, 0x14, 0, 9, 1, 2, 0x2A, 0xFF }, 0, &data));
   EXPECT_EQ(512u, data.size());
   ASSERT_EQ(7u, FormatIds(bench, 1, 0x52, { 0x14, 0, 0xC1, 1, 0x14, 0, 0xC2, 1 }).size());
   EXPECT_EQ(Bytes({ 0x40, 0x84, 0x00, 0x14, 0, 2, 1 }), RunCommand(bench, { 0x42, 0, 0x14, 0, 0xC1, 1, 2, 0x2A, 0xFF }));
}

// 1AD to 1B1 : no ID address mark in two turns gives MA, for WRITE too
TEST(FDC_Microcode, ATrackWithoutIdGivesMissingAddressMark)
{
   FdcBench bench;
   bench.Command({ 0x0F, 0x00, 0x29 });   // past the last track of the image
   bench.Run(400000);
   SenseInterrupt(bench);
   for (unsigned char cmd : { 0x46, 0x45 })
      EXPECT_EQ(Bytes({ 0x40, 0x01, 0x00, 0x29, 0, 1, 2 }), RunCommand(bench, { cmd, 0, 0x29, 0, 1, 2, 1, 0x2A, 0xFF }));
}
