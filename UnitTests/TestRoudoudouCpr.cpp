// Plus cartridges of Roudoudou (res/plus/roudoudou, with the photos of a real 6128 Plus) : each one starts on its
// own, without the firmware, and draws its results on the screen.

#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "gtest/gtest.h"

#include "TestUtils.h"
#include "TestWorkspace.h"

namespace
{
struct CartridgeRun
{
   DirectoriesImp dir; CDisplay display; Log log; SoundFactory sound; ConfigurationManager conf;
   EmulatorEngine* machine = nullptr;

   explicit CartridgeRun(const char* cartridge) : CartridgeRun(std::string("./res/plus/roudoudou/") + cartridge + ".cpr", 0) {}
   CartridgeRun(const std::string& path, int)
   {
      machine = new EmulatorEngine();
      display.Init(false);
      display.Show(false);
      machine->SetDirectories(&dir);
      machine->SetLog(&log);
      machine->SetConfigurationManager(&conf);
      machine->Init(&display, &sound);
      machine->GetMem()->Initialisation();
      machine->LoadConfiguration("6128PLUS", TestWorkspace::Fixture("./TestConf.ini").c_str());
      machine->Reinit();
      machine->SetFixedSpeed(true);
      loaded = machine->LoadCpr(TestWorkspace::Fixture(path).c_str()) == 0;
      machine->Reinit();
   }
   ~CartridgeRun() { delete machine; }

   void Run(int slices)
   {
      for (int i = 0; i < slices; ++i) machine->RunTimeSlice(true);
   }

   void Save(const std::filesystem::path& path)
   {
      display.TakeScreenshot(path.string().c_str());
      while (display.IsScreenshotTaken()) machine->RunTimeSlice(true);
   }

   bool loaded = false;
};
}

// Captures at several instants, to compare with the photos (test-work/roudoudou/<cartridge>_<slices>.png)
TEST(RoudoudouCpr, DISABLED_Captures)
{
   const std::filesystem::path out = TestWorkspace::WorkRoot() / "roudoudou";
   std::filesystem::create_directories(out);
   for (const char* cartridge : { "atboot", "dma", "split", "sprites", "stress" })
   {
      CartridgeRun run(cartridge);
      ASSERT_TRUE(run.loaded) << cartridge;
      int done = 0;
      for (int slices : { 50, 100, 200, 400, 800, 1600 })
      {
         run.Run(slices - done);
         done = slices;
         run.Save(out / (std::string(cartridge) + "_" + std::to_string(slices) + ".png"));
      }
   }
}

// atboot.cpr, "Testing Interrupt Mode" : after the reset (IM 0, never changed), 50 frames with EI. Its handlers
// write the mode they see at #02E8 : 1 from RST #38, 2 from the IM 2 table, nothing from the other landing places
// (DI : JP #01F4). The real 6128 Plus shows "IM 00" (photos/ws-20200511-162649.jpg) : the byte the Z80A executes in
// IM 0 is the one the ASIC drives during the acknowledge, #00 while it is locked (CSig::In), not RST #38.
TEST(RoudoudouCpr, AtbootInterruptModeZeroExecutesTheAsicByte)
{
   CartridgeRun run("atboot");
   ASSERT_TRUE(run.loaded);
   run.Run(200);
   EXPECT_EQ(0x00, run.machine->GetMem()->GetRamBuffer()[0x02E8]);
}

// split.cpr : splits of the screen address (SSA) with sprites and borders, as on the real 6128 Plus
// (photos/split_realcpc_IMG_20170802_194834.jpg, same brackets and bars on the same lines and columns ; checked
// by eye, the photo cannot be compared pixel by pixel). The reference is the Sugarbox picture.
TEST(RoudoudouCpr, SplitAsOnTheRealPlus)
{
   CartridgeRun run("split");
   ASSERT_TRUE(run.loaded);
   run.Run(200);
   ASSERT_TRUE(run.display.InitScreenshotDetection(TestWorkspace::Fixture("./res/plus/roudoudou/split.png").c_str()));
   bool found = false;
   for (int i = 0; i < 100 && !found; ++i)
   {
      run.machine->RunTimeSlice(true);
      found = run.display.IsScreenshotFound();
   }
   EXPECT_TRUE(found);
}

// RealCpc P31 (RealCpc/plusd.cpr) on Sugarbox : the values to compare with the photo of the real 6128 Plus
TEST(RoudoudouCpr, DISABLED_RealCpcP31)
{
   CartridgeRun run("./RealCpc/plusd.cpr", 0);
   ASSERT_TRUE(run.loaded);
   run.Run(9000);
   const std::filesystem::path out = TestWorkspace::WorkRoot() / "roudoudou";
   std::filesystem::create_directories(out);
   run.Save(out / "p31.png");
   const unsigned char* ram = run.machine->GetMem()->GetRamBuffer();
   auto r = [&](int c, int d) { return ram[0x9000 + 2 * (96 * c + d)] | (ram[0x9000 + 2 * (96 * c + d) + 1] << 8); };
   printf("R0(d=0) = %d\n", r(0, 0));
   for (int c = 1; c < 10; ++c)
   {
      printf("case %d : ", c);
      for (int d = 0; d < 96; ++d) printf("%d ", r(0, d) - r(c, d));
      printf("\n");
   }
}

