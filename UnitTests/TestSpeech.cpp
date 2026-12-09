#include "gtest/gtest.h"

#include "TestUtils.h"
#include "Sp0256.h"
#include "SpeechSynthesiser.h"
#include "StateStream.h"

#include <algorithm>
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

   // Allophone 0 : LRQ until the chip takes it (a quarter packet boundary + 50 clocks : within the first sample
   // period), the allophone from the next sample ; SBY low while it speaks
   chip.Load(0);
   EXPECT_TRUE(chip.Lrq());
   EXPECT_FALSE(chip.Sby());
   chip.Load(1);
   EXPECT_TRUE(chip.Lrq()) << "the buffer is full : this load is lost";
   std::vector<int> samples = Speak(chip);
   EXPECT_FALSE(chip.Lrq());
   // 3 impulses of 512 (the coefficients at 0 : the filter passes them), 51 samples apart ; 512 >> 4 = 32
   EXPECT_EQ(3, Count(samples, 32));
   ASSERT_GE(samples.size(), 104u);
   EXPECT_EQ(0, samples[0]) << "the sample period in which the address is taken";
   EXPECT_EQ(32, samples[1]);
   EXPECT_EQ(32, samples[52]);
   EXPECT_EQ(32, samples[103]);
   EXPECT_TRUE(chip.Sby());

   // Allophone 1 : JSR, the same frames, back, a pause ; the next one waits in the buffer meanwhile
   chip.Load(1);
   chip.Sample();
   EXPECT_FALSE(chip.Lrq()) << "taken";
   chip.Load(0);
   EXPECT_TRUE(chip.Lrq()) << "loaded before allophone 1 starts : it waits in the buffer";
   // SBY stays low from one allophone to the next : it rises once both are said
   samples = Speak(chip);
   EXPECT_FALSE(chip.Lrq()) << "taken when allophone 1 ended";
   EXPECT_TRUE(chip.Sby());
   EXPECT_EQ(6, Count(samples, 32));
   // Allophone 1 : impulses at 0, 51 and 102 ; a frame repeated 3 times lasts 3 x 51 samples ; then the PAUSE 2 :
   // 2 periods of 64 + 1 samples, silent ; the sample in which the sequencer halts and takes allophone 0 ; allophone 0
   ASSERT_GE(samples.size(), 300u);
   EXPECT_EQ(32, samples[0]);
   EXPECT_EQ(32, samples[51]);
   EXPECT_EQ(32, samples[102]);
   for (size_t i = 103; i < 153 + 2 * 65 + 1; i++) ASSERT_EQ(0, samples[i]) << i;
   EXPECT_EQ(32, samples[153 + 2 * 65 + 1]) << "allophone 0 one sample after the pause";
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

   // An output sample every 100 us (3.12 MHz / 312) : 400 ticks of 4 MHz, in events (quarter packets, the address
   // taken) ; the address taken 50 clocks after the first quarter boundary : 64 ticks (16 us)
   EXPECT_EQ(64u, card.Tick());
   ASSERT_TRUE(card.IoRead(0xFBEE, data));
   EXPECT_EQ(0x7F, data) << "LRQ still high";
   unsigned int ticks = 64 + card.Tick();
   ASSERT_TRUE(card.IoRead(0xFBEE, data));
   EXPECT_EQ(0x3F, data) << "taken : speaking";
   while (ticks < 400) ticks += card.Tick();
   EXPECT_EQ(400u, ticks) << "one sample period";
   card.Tick();
   EXPECT_TRUE(card.HasSound());
   EXPECT_DOUBLE_EQ(32 * SpeechSynthesiser::kLevel / 128.0, card.SoundLevel());
   for (int i = 0; i < 4000 && !card.Chip().Sby(); i++) card.Tick();   // events : about 5 per sample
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
   unsigned int ticks = 0;
   while (ticks < Sp0256::kClockDivider) ticks += card.Tick();
   EXPECT_EQ(Sp0256::kClockDivider, ticks);
   card.Tick();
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
   unsigned int elapsed = 0;
   // One event of the card ; the output kept at each sample boundary (every 400 ticks)
   auto tick = [&]() {
      const bool boundary = elapsed % card.TicksPerSample() == 0;
      elapsed += card.Tick();
      if (boundary) samples.push_back(card.Chip().Output());
   };
   for (unsigned char allophone : hello)
   {
      unsigned char status = 0;
      while (card.IoRead(0xFBEE, status), (status & 0x40) != 0)
         tick();
      card.IoWrite(0xFBEE, allophone);
   }
   for (int i = 0; i < 100000 && !card.Chip().Sby(); i++)
      tick();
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

