#include "gtest/gtest.h"

#include "TestUtils.h"
#include "Motherboard.h"
#include "MachineState.h"

// Colours of the ASIC palette.
//
// The Gate Array table (ListeColors, 0x00RRGGBB) goes through IDisplay::ConvertRGB, which
// puts the colour in the format of the display. The ASIC palette (pens, border, sprite
// inks) must go the same way: with a display whose format is not 0x00RRGGBB (the one of
// the tests is 0xAABBGGRR), red and blue were swapped for the ASIC colours only.

namespace
{

EmulatorEngine* BootPlus(DirectoriesImp& dirImp, CDisplay& display, Log& log,
                         SoundFactory& soundFactory, ConfigurationManager& conf_manager)
{
   EmulatorEngine* machine = new EmulatorEngine();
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
   return machine;
}

EmulatorEngine* Boot6128(DirectoriesImp& dirImp, CDisplay& display, Log& log,
                         SoundFactory& soundFactory, ConfigurationManager& conf_manager)
{
   EmulatorEngine* machine = new EmulatorEngine();
   display.Init(false);
   display.Show(false);
   machine->SetDirectories(&dirImp);
   machine->SetLog(&log);
   machine->SetConfigurationManager(&conf_manager);
   machine->Init(&display, &soundFactory);
   machine->GetMem()->Initialisation();
   machine->LoadConfiguration("CONF/CPC6128FR.cfg");
   machine->Reinit();
   machine->SetFixedSpeed(true);
   machine->SetSpeedLimit(EmulatorEngine::E_FULL);
   for (int i = 0; i < 10; ++i)
      machine->RunTimeSlice(true);
   return machine;
}

// Through the port of the Gate Array : border = hardware colour &4C (bright red), pen 0 = &55 (bright blue), then
// runs long enough for the colour written on the screen to be applied.
void WriteInksThroughTheGateArray(EmulatorEngine* machine)
{
   const unsigned char program[] = {
      0xF3,                   // DI
      0x01, 0x10, 0x7F,       // LD BC,#7F10 : border
      0xED, 0x49,             // OUT (C),C
      0x3E, 0x4C,             // LD A,#4C
      0xED, 0x79,             // OUT (C),A
      0x0E, 0x00,             // LD C,#00 : pen 0
      0xED, 0x49,             // OUT (C),C
      0x3E, 0x55,             // LD A,#55
      0xED, 0x79,             // OUT (C),A
      0x18, 0xFE              // JR $
   };
   for (unsigned short i = 0; i < sizeof program; ++i)
      machine->GetMem()->Set(static_cast<unsigned short>(0x8000 + i), program[i]);
   // The state save brings the Z80A to an instruction boundary
   std::vector<unsigned char> state;
   ASSERT_TRUE(MachineState::Save(machine, state));
   machine->GetProc()->pc_ = 0x8000;
   for (int i = 0; i < 5; ++i)
      machine->RunTimeSlice(true);
}

// Palette register : byte 0 = red (bits 7-4) and blue (bits 3-0), byte 1 = green (bits 3-0)
void WriteAsicColour(EmulatorEngine* machine, unsigned short address, unsigned char r, unsigned char g, unsigned char b)
{
   machine->GetMem()->Set(address, (unsigned char)((r << 4) | b));
   machine->GetMem()->Set(address + 1, g);
}

}

TEST(AsicPalette, PensBorderAndSpriteInksAreInTheFormatOfTheDisplay)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = BootPlus(dirImp, display, log, soundFactory, conf_manager);

   const unsigned int red  = display.ConvertRGB(0xFF0000) | 0xFF000000;
   const unsigned int blue = display.ConvertRGB(0x0000FF) | 0xFF000000;
   ASSERT_NE(red, 0xFFFF0000u) << "the display of the tests must not be 0x00RRGGBB, or this test proves nothing";

   WriteAsicColour(machine, 0x6400, 15, 0, 0);    // pen 0 : red
   WriteAsicColour(machine, 0x6402, 0, 0, 15);    // pen 1 : blue
   WriteAsicColour(machine, 0x6420, 15, 0, 0);    // border : red
   WriteAsicColour(machine, 0x6422, 0, 0, 15);    // sprite ink 1 : blue

   EXPECT_EQ(machine->GetVGA()->ink_list_[0], red);
   EXPECT_EQ(machine->GetVGA()->ink_list_[1], blue);
   EXPECT_EQ(machine->GetVGA()->video_border_[0], red);
   EXPECT_EQ(machine->GetVGA()->sprite_ink_list_[1], blue);

   // An ink written to the Gate Array of a CPC+ goes to the ASIC palette : the same format
   EXPECT_EQ(machine->GetMem()->UpdateAsicPalette(2, 0x0C, false), red);   // hardware colour &4C : bright red

   delete machine;
}

TEST(AsicPalette, InksWrittenToTheGateArrayOfAPlusAreShownThroughTheAsicPalette)
{
   // The ASIC holds the Gate Array function : INKR writes its palette, and its DAC only reads the palette. Hardware
   // colour &4C is (15, 0, 0) in the ASIC table, (#F3, #05, #06) on the resistors of a Gate Array 40010.
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = BootPlus(dirImp, display, log, soundFactory, conf_manager);
   const unsigned int red  = display.ConvertRGB(0xFF0000) | 0xFF000000;
   const unsigned int blue = display.ConvertRGB(0x0000FF) | 0xFF000000;

   WriteInksThroughTheGateArray(machine);

   EXPECT_EQ(machine->GetVGA()->video_border_[0] | 0xFF000000, red);
   EXPECT_EQ(machine->GetVGA()->ink_list_[0] | 0xFF000000, blue);
   // The palette registers read back the same entries
   EXPECT_EQ(machine->GetMem()->AsicColour(16), red);
   EXPECT_EQ(machine->GetMem()->AsicColour(0), blue);
   delete machine;
}

TEST(AsicPalette, InksWrittenToTheGateArrayOfACpcKeepItsColours)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = Boot6128(dirImp, display, log, soundFactory, conf_manager);

   WriteInksThroughTheGateArray(machine);

   EXPECT_EQ(machine->GetVGA()->video_border_[0] | 0xFF000000, display.ConvertRGB(0xF30506) | 0xFF000000);
   EXPECT_EQ(machine->GetVGA()->ink_list_[0] | 0xFF000000, display.ConvertRGB(0x0C02F4) | 0xFF000000);
   delete machine;
}