// sprites.cpr, last three rows : sprite 0 (X magnification 4, 2, 1), its X register rewritten every 2 us during the
// line (0, 32, 64, 96, 144, 176, then 0). The ASIC compares X with the beam as it goes (Extra CPC Plus Hardware
// Information : "writing a different X ... will cause the sprite to be cut and appear at the new location when
// it's reached") : on the real 6128 Plus (photos/sprites.jpg) the x4 row is a red bar of about 230 pixels with six
// "1" (one per X ahead of the beam). It needs the Z80A on the microseconds of the real Plus : the PRI line of the
// cartridge (R2=49, R3=14 : the HSYNC pin of the ASIC falls on C0=0) raises one interrupt, at the HSYNC rise, not
// a second one at C0=0 (CRTC::ClockHSyncPin), which made the rewrites 9 us late, past the sprites.
TEST(RoudoudouCpr, SpritesFollowTheXRewrittenDuringTheLine)
{
   CartridgeRun run("sprites");
   ASSERT_TRUE(run.loaded);
   run.Run(800);
   // Longest red bar on a line, in pixels of mode 2 (gaps of at most 6 pixels : the "1" drawn in it) : 64 when only
   // the X = 0 copy is seen
   int longest = 0;
   for (int y = 0; y < 312; ++y)
   {
      const int* row = run.display.VideoRows(y);
      int first = -1, last = -1;
      for (int x = 0; x < 1024; ++x)
      {
         const unsigned int p = static_cast<unsigned int>(row[x]);
         const unsigned int b = (p >> 16) & 0xFF, g = (p >> 8) & 0xFF, r = p & 0xFF;   // BGR (CDisplay::ConvertRGB)
         if (r > 0xC0 && g < 0x40 && b < 0x40)
         {
            if (first < 0 || x - last > 7) first = x;
            last = x;
            if (last - first + 1 > longest) longest = last - first + 1;
         }
      }
   }
   EXPECT_GE(longest, 208);
   EXPECT_LE(longest, 240);
}

// RealCpc P38 (RealCpc/plusp38.cpr) on Sugarbox : the bands to compare with the photo of the real 6128 Plus, two
// frames in a row (they must be identical : the bands are timed from the interrupt, not from the VSYNC polling)
TEST(RoudoudouCpr, DISABLED_RealCpcP38)
{
   CartridgeRun run("./RealCpc/plusp38.cpr", 0);
   ASSERT_TRUE(run.loaded);
   run.Run(200);
   const std::filesystem::path out = TestWorkspace::WorkRoot() / "roudoudou";
   std::filesystem::create_directories(out);
   run.Save(out / "p38.png");
   run.Save(out / "p38b.png");
}

// RealCpc P39 / P40 (RealCpc/plusp39.cpr, plusp40.cpr) on Sugarbox : the white line of asic_after_lock next to a
// sprite ruler (and a screen ruler for P40) ; P41 (plusp41.cpr) : pen 0 dots, blue before the colour change, yellow after
TEST(RoudoudouCpr, DISABLED_RealCpcP39)
{
   CartridgeRun run("./RealCpc/plusp39.cpr", 0);
   ASSERT_TRUE(run.loaded);
   run.Run(200);
   const std::filesystem::path out = TestWorkspace::WorkRoot() / "roudoudou";
   std::filesystem::create_directories(out);
   run.Save(out / "p39.png");
   CartridgeRun run40("./RealCpc/plusp40.cpr", 0);
   ASSERT_TRUE(run40.loaded);
   run40.Run(200);
   run40.Save(out / "p40.png");
   CartridgeRun run41("./RealCpc/plusp41.cpr", 0);
   ASSERT_TRUE(run41.loaded);
   run41.Run(200);
   run41.Save(out / "p41.png");
}