// Timings measured on an Amstrad SSA-1 (3.12 MHz ceramic resonator) : CPCWiki, "SP0256 Measured Timings" (gerald).

namespace
{
// A card on a clock of 4 MHz ticks : its events run when their time comes, the CPU accesses in between
class Ssa1Bench
{
public:
   explicit Ssa1Bench(const std::vector<unsigned char>& rom)
   {
      card_.SetFileSetting("Rom", "rom.bin", rom.data(), rom.size());
      card_.PowerOn();
   }
   void RunTo(unsigned long long time)
   {
      while (next_ <= time) next_ += card_.Tick();
      now_ = time;
   }
   void Run(unsigned long long ticks) { RunTo(now_ + ticks); }
   unsigned long long Now() const { return now_; }
   void Out(unsigned char allophone) { card_.IoWrite(0xFBEE, allophone); }
   unsigned char In()
   {
      unsigned char data = 0;
      card_.IoRead(0xFBEE, data);
      return data;
   }
   // Ticks from now until the status bit 'mask' reads 'value' (polled every tick)
   unsigned long long Until(unsigned char mask, unsigned char value, unsigned long long limit)
   {
      const unsigned long long start = now_;
      while ((In() & mask) != value && now_ - start < limit) Run(1);
      return now_ - start;
   }

private:
   AmstradSsa1 card_;
   unsigned long long now_ = 0;
   unsigned long long next_ = 0;
};

constexpr unsigned char kSby = 0x80;
constexpr unsigned char kLrq = 0x40;
constexpr double kTicksPerUs = 4.0;
constexpr double kResonator = 0.01;   // tolerance of the ceramic resonator of the measured card

std::vector<unsigned char> Al2Rom()
{
   std::ifstream stream(TestWorkspace::Fixture("ROM/SP0256-AL2.BIN"), std::ios::binary);
   return std::vector<unsigned char>((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
}

// SBY low duration of each allophone loaded in standby, ms : minimum and maximum measured
const double kMeasuredLength[64][2] = {
   {   6.66,   12.8 }, {  26.71,  32.37 }, {  46.05,  51.39 }, {  97.81, 103.24 },
   {  200.5, 206.69 }, { 293.06, 299.12 }, { 174.81, 176.96 }, {  56.32,  57.94 },
   {  78.82,  81.05 }, { 148.91, 155.04 }, {  99.15, 105.45 }, { 174.89, 176.92 },
   {   46.8,  48.38 }, {  98.85, 100.29 }, { 128.37, 134.44 }, {  55.55,  57.97 },
   { 184.14, 186.15 }, {  78.47,  80.93 }, { 137.33, 143.54 }, { 174.31, 176.46 },
   { 201.75, 203.69 }, {  46.95,  49.14 }, {   65.2,  66.78 }, {  74.09,   76.5 },
   {  64.51,  67.49 }, { 128.82, 131.25 }, {  83.35,  85.51 }, {  91.78,  93.78 },
   {  37.44,  43.08 }, { 130.04, 131.91 }, {  73.53,  79.34 }, { 174.95, 176.66 },
   { 256.68, 259.14 }, {  73.42,  76.17 }, { 111.86, 114.78 }, { 128.55, 131.48 },
   {  73.55,  75.85 }, { 201.15, 203.59 }, { 135.23, 141.61 }, {  82.45,  88.53 },
   { 111.12, 113.32 }, { 136.08, 142.21 }, { 116.63, 122.82 }, { 149.79, 155.85 },
   { 202.19,  204.0 }, {  82.75,  85.52 }, { 147.85, 149.52 }, { 247.67, 249.59 },
   { 147.29,  149.8 }, {  92.79,  94.87 }, { 149.15, 151.77 }, { 109.87,  116.1 },
   { 211.77,  213.7 }, { 174.74, 177.05 }, { 183.81, 185.83 }, {  65.48,  67.66 },
   { 141.65, 143.68 }, {  128.3, 130.16 }, { 238.56,  241.2 }, { 202.69, 204.72 },
   { 247.68, 250.33 }, {  71.15,  73.17 }, { 138.22, 140.52 }, {  51.92,   54.1 },
};
}  // namespace

TEST(Sp0256Measured, LrqHighFrom16To42UsAfterALoadInStandby)
{
   // Measured : 15.94 to 41.6 us (average 24.2) ; the model : 50 clocks after the next quarter packet boundary, 50 to
   // 128 clocks. An ALD at each 4 MHz tick of a sample period
   const Microcode code = TestRom();
   double shortest = 1e9;
   double longest = 0;
   for (unsigned int offset = 0; offset < 400; offset++)
   {
      Ssa1Bench bench(code.Rom());
      bench.Run(4000 + offset);
      bench.Out(0x00);
      ASSERT_EQ(kLrq, bench.In() & (kSby | kLrq)) << "LRQ high and SBY low at once (300 ns)";
      bench.Run(4);
      ASSERT_TRUE(bench.In() & kLrq) << "an IN right after the OUT still sees LRQ (SSA-1 detection of Roland in Space)";
      const double us = (4 + bench.Until(kLrq, 0, 4000)) / kTicksPerUs;
      shortest = std::min(shortest, us);
      longest = std::max(longest, us);
      ASSERT_GE(us, 15.94 * (1 - kResonator)) << offset;
      ASSERT_LE(us, 41.6 * (1 + kResonator)) << offset;
   }
   EXPECT_LT(shortest, 17.0) << "the whole quarter packet of spread";
   EXPECT_GT(longest, 40.0);
}

TEST(Sp0256Measured, AllophoneLengthsOfTheAl2Rom)
{
   const std::vector<unsigned char> rom = Al2Rom();
   if (rom.size() != Sp0256::kRomSize) GTEST_SKIP() << "ROM/SP0256-AL2.BIN not in the fixtures";
   // SBY low from the OUT to the end : never longer than the shortest measure, and the longest measure within the
   // length + 6.4 ms (the wait in standby that the model does not have, see DISABLED_StandbyDelaysTheStartOfAnAllophone)
   for (unsigned char allophone = 0; allophone < 64; allophone++)
   {
      Ssa1Bench bench(rom);
      bench.Run(40000 + 37 * allophone);
      bench.Out(allophone);
      const double ms = bench.Until(kSby, kSby, 4000000) / kTicksPerUs / 1000.0;
      const double measured_min = kMeasuredLength[allophone][0];
      const double measured_max = kMeasuredLength[allophone][1];
      EXPECT_LE(ms * (1 - kResonator), measured_min) << "allophone " << int(allophone) << " : " << ms << " ms";
      EXPECT_LE(measured_max, ms * (1 + kResonator) + 6.4 + 0.2) << "allophone " << int(allophone) << " : " << ms
                                                                  << " ms";
   }
}

// DIVERGENCE (RealCpc README, 1 bis, P27) : on the SSA-1, an allophone loaded in standby (LRQ low within 42 us) does
// not start at once : its SBY low lasts up to 6.4 ms more after a pause (PA1 : 6.66 to 12.80 ms, the PAUSE itself
// 6.4 ms) and about 2 ms more after a voiced sound (AY : 174.81 to 176.96 ms). The explanation given with the
// measures ("the chip executes NOPs, repeat 1 and pitch unchanged, in standby, and finishes the one under way") gives
// a pitch period of the last sound, 9.1 ms after AY in the AL2 ROM : not the 2 ms measured. Nothing modelled :
// the allophone starts at the next sample. Measure wanted : how the allophones were sent (the same one again, after
// what, how long after SBY rose), and the SBY low duration of AY loaded right after a PA1.
TEST(Sp0256Measured, DISABLED_StandbyDelaysTheStartOfAnAllophone)
{
   const std::vector<unsigned char> rom = Al2Rom();
   if (rom.size() != Sp0256::kRomSize) GTEST_SKIP() << "ROM/SP0256-AL2.BIN not in the fixtures";
   // PA1 again and again, the next one sent at a different time after SBY rose : the spread of the measures
   double shortest = 1e9;
   double longest = 0;
   Ssa1Bench bench(rom);
   bench.Run(40000);
   for (int round = 0; round < 64; round++)
   {
      bench.Out(0x00);
      const double ms = bench.Until(kSby, kSby, 4000000) / kTicksPerUs / 1000.0;
      shortest = std::min(shortest, ms);
      longest = std::max(longest, ms);
      bench.Run(400ull * (round + 1));   // 0.1 ms more each round
   }
   EXPECT_GT(longest - shortest, 5.0) << "measured 6.66 to 12.80 ms, the model : " << shortest << " to " << longest;
}
