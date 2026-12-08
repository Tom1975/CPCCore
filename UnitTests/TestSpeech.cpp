#include "gtest/gtest.h"

#include "TestUtils.h"
#include "Sp0256.h"
#include "SpeechSynthesiser.h"
#include "StateStream.h"

#include <fstream>
#include <string>
#include <vector>

// SP0256 (Sp0256.h) on a ROM written here : the instructions of its microsequencer, LRQ and SBY ; then the SSA-1 and
// the DK'tronics on their ports ; then the AL2 ROM itself when it is in the fixtures (ROM/SP0256-AL2.BIN).

namespace
{
unsigned char Reverse(unsigned char value, int bits)
{
   unsigned char out = 0;
   for (int i = 0; i < bits; i++)
      if (value & (1 << i)) out |= static_cast<unsigned char>(1 << (bits - 1 - i));
   return out;
}

// A ROM of 2 KB, the bytes given from 1000H
class Microcode
{
public:
   Microcode() : rom_(Sp0256::kRomSize, 0) {}
   // An instruction byte : immediate in the low nibble, opcode in the high one (read from bit 0)
   void Op(unsigned int at, unsigned char opcode, unsigned char immediate)
   {
      rom_[at - Sp0256::kRomBase] = static_cast<unsigned char>((opcode << 4) | (immediate & 15));
   }
   void Byte(unsigned int at, unsigned char value) { rom_[at - Sp0256::kRomBase] = value; }
   // JMP (0EH) / JSR (0DH) to a byte of the page 1000H : the address bits are given reversed
   void Jump(unsigned int at, unsigned char opcode, unsigned int target)
   {
      Op(at, opcode, Reverse((target >> 8) & 15, 4));
      Byte(at + 1, Reverse(target & 0xFF, 8));
   }
   // LOADALL in mode 00 : amplitude, period, then B0 F0 ... B5 F5 at 0
   unsigned int LoadAll(unsigned int at, unsigned char repeat, unsigned char amplitude, unsigned char period)
   {
      Op(at, 0x8, repeat);
      Byte(at + 1, amplitude);
      Byte(at + 2, period);
      return at + 15;
   }
   const std::vector<unsigned char>& Rom() const { return rom_; }

private:
   std::vector<unsigned char> rom_;
};

// Allophone 0 : JMP 1080H ; there a voiced frame (amplitude 16 x 2^5 = 512, period 50) repeated 3 times, then RTS.
// Allophone 1 : JSR 1080H, then a PAUSE of 2, then RTS.
Microcode TestRom()
{
   Microcode code;
   code.Jump(0x1000, 0xE, 0x1080);
   code.Jump(0x1002, 0xD, 0x1080);
   unsigned int at = code.LoadAll(0x1080, 3, 0xB0, 50);
   code.Op(at, 0x0, 0);                 // RTS
   code.Op(0x1004, 0xF, 2);             // PAUSE (after the return of allophone 1 : the JSR is 2 bytes)
   code.Op(0x1005, 0x0, 0);             // RTS : halt
   return code;
}

// Samples until SBY rises (at most 'limit')
std::vector<int> Speak(Sp0256& chip, int limit = 10000)
{
   std::vector<int> samples;
   do
   {
      samples.push_back(chip.Sample());
   } while (!chip.Sby() && static_cast<int>(samples.size()) < limit);
   return samples;
}

int Count(const std::vector<int>& samples, int value)
{
   int n = 0;
   for (int s : samples) n += s == value ? 1 : 0;
   return n;
}
}  // namespace

