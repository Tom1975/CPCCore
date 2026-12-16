#include "gtest/gtest.h"

#include "KeyboardHandler.h"
#include "PPI.h"
#include "PSG.h"
#include "Sig.h"
#include "SoundMixer.h"

// The PSG data bus is wired to port A of the PPI (8255 of the CPC, its copy in the ASIC of the Plus). Port A in input :
// its output buffers are in high impedance, nothing drives the bus, and a PSG function that takes the bus (register
// select, write) takes #FF. Acid asicppi.bin, "mode 0: ppi port a output", real 6128 Plus : register 0 written while
// port A is in input reads back #FF, whatever the value written to port A. On the Plus the output latch of port A is
// written even in input (PPI.cpp, DataWrite) : the value comes out when port A goes back to output.

namespace
{

const unsigned char kPortA = 0;
const unsigned char kPortC = 2;
const unsigned char kControl = 3;

// Port C bits 7-6 : BDIR / BC1 of the PSG
const unsigned char kInactive = 0x00;
const unsigned char kRead = 0x40;
const unsigned char kWrite = 0x80;
const unsigned char kSelect = 0xC0;

struct Bench
{
   SoundMixer mixer;
   KeyboardHandler keyboard;
   Ay8912 psg{ &mixer, &keyboard };
   CSig sig;
   PPI8255 ppi;

   explicit Bench(bool plus)
   {
      ppi.SetSig(&sig);
      ppi.SetPsg(&psg);
      ppi.SetPlus(plus);
      ppi.Reset();
   }
   void Out(unsigned char port, unsigned char value) { ppi.DataWrite(&value, port); }
   unsigned char In(unsigned char port) { unsigned char v = 0xFF; ppi.DataRead(&v, port); return v; }
   // Firmware sequence, port A in output (control #82) : select the register, then write it
   void WriteRegister(unsigned char reg, unsigned char value)
   {
      Out(kControl, 0x82);
      Out(kPortA, reg); Out(kPortC, kSelect); Out(kPortC, kInactive);
      Out(kPortA, value); Out(kPortC, kWrite); Out(kPortC, kInactive);
   }
   unsigned char ReadRegister(unsigned char reg)
   {
      Out(kControl, 0x82);
      Out(kPortA, reg); Out(kPortC, kSelect); Out(kPortC, kInactive);
      Out(kControl, 0x92);   // port A input
      Out(kPortC, kRead);
      const unsigned char v = In(kPortA);
      Out(kPortC, kInactive);
      Out(kControl, 0x82);
      return v;
   }
};

}  // namespace

// asicppi "mode 0: ppi port a output" : port A in input when the write function is set, then port A written (the
// two orders : value written before or while the function is set)
TEST(PpiPortA, AWriteWithPortAInInputGivesFfToThePsg)
{
   for (bool plus : { false, true })
   {
      for (unsigned int e : { 0x00u, 0x01u, 0x55u, 0xAAu, 0xFEu })
      {
         Bench b(plus);
         b.WriteRegister(0, 0xAA);
         b.Out(kControl, 0x92);        // port A input
         b.Out(kPortA, (unsigned char)e);
         b.Out(kPortC, kWrite);
         b.Out(kPortC, kInactive);
         EXPECT_EQ(0xFF, b.psg.GetRegisters()[0]) << "plus " << plus << " e " << e << " : written before the function";

         b.WriteRegister(0, 0xAA);
         b.Out(kControl, 0x92);
         b.Out(kPortC, kWrite);
         b.Out(kPortA, (unsigned char)e);
         b.Out(kPortC, kInactive);
         EXPECT_EQ(0xFF, b.psg.GetRegisters()[0]) << "plus " << plus << " e " << e << " : written during the function";
      }
   }
}

// A register select with port A in input takes #FF : no register of the AY-3-8912 is selected (writes ignored)
TEST(PpiPortA, ASelectWithPortAInInputSelectsNoRegister)
{
   for (bool plus : { false, true })
   {
      Bench b(plus);
      b.WriteRegister(0, 0x12);
      b.Out(kControl, 0x92);
      b.Out(kPortA, 0x00);
      b.Out(kPortC, kSelect);
      b.Out(kPortC, kInactive);
      EXPECT_EQ(0xFF, b.psg.GetRegisterAdress()) << "plus " << plus;
      b.Out(kControl, 0x82);
      b.Out(kPortA, 0x34);
      b.Out(kPortC, kWrite);
      b.Out(kPortC, kInactive);
      EXPECT_EQ(0x12, b.psg.GetRegisters()[0]) << "plus " << plus;
   }
}

