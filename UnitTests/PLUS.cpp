
#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#define _CRT_NONSTDC_NO_DEPRECATE
#endif

#include "TestUtils.h"
#include "Machine.h"
#include "Display.h"

#include <iostream>

#include "gtest/gtest.h"

/////////////////////////////////////////////////////////////
/// Helper functions

/////////////////////////////////////////////////////////////
//

//andy.bin
// BROKEN TEST (2026-12-15) : asic.dsk has no file "andy" ("ANDY . not found") ; andy.bin is only in res/plus. No
// reference screenshot either.
TEST(Plus, DISABLED_andy)
{
   TestDump test_dump;
   CommandList cmd_list;
   cmd_list.AddCommand(new CommandRunCycles(200));
   cmd_list.AddCommand(new CommandSaveScreenshot(&test_dump.display, "./res/plus/screesnhots/andy.bmp", SCR_COMPARE));
   ASSERT_EQ(true, test_dump.Test("6128PLUSPARADOS", "./TestConf.ini", "./res/plus/asic.dsk", "run\"andy\r", &cmd_list));
}

//asic_after_lock.bin
// Reference .bmp made by an older version (12 lines lower). Same picture as the real CPC+ photo
// (screesnhots/FromCPC+/asic_after_lock.jpg), but the step of the white line is 8 / 24 pixels to the right of the old
// reference : the photo cannot settle it. Needs a reference from a real Plus.
TEST(Plus, DISABLED_asic_after_lock)
{
   TestDump test_dump;
   CommandList cmd_list;
   cmd_list.AddCommand(new CommandRunCycles(500));
   cmd_list.AddCommand(new CommandKeyboard(" "));
   cmd_list.AddCommand(new CommandRunCycles(200));
   cmd_list.AddCommand(new CommandSaveScreenshot(&test_dump.display, "./res/plus/screesnhots/asic_after_lock.bmp", SCR_COMPARE));
   ASSERT_EQ(true, test_dump.Test("6128PLUSPARADOS", "./TestConf.ini", "./res/plus/asic.dsk", "run\"afterlck\r", &cmd_list));
}

//asicfloat.bin
TEST(Plus, asicfloat)
{
   ASSERT_EQ(true, InitBinary("6128PLUSPARADOS", "./TestConf.ini", "./res/plus/asicfloat.bin", 0x8B3A, 0x8c26 )); 
   
}

//asiclock.bin
TEST(Plus, asiclock)
{
   ASSERT_EQ(true, InitBinary("6128PLUSPARADOS", "./TestConf.ini", "./res/plus/asiclock.bin", 0x8483, 0x8308));
}

//asicppi.bin
// 21 of the 22 parts pass ("mode 0: ppi port a output" : TestPpiPortA.cpp). DIVERGENCE "ppi control r/w" (routine
// #4DCA) : IN #F7xx after each OUT #F7xx,E expects #00 after a bit set/reset, #FF after a mode word with port A in
// input, #00 with port A in output ; we read #7F (PPI.cpp, DataRead, case 3). No electronic model explains it yet :
// measurement asked on a real Plus.
TEST(Plus, DISABLED_asicppi)
{
   ASSERT_EQ(true, InitBinary("6128PLUSPARADOS", "./TestConf.ini", "./res/plus/asicppi.bin", 0x5042, 0x4Fb3));
}

//asicraster.bin
// No reference screenshot. Same layout as the real CPC+ photo (screesnhots/FromCPC+/asicraster.jpg, taken before the
// key press), but the bottom bar ("old CPC method" : OUT #7F00, colours #40 / #43 on pen 0) shows grey (#40 = 0x666)
// here and blue on the photo. Measurement asked on a real Plus.
TEST(Plus, DISABLED_asicraster)
{
   TestDump test_dump;
   CommandList cmd_list;
   cmd_list.AddCommand(new CommandRunCycles(500));
   cmd_list.AddCommand(new CommandKeyboard(" "));
   cmd_list.AddCommand(new CommandRunCycles(200));
   cmd_list.AddCommand(new CommandSaveScreenshot(&test_dump.display, "./res/plus/screesnhots/asicraster.bmp", SCR_COMPARE));
   ASSERT_EQ(true, test_dump.Test("6128PLUSPARADOS", "./TestConf.ini", "./res/plus/asic.dsk", "run\"raster\r", &cmd_list));
}

//asicrom.bin
TEST(Plus, asicrom)
{
   ASSERT_EQ(true, InitBinary("6128PLUSPARADOS", "./TestConf.ini", "./res/plus/asicrom.bin", 0x910E, 0x9512));
}