// RealCpc P41 (RealCpc/plusp41.cpr, photo PXL_20261216_132356615.MP.jpg) : on the ASIC 40489, an ink written by OUT
// is taken on the Mode 2 pixel 5 of the block (9.2.2, schematics CRTC 3 / ASIC 40489). Pen 0 dots on X % 8 = k (5 groups, k = 3 to 7), blue
// before the change and yellow after, 6 around the start and 6 around the end of a 7 us window : the real 6128 Plus
// shows 3 3 4 4 4 yellow dots at the start, 3 3 2 2 2 at the end, one group after the other from the top.
TEST(RoudoudouCpr, RealCpcP41PenColourTakenOnPixelFive)
{
   CartridgeRun run("./RealCpc/plusp41.cpr", 0);
   ASSERT_TRUE(run.loaded);
   run.Run(200);
   const int width = 1024, height = 624;   // CDisplay framebuffer (UnitTests/Display.cpp)
   const int* screen = run.display.VideoRows(0);
   // Each framebuffer row with dots : its 12 dots, B (one bright channel) or Y (two), left to right
   std::vector<std::string> rows;
   for (int y = 0; y < height; ++y)
   {
      std::string dots;
      for (int x = 0; x < width; ++x)
      {
         const unsigned int v = static_cast<unsigned int>(screen[y * width + x]);
         const int bright = ((v & 0xFF) > 0x80) + (((v >> 8) & 0xFF) > 0x80) + (((v >> 16) & 0xFF) > 0x80);
         if (bright == 1) dots += 'B';
         else if (bright == 2) dots += 'Y';
      }
      if (dots.size() == 12 && (rows.empty() || rows.back() != dots)) rows.push_back(dots);
   }
   const std::vector<std::string> expected = { "BBBYYYYYYBBB", "BBYYYYYYBBBB" };
   EXPECT_EQ(expected, rows);
}

// RealCpc L3 (CRTC LAB, part 5) on the CRTC of a 6128 Plus, cartridge plusl3.cpr : R6 = 0 on the first line of the
// band, the 222 lines are border (yellow), no picture, no layer. Same as the photo of the real Plus
// (RealCpc/screenshots/PXL_20261223_145110911.jpg, 2026-12-23). The Sugarbox picture is the reference.
TEST(RealCpcPlus, L3BorderOnly)
{
   CartridgeRun run("./RealCpc/plusl3.cpr", 0);
   ASSERT_TRUE(run.loaded);
   run.Run(200);
   CommandSaveScreenshot shot(&run.display, "./res/plus/screesnhots/realcpc_plusl3.bmp", SCR_COMPARE);
   EXPECT_TRUE(shot.Action(run.machine));
}

// The RealCpc cartridges of the 6128 Plus, to compare with the photos (test-work/realcpc/<cartridge>.png)
TEST(RealCpcPlus, DISABLED_Captures)
{
   const std::filesystem::path out = TestWorkspace::WorkRoot() / "realcpc";
   std::filesystem::create_directories(out);
   for (const auto& [cartridge, slices] : std::vector<std::pair<std::string, int>>{
           { "plusc", 400 }, { "plusp42", 300 }, { "plusp43", 100 }, { "plusdma2", 200 }, { "plusl3", 200 }, { "plusd", 7500 } })
   {
      CartridgeRun run("./RealCpc/" + cartridge + ".cpr", 0);
      ASSERT_TRUE(run.loaded) << cartridge;
      run.Run(slices);
      run.Save(out / (cartridge + ".png"));
   }
}

// RealCpc, 6128 Plus (2026-12-23) : PRINT HEX$(INP(&F500)) at the BASIC, motor never on, reads DE four times : the
// cassette read line (port B bit 7) is at 1 when no tape drives it (PPI8255::ComposePortB, PROVISIONAL).
TEST(RealCpcPlus, PortBCassetteLineHighWithoutTape)
{
   CartridgeRun run("./RealCpc/plusl3.cpr", 0);
   ASSERT_TRUE(run.loaded);
   run.Run(5);
   EXPECT_EQ(0x80, run.machine->GetPPI()->ComposePortB() & 0x80);
}

// RealCpc P12 and P13 (plusc.cpr) and P42 (plusp42.cpr) : the pages of the real 6128 Plus (2026-12-23,
// RealCpc/screenshots/PXL_20261223_140151871.MP.jpg and PXL_20261223_145002332.MP.jpg), value for value. The
// Sugarbox pictures are the references.
TEST(RealCpcPlus, P12P13Page)
{
   CartridgeRun run("./RealCpc/plusc.cpr", 0);
   ASSERT_TRUE(run.loaded);
   run.Run(400);
   CommandSaveScreenshot shot(&run.display, "./res/plus/screesnhots/realcpc_plusc.bmp", SCR_COMPARE);
   EXPECT_TRUE(shot.Action(run.machine));
}

TEST(RealCpcPlus, P42Page)
{
   CartridgeRun run("./RealCpc/plusp42.cpr", 0);
   ASSERT_TRUE(run.loaded);
   run.Run(300);
   CommandSaveScreenshot shot(&run.display, "./res/plus/screesnhots/realcpc_plusp42.bmp", SCR_COMPARE);
   EXPECT_TRUE(shot.Action(run.machine));
}