TEST(Sp0256, MicrosequencerOfAHandWrittenRom)
{
   Sp0256 chip;
   const Microcode code = TestRom();
   ASSERT_TRUE(chip.SetRom(code.Rom().data(), code.Rom().size()));
   EXPECT_FALSE(chip.SetRom(code.Rom().data(), 100)) << "2 KB only";
   ASSERT_TRUE(chip.SetRom(code.Rom().data(), code.Rom().size()));
   chip.Reset();
   EXPECT_TRUE(chip.Sby());
   EXPECT_FALSE(chip.Lrq());
   EXPECT_EQ(0, chip.Sample()) << "silence";

   // Allophone 0 : LRQ until the chip takes it, at the next sample ; SBY low while it speaks
   chip.Load(0);
   EXPECT_TRUE(chip.Lrq());
   EXPECT_FALSE(chip.Sby());
   chip.Load(1);
   EXPECT_TRUE(chip.Lrq()) << "the buffer is full : this load is lost";
   std::vector<int> samples = Speak(chip);
   EXPECT_FALSE(chip.Lrq());
   // 3 impulses of 512 (the coefficients at 0 : the filter passes them), 51 samples apart ; 512 >> 4 = 32
   EXPECT_EQ(3, Count(samples, 32));
   ASSERT_GE(samples.size(), 103u);
   EXPECT_EQ(32, samples[0]);
   EXPECT_EQ(32, samples[51]);
   EXPECT_EQ(32, samples[102]);
   EXPECT_TRUE(chip.Sby());

   // Allophone 1 : JSR, the same frames, back, a pause ; the next one waits in the buffer meanwhile
   chip.Load(1);
   chip.Sample();
   EXPECT_FALSE(chip.Lrq());
   chip.Load(0);
   EXPECT_TRUE(chip.Lrq()) << "loaded while allophone 1 speaks";
   // SBY stays low from one allophone to the next : it rises once both are said
   samples = Speak(chip);
   EXPECT_FALSE(chip.Lrq()) << "taken when allophone 1 ended";
   EXPECT_TRUE(chip.Sby());
   EXPECT_EQ(6, Count(samples, 32) + 1) << "the first impulse of allophone 1 was the sample taken above";
   // Allophone 1 (one sample in) : impulses at 51 and 102 ; a frame repeated 3 times lasts 3 x 51 samples ; then the
   // PAUSE 2 : 2 periods of 64 + 1 samples, silent ; then allophone 0
   ASSERT_GE(samples.size(), 300u);
   EXPECT_EQ(32, samples[51 - 1]);
   EXPECT_EQ(32, samples[102 - 1]);
   for (size_t i = 102; i < 153 + 2 * 65 - 1; i++) ASSERT_EQ(0, samples[i]) << i;
   EXPECT_EQ(32, samples[153 + 2 * 65 - 1]) << "allophone 0 right after the pause";
   for (int i = 0; i < 100; i++) EXPECT_EQ(0, chip.Sample()) << "silent once stopped";
}

TEST(Sp0256, StateSavedWhileSpeaking)
{
   const Microcode code = TestRom();
   Sp0256 chip;
   chip.SetRom(code.Rom().data(), code.Rom().size());
   chip.Load(1);
   for (int i = 0; i < 60; i++) chip.Sample();
   std::vector<unsigned char> saved;
   StateWriter writer(saved);
   chip.SaveState(writer);

   Sp0256 other;
   other.SetRom(code.Rom().data(), code.Rom().size());
   StateReader reader(saved.data(), saved.size());
   ASSERT_TRUE(other.LoadState(reader));
   for (int i = 0; i < 400; i++) ASSERT_EQ(chip.Sample(), other.Sample()) << i;
   EXPECT_EQ(chip.Sby(), other.Sby());
   StateReader cut(saved.data(), saved.size() / 2);
   EXPECT_FALSE(other.LoadState(cut));
}

TEST(SpeechSynthesiser, Ssa1PortsAndClock)
{
   const Microcode code = TestRom();
   AmstradSsa1 card;
   EXPECT_EQ("no ROM : the chip says nothing", card.SettingNote("Rom"));
   ASSERT_TRUE(card.SetFileSetting("Rom", "test.bin", code.Rom().data(), code.Rom().size()));
   EXPECT_EQ("test.bin", card.GetSetting("Rom"));
   EXPECT_NE(std::string::npos, card.SettingNote("Rom").find("not the AL2 ROM known"));
   EXPECT_FALSE(card.SetFileSetting("Rom", "short.bin", code.Rom().data(), 10));
   ASSERT_TRUE(card.SetFileSetting("Rom", "test.bin", code.Rom().data(), code.Rom().size()));
   card.PowerOn();

   // A10, A4, A0 low : #FBEE, #FAEE ; bit 7 SBY, bit 6 LRQ, the others 1
   unsigned char data = 0;
   ASSERT_TRUE(card.IoRead(0xFBEE, data));
   EXPECT_EQ(0xBF, data);
   EXPECT_FALSE(card.IoRead(0xFBEF, data));
   EXPECT_FALSE(card.IoRead(0xFFEE, data)) << "A10 high";
   EXPECT_FALSE(card.IoRead(0xFBFE, data)) << "A4 high";
   card.IoWrite(0xFAEE, 0x00);
   ASSERT_TRUE(card.IoRead(0xFAEE, data));
   EXPECT_EQ(0x7F, data) << "LRQ, not SBY";

   // An output sample every 100 us (3.12 MHz / 312) : 400 ticks of 4 MHz
   EXPECT_EQ(400u, card.Tick());
   ASSERT_TRUE(card.IoRead(0xFBEE, data));
   EXPECT_EQ(0x3F, data) << "taken : speaking";
   EXPECT_TRUE(card.HasSound());
   EXPECT_DOUBLE_EQ(32 * SpeechSynthesiser::kLevel / 128.0, card.SoundLevel());
   for (int i = 0; i < 400 && !card.Chip().Sby(); i++) card.Tick();
   ASSERT_TRUE(card.IoRead(0xFBEE, data));
   EXPECT_EQ(0xBF, data);
   card.IoWrite(0xFBEE, 0x01);
   card.Reset();
   EXPECT_TRUE(card.Chip().Sby()) << "/RESET stops the chip";
   EXPECT_FALSE(card.Chip().Lrq());
}