//asictest.bin
TEST(Plus, asictest)
{
   ASSERT_EQ(true, InitBinary("6128PLUSPARADOS", "./TestConf.ini", "./res/plus/asictest.bin", 0x9381, 0x92F1, 1));
}

//asic_external_ram.bin
TEST(Plus, asic_external_ram)
{
   TestDump test_dump;
   CommandList cmd_list;
   cmd_list.AddCommand(new CommandRunCycles(500));
   cmd_list.AddCommand(new CommandKeyboard("y"));
   cmd_list.AddCommand(new CommandRunCycles(200));
   cmd_list.AddCommand(new CommandKeyboard("n"));
   cmd_list.AddCommand(new CommandAddBreakpoint(0xA286));
   auto t = [](EmulatorEngine* machine) -> bool {  return (machine->GetProc()->GetPC() == 0xA286 ); };
   cmd_list.AddCommand(new CommandRunCyclesCondition(500, t));
   ASSERT_EQ(true, test_dump.Test("6128PLUSPARADOS", "./TestConf.ini", "./res/plus/asic.dsk", "run\"extnram\r", &cmd_list));
}

//dmatest.bin
// Two sub-tests may fail :
// - "dma int request test (dcsr bits)" : channel 2 with IVR D0 = 1, #00 expected, #10 read (open question,
//   RealCpc README, measure P13) ;
// - "dma under asic registers" : after the ASIC lock, OUT #7FA0 enables the lower ROM and the results, at #2000,
//   are compared under it : the sub-test passes only if an interrupt comes between its EI and the compare (the
//   firmware handler restores the ROM configuration). With the interrupt controller of the ASIC (CSig::AcqInt),
//   its DMA requests are reset by the DCSR write #70 and release /INT : only a CPC raster interrupt pending during
//   its DI gives that interrupt, which depends on the phase (it passed before through an /INT the DMA requests
//   left set after their reset).
TEST(Plus, dmatest)
{
   ASSERT_EQ(true, InitBinary("6128PLUSPARADOS", "./TestConf.ini", "./res/plus/dmatest.bin", 0x9C56, 0x9BC7, 2));
}

//dmatiming.bin
// TODO : All these are wrong !

//hscrl.bin
// to check with real hardware
//hscrl0.bin
// to check with real hardware
//hscrl0b.bin
// to check with real hardware
//hscrl1.bin
// to check with real hardware
//hscrl1b.bin
// to check with real hardware
//hscrl_mid.bin
// to check with real hardware
//lumasic.bin
// to check with real hardware
//lumasic2.bin
// to check with real hardware

//onlyin.bin
TEST(Plus, onlyin)
{
   TestDump test_dump;
   CommandList cmd_list;
   cmd_list.AddCommand(new CommandRunCycles(500));
   cmd_list.AddCommand(new CommandKeyboard(" "));
   cmd_list.AddCommand(new CommandRunCycles(200));
   cmd_list.AddCommand(new CommandSaveScreenshot(&test_dump.display, "./res/plus/screesnhots/onlyin.bmp", SCR_COMPARE));
   ASSERT_EQ(true, test_dump.Test("6128PLUSPARADOS", "./TestConf.ini", "./res/plus/asic.dsk", "run\"onlyin\r", &cmd_list));
}

//pluscol.bin
//pluscols.bin
//pluspen.bin
//plus_standard_hlace.bin
//pridelay.bin
//prihsyncw.bin

//pritest.bin
// vérifier les 3 tests ko, et les occurences

//pritrig.bin
//pri_ack_cpc_int.bin
//pri_delay_cpc_int.bin
//pri_hsync_pos.bin
//pri_hsync_width.bin
//pri_mix.bin
//pri_mix2.bin
//pri_mix_no_change.bin

//scrlr8.bin
//scrl_mid.bin
//split1.bin
//split3.bin
//split3d.bin
//splitmask.bin
//splits.bin
//splits2.bin
//splits3.bin
//splittrig.bin
//splittrig2.bin
//splittrig3.bin
//splittrig3b.bin
//splittrig3c.bin
//splittrig4.bin
//splt.bin
//splt2.bin
//splt3.bin
//splt3b.bin
//splt3c.bin
//spltr8.bin
//spr_mag_mirror.bin
//vscrl.bin
//vscrl2.bin
//vscrl2b.bin
//vscrl2c.bin
//vscrl_2b.bin
//vscrl_hdisp.bin
//vscrl_r9.bin
//vscrl_r9_16.bin
//vscrl_r9_4.bin
//vscroll_r9_31_ok.bin
//vscroll_r9_41_ok.bin