// Port A in output : the latch drives the bus (the firmware path) ; the Plus keeps a value written in input
TEST(PpiPortA, InOutputTheLatchDrivesThePsg)
{
   for (bool plus : { false, true })
   {
      Bench b(plus);
      b.WriteRegister(2, 0x5A);
      EXPECT_EQ(0x5A, b.psg.GetRegisters()[2]) << "plus " << plus;
      EXPECT_EQ(0x5A, b.ReadRegister(2)) << "plus " << plus;
   }
   Bench b(true);
   b.Out(kControl, 0x92);
   b.Out(kPortA, 0x3C);   // input : latch written on the Plus
   b.Out(kControl, 0x82);
   b.Out(kPortC, kSelect);
   b.Out(kPortC, kInactive);
   EXPECT_EQ(0x3C, b.psg.GetRegisterAdress());
}

// Real 6128 Plus, RealCpc P37 : IN #F4 / IN #F7 after each case (port C = 0 : PSG inactive). IN #F7 gives the
// direction of port A on the 8 lines (#00 output, #FF input), never the latch ; the latch written in input is kept
// through a read in input and comes back in output (case 10) ; a mode word does not clear it (case 8).
TEST(PpiPortA, PlusP37ControlReadIsThePortADirection)
{
   Bench b(true);
   const unsigned char values[] = { 0x00, 0x5A, 0xA5, 0xFF, 0x01, 0x80 };
   for (unsigned char v : values)                   // cases 1 to 6
   {
      b.Out(kControl, 0x82);
      b.Out(kPortA, v);
      EXPECT_EQ(v, b.In(kPortA)) << "v " << (int)v;
      EXPECT_EQ(0x00, b.In(kControl)) << "v " << (int)v;
   }
   b.Out(kControl, 0x82);                           // case 7
   b.Out(kPortA, 0x5A);
   b.Out(kControl, 0x07);
   b.Out(kControl, 0x06);
   EXPECT_EQ(0x5A, b.In(kPortA));
   EXPECT_EQ(0x00, b.In(kControl));
   b.Out(kControl, 0x82);                           // case 8
   b.Out(kPortA, 0x5A);
   b.Out(kControl, 0x82);
   EXPECT_EQ(0x5A, b.In(kPortA));
   EXPECT_EQ(0x00, b.In(kControl));
   b.Out(kControl, 0x92);                           // case 9
   b.Out(kPortA, 0x5A);
   EXPECT_EQ(0xFF, b.In(kPortA));
   EXPECT_EQ(0xFF, b.In(kControl));
   b.Out(kControl, 0x82);                           // case 10
   EXPECT_EQ(0x5A, b.In(kPortA));
   EXPECT_EQ(0x00, b.In(kControl));
}

// Real 6128 Plus, RealCpc P36 : each write to #F7 then IN #F7 (twice, same value)
TEST(PpiPortA, PlusP36ControlReadAfterEachWrite)
{
   Bench b(true);
   b.Out(kControl, 0x82);
   const unsigned char writes[] = { 0x82, 0x00, 0x01, 0x82, 0x92, 0x00, 0x01, 0x92, 0x07, 0x06, 0x09, 0x08, 0x83, 0x93,
                                    0x82 };
   const unsigned char reads[] = { 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0xFF,
                                   0x00 };
   EXPECT_EQ(0x00, b.In(kControl));
   for (size_t i = 0; i < sizeof(writes); i++)
   {
      b.Out(kControl, writes[i]);
      EXPECT_EQ(reads[i], b.In(kControl)) << "write " << std::hex << (int)writes[i] << " (" << std::dec << i << ")";
      EXPECT_EQ(reads[i], b.In(kControl)) << "write " << std::hex << (int)writes[i] << " (" << std::dec << i << ")";
   }
}