TEST(SpeechSynthesiser, DkTronicsPortsAndClock)
{
   const Microcode code = TestRom();
   DkTronicsSpeech card;
   ASSERT_TRUE(card.SetFileSetting("Rom", "test.bin", code.Rom().data(), code.Rom().size()));
   card.PowerOn();
   // #FBFE only ; bit 7 LRQ, SBY not wired
   unsigned char data = 0;
   EXPECT_FALSE(card.IoRead(0xFBEE, data));
   ASSERT_TRUE(card.IoRead(0xFBFE, data));
   EXPECT_EQ(0x7F, data);
   card.IoWrite(0xFBFE, 0x40);   // data lines 0-5 : allophone 0
   ASSERT_TRUE(card.IoRead(0xFBFE, data));
   EXPECT_EQ(0xFF, data);
   // The 4 MHz of the connector : a sample every 312 ticks
   EXPECT_EQ(Sp0256::kClockDivider, card.Tick());
   EXPECT_EQ(32, card.Chip().Output()) << "allophone 0 (bits 6-7 not wired)";

   // Saved state
   std::vector<unsigned char> state;
   card.SaveState(state);
   DkTronicsSpeech other;
   ASSERT_TRUE(other.SetFileSetting("Rom", "test.bin", code.Rom().data(), code.Rom().size()));
   ASSERT_TRUE(other.LoadState(state.data(), state.size()));
   for (int i = 0; i < 200; i++)
   {
      card.Tick();
      other.Tick();
      ASSERT_EQ(card.Chip().Output(), other.Chip().Output());
   }
}

TEST(SpeechSynthesiser, Al2RomSaysHello)
{
   std::ifstream stream(TestWorkspace::Fixture("ROM/SP0256-AL2.BIN"), std::ios::binary);
   const std::vector<unsigned char> rom((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
   if (rom.size() != Sp0256::kRomSize) GTEST_SKIP() << "ROM/SP0256-AL2.BIN not in the fixtures";
   AmstradSsa1 card;
   ASSERT_TRUE(card.SetFileSetting("Rom", "SP0256-AL2.BIN", rom.data(), rom.size()));
   EXPECT_EQ("", card.SettingNote("Rom")) << "the AL2 dump known";
   card.PowerOn();
   // HH1 EH LL AX OW PA4 : "hello", as the drivers send it (LRQ polled)
   const unsigned char hello[] = { 0x1B, 0x07, 0x2D, 0x0F, 0x35, 0x03 };
   std::vector<int> samples;
   for (unsigned char allophone : hello)
   {
      unsigned char status = 0;
      while (card.IoRead(0xFBEE, status), (status & 0x40) != 0)
      {
         card.Tick();
         samples.push_back(card.Chip().Output());
      }
      card.IoWrite(0xFBEE, allophone);
   }
   for (int i = 0; i < 20000 && !card.Chip().Sby(); i++)
   {
      card.Tick();
      samples.push_back(card.Chip().Output());
   }
   EXPECT_TRUE(card.Chip().Sby());
   // A word : a few tenths of a second at 10 kHz, with sound in it
   EXPECT_GT(samples.size(), 2000u);
   EXPECT_LT(samples.size(), 15000u);
   long long energy = 0;
   int clipped = 0;
   for (int s : samples)
   {
      energy += s * s;
      clipped += (s == 127 || s == -128) ? 1 : 0;
   }
   EXPECT_GT(energy / static_cast<long long>(samples.size()), 10);
   EXPECT_LT(clipped, static_cast<int>(samples.size() / 20)) << "a voice, not a clipped buzz";
}
