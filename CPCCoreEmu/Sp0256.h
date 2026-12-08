#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

class StateWriter;
class StateReader;

// General Instrument SP0256-AL2 "Narrator" speech processor : the chip of the Amstrad SSA-1 and of the DK'tronics
// speech synthesiser.
//
// The SP0256 is a microsequencer that reads a 2 KB internal ROM (the AL2 mask : 64 allophones) bit by bit and loads
// the registers of a 12-pole digital filter (six second order stages) fed by a pulse train (voiced sounds, its
// period from the pitch register) or by a 15-bit LFSR (unvoiced sounds). One output sample every 312 clocks : 10 kHz
// at the 3.12 MHz of its data sheet.
//
// The model of the microsequencer and of the filter is the one of Joe Zbiciak (jzIntv, then MAME src/devices/sound/
// sp0256.cpp, BSD-3-Clause, copyright Joseph Zbiciak and Tim Lindner), from the SP0256 application manual and patent
// US 4,296,279 : the coding of the instructions, the data format table and the coefficient quantisation table
// (from the SP0250 data sheet) are theirs.
//
// Pins (SP0256-AL2 data sheet, Radio Shack / Archer) : A1-A8 with ALD (Load) give the entry of an allophone
// (address = 2 x number in the ROM at 1000H) ; LRQ high while the load buffer holds an address not taken yet (a load
// is then ignored) ; SBY high while the chip says nothing and nothing waits. The ALD pulse sets LRQ high and SBY low
// within 300 ns (tpd1, tpd2) : at once here. The output is a PWM (DIGITAL OUT, 42 dB of dynamic range : about 7 bits)
// that the board filters (5 kHz low-pass).
//
// PROVISIONAL (RealCpc README, 1 bis, P27) :
// - the microsequencer runs in no time, at the sample boundaries (as in the model of Zbiciak) ;
// - the output is the 8-bit level the model gives as "the original" (13-bit sum, the 4 low bits dropped, limited to
//   -128 .. 127), the PWM not modelled ;
// - when it stops (SBY high), the excitation stops and the filter rings out ; the model of Zbiciak kept the last
//   excitation going.
// The bits of the ROM are read from bit 0 of each byte : the dump of MAME (CRC32 B504AC15) ; the image of Joe Zbiciak
// (spatula-city.org, al2.bin) is the same with the bits of each byte reversed.
class Sp0256
{
public:
   static constexpr unsigned int kClockDivider = 312;     // 6 x 4 x 13
   static constexpr unsigned int kRomBase = 0x1000;
   static constexpr size_t kRomSize = 0x800;
   static constexpr unsigned int kRomCrc32 = 0xB504AC15;   // the AL2 dump known (MAME "sp0256-al2.bin")

   Sp0256();

   // The internal ROM (2 KB) ; false when the size is not the one of the chip (the chip then has no ROM : it reads 0)
   bool SetRom(const unsigned char* data, size_t size);
   bool HasRom() const { return has_rom_; }
   unsigned int RomCrc32() const { return rom_crc_; }

   // RESET : the chip stops, the buffers are emptied
   void Reset();

   // ALD pulse with 'address' on A1-A8 : taken when the load buffer is empty, ignored otherwise
   void Load(unsigned char address);
   bool Lrq() const { return pending_; }
   bool Sby() const { return sby_; }

   // One sample period (312 clocks) : the new output level, -128 .. 127
   int Sample();
   int Output() const { return output_; }

   void SaveState(StateWriter& state) const;
   bool LoadState(StateReader& state);

private:
   uint32_t Bits(int length);
   void Micro();
   void Decode();
   // One sample of the filter : false when its repeat count runs out first (no sample)
   bool Filter(int16_t& sample);
   // The six stages on one excitation sample
   int16_t Stages(uint16_t sample);

   std::vector<unsigned char> rom_;    // 64 KB of address space : the ROM at kRomBase, 0 elsewhere
   bool has_rom_ = false;
   unsigned int rom_crc_ = 0;

   // Interface
   bool pending_ = false;              // LRQ
   bool sby_ = true;
   int ald_ = 0;                       // address loaded, in bits

   // Microsequencer
   bool halted_ = true;
   int pc_ = 0;                        // in bits
   int stack_ = 0;
   uint32_t mode_ = 0;
   uint32_t page_ = kRomBase << 3;
   bool silent_ = true;

   // Filter
   int repeat_ = -1;
   int count_ = 0;
   uint32_t period_ = 0;
   uint32_t lfsr_ = 1;
   int amplitude_ = 0;
   int16_t f_coef_[6] = {};
   int16_t b_coef_[6] = {};
   int16_t z_[6][2] = {};
   uint8_t r_[16] = {};
   bool interpolate_ = false;

   int output_ = 0;
};
