// Performance bench : fixed scenarios, timed, with a fingerprint of every frame and of the final machine.
// An optimisation must leave every fingerprint unchanged. Run with --gtest_also_run_disabled_tests.

#include <chrono>
#include <cstdio>
#include <cstdint>

#include "gtest/gtest.h"

#include "TestUtils.h"
#include "TestWorkspace.h"

namespace
{
struct Hash
{
   uint64_t h = 1469598103934665603ull;
   void Add(const void* data, size_t size)
   {
      const unsigned char* p = static_cast<const unsigned char*>(data);
      // 8 bytes at a time : the frame is 2.5 MB
      size_t i = 0;
      for (; i + 8 <= size; i += 8)
      {
         uint64_t w; memcpy(&w, p + i, 8);
         h = (h ^ w) * 1099511628211ull;
         h ^= h >> 29;
      }
      for (; i < size; ++i) h = (h ^ p[i]) * 1099511628211ull;
   }
   template<typename T> void AddValue(T v) { Add(&v, sizeof(v)); }
};

struct Bench
{
   DirectoriesImp dir; CDisplay display; Log log; SoundFactory sound; ConfigurationManager conf;
   EmulatorEngine* machine = nullptr;
   Hash frames;
   double seconds = 0;

   explicit Bench(const char* section)
   {
      machine = new EmulatorEngine();
      display.Init(false);
      display.Show(false);
      machine->SetDirectories(&dir);
      machine->SetLog(&log);
      machine->SetConfigurationManager(&conf);
      machine->Init(&display, &sound);
      machine->GetMem()->Initialisation();
      machine->LoadConfiguration(section, TestWorkspace::Fixture("./TestConf.ini").c_str());
      machine->Reinit();
      machine->SetFixedSpeed(true);
      machine->SetSpeedLimit(EmulatorEngine::E_FULL);
   }
   ~Bench() { delete machine; }

   // optimized : the run loop of the application (StartOptimizedPlus), not the debug one of the tests
   void Run(int slices, bool optimized = false)
   {
      for (int i = 0; i < slices; ++i)
      {
         const auto t0 = std::chrono::steady_clock::now();
         machine->RunTimeSlice(optimized);
         seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
         frames.Add(display.VideoRows(0), 1024 * 624 * sizeof(int));
      }
   }

   void Report(const char* name)
   {
      Hash state;
      state.Add(machine->GetMem()->GetRamBuffer(), 0x10000);
      Z80* z80 = machine->GetProc();
      state.AddValue(z80->pc_); state.AddValue(z80->sp_); state.AddValue(z80->af_.w);
      state.AddValue(z80->bc_.w); state.AddValue(z80->de_.w); state.AddValue(z80->hl_.w);
      state.AddValue(z80->t_); state.AddValue(z80->machine_cycle_);
      CRTC* crtc = machine->GetCRTC();
      state.AddValue(crtc->hcc_); state.AddValue(crtc->vcc_); state.AddValue(crtc->vlc_);
      state.AddValue(machine->GetTape()->GetTapePosition());
      printf("BENCH %-12s %8.3f s  frames %016llx  state %016llx\n", name, seconds,
             (unsigned long long)frames.h, (unsigned long long)state.h);
   }
};
}

TEST(PerfBench, DISABLED_Tape464)
{
   Bench b("464");
   b.machine->LoadTape(TestWorkspace::Fixture("./res/Tape/Thrust (UK) (1986) (v2) [Original] [TAPE].cdt").c_str());
   b.Run(100);
   b.machine->Paste("RUN\"\r");
   b.Run(20);
   b.machine->Paste(" ");
   b.Run(1500);
   b.Report("Tape464");
}

TEST(PerfBench, DISABLED_Disk6128)
{
   Bench b("6128");
   b.machine->LoadDisk(TestWorkspace::Fixture("./res/DSK/[CPC] Les 4 Saisons de Lecrit 6eme - 3eme (1989)(Generation 5)(Fr)(Face A)[RAW].raw").c_str(), 0, false);
   b.Run(100);
   b.machine->Paste("run\"s\r");
   b.Run(1500);
   b.Report("Disk6128");
}

TEST(PerfBench, DISABLED_CartPlus)
{
   Bench b("GX4000");
   ASSERT_EQ(0, b.machine->LoadCpr(TestWorkspace::Fixture("./res/CART/Eerie_Forest_(Logon_System_2017).cpr").c_str()));
   b.machine->Reinit();
   b.Run(1500);
   b.Report("CartPlus");
}

// Speed of the application loop : Eerie Forest (a demo that loops), 60 emulated seconds. FPS = emulated frames (50 Hz)
// per second of host time.
TEST(PerfBench, DISABLED_EerieFps)
{
   Bench b("GX4000");
   ASSERT_EQ(0, b.machine->LoadCpr(TestWorkspace::Fixture("./res/CART/Eerie_Forest_(Logon_System_2017).cpr").c_str()));
   b.machine->Reinit();
   b.Run(3000, true);
   b.Report("EerieFps");
   printf("FPS EerieFps %8.1f\n", 60.0 * 50.0 / b.seconds);
}

// Tape464 with no picture (SetVideoOutput(false)) : the state fingerprint must be the one of Tape464
TEST(PerfBench, DISABLED_Tape464NoVideo)
{
   Bench b("464");
   b.machine->SetVideoOutput(false);
   b.display.SetKeepRows(false);
   b.machine->LoadTape(TestWorkspace::Fixture("./res/Tape/Thrust (UK) (1986) (v2) [Original] [TAPE].cdt").c_str());
   b.Run(100);
   b.machine->Paste("RUN\"\r");
   b.Run(20);
   b.machine->Paste(" ");
   b.Run(1500);
   b.Report("Tape464NoV");
}

TEST(PerfBench, DISABLED_Disk6128NoVideo)
{
   Bench b("6128");
   b.machine->SetVideoOutput(false);
   b.display.SetKeepRows(false);
   b.machine->LoadDisk(TestWorkspace::Fixture("./res/DSK/[CPC] Les 4 Saisons de Lecrit 6eme - 3eme (1989)(Generation 5)(Fr)(Face A)[RAW].raw").c_str(), 0, false);
   b.Run(100);
   b.machine->Paste("run\"s\r");
   b.Run(1500);
   b.Report("Disk6128NoV");
}

TEST(PerfBench, DISABLED_CartPlusNoVideo)
{
   Bench b("GX4000");
   b.machine->SetVideoOutput(false);
   b.display.SetKeepRows(false);
   ASSERT_EQ(0, b.machine->LoadCpr(TestWorkspace::Fixture("./res/CART/Eerie_Forest_(Logon_System_2017).cpr").c_str()));
   b.machine->Reinit();
   b.Run(1500);
   b.Report("CartPlusNoV");
}
