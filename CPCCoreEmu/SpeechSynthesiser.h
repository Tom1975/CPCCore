#pragma once

#include "IExpansionDevice.h"
#include "Sp0256.h"

// Speech synthesisers of the expansion connector : an SP0256-AL2 (Sp0256.h) the CPC drives by one I/O port, the
// allophone number written, the status read (docs/PERIPHERALS.md in SugarboxV2, "Speech synthesisers").
//
// Source : MAME src/devices/bus/cpc/cpc_ssa1.cpp (Barry Rodewald, after CPCWiki "Amstrad SSA-1 Speech Synthesizer" and
// "Dk'tronics Speech Synthesizer"). The SP0256 needs its internal ROM (setting "Rom", SP0256-AL2.BIN, 2 KB, dumped
// from the chip) : without it the chip says nothing.
//
// The card amplifies the speech for its own loudspeaker : here it is mixed with the sound of the CPC (SOUND).
//
// PROVISIONAL (RealCpc README, 1 bis, P27) : the address decoding of each card, the bits of the status byte that the
// card does not drive (read 1), the SP0256 reset by the /RESET of the CPC, the level of the speech against the PSG, no
// low-pass filter of the card after the chip (the data sheet asks for 5 kHz ; the filter of the SSA-1 is not known).
class SpeechSynthesiser : public IExpansionDevice
{
public:
   // Level of the loudest sample in the mix (the PSG and the Digiblaster use 0.5 too)
   static constexpr double kLevel = 0.5;

   Category GetCategory() const override { return Category::Sound; }
   int Settings(const Setting** settings) const override;
   std::string GetSetting(const std::string& key) const override;
   bool SetFileSetting(const std::string& key, const std::string& path, const unsigned char* data, size_t size) override;
   std::string SettingNote(const std::string& key) const override;

   void PowerOn() override;
   void Reset() override { chip_.Reset(); }
   unsigned int Tick() override;

   bool HasSound() const override { return true; }
   double SoundLevel() const override { return chip_.Output() * (kLevel / 128.0); }

   bool HasState() const override { return true; }
   void SaveState(std::vector<unsigned char>& out) const override;
   bool LoadState(const unsigned char* data, size_t size) override;

   Sp0256& Chip() { return chip_; }
   // 4 MHz ticks of an output sample (312 clocks of the SP0256)
   unsigned int TicksPerSample() const { return ticks_per_sample_; }

protected:
   explicit SpeechSynthesiser(unsigned int ticks_per_sample) : ticks_per_sample_(ticks_per_sample) {}

   Sp0256 chip_;
   std::string rom_path_;
   unsigned int ticks_per_sample_;
   unsigned int tick_remainder_ = 0;   // chip clocks x ticks_per_sample_ not yet given as 4 MHz ticks (modulo 312)
};

// Amstrad SSA-1 "Speech Synthesiser and Sound Amplifier" : its own 3.12 MHz resonator (an output sample every 100 us).
// A10, A4 and A0 decoded, all low : #FBEE (and #FAEE, which its driver writes). Write : the allophone, the 8 data lines
// on A1-A8 of the SP0256. Read : bit 7 SBY, bit 6 LRQ.
class AmstradSsa1 : public SpeechSynthesiser
{
public:
   AmstradSsa1() : SpeechSynthesiser(400) {}
   const char* Id() const override { return "ssa1"; }
   const char* Name() const override { return "Amstrad SSA-1"; }
   const char* Description() const override
   {
      return "Speech synthesiser (SP0256-AL2, #FBEE) ; needs the ROM of the chip (SP0256-AL2.BIN)";
   }
   int IoRanges(const IoRange** ranges) const override;
   void IoWrite(unsigned short address, unsigned char data) override;
   bool IoRead(unsigned short address, unsigned char& data) override;
};

// DK'tronics speech synthesiser : the SP0256 on the 4 MHz clock of the connector (faster and higher than the SSA-1).
// #FBFE. Write : the allophone, data lines 0-5 only. Read : bit 7 LRQ (SBY not wired).
class DkTronicsSpeech : public SpeechSynthesiser
{
public:
   DkTronicsSpeech() : SpeechSynthesiser(Sp0256::kClockDivider) {}
   const char* Id() const override { return "dk_speech"; }
   const char* Name() const override { return "DK'tronics Speech Synthesiser"; }
   const char* Description() const override
   {
      return "Speech synthesiser (SP0256-AL2, #FBFE) ; needs the ROM of the chip (SP0256-AL2.BIN)";
   }
   int IoRanges(const IoRange** ranges) const override;
   void IoWrite(unsigned short address, unsigned char data) override;
   bool IoRead(unsigned short address, unsigned char& data) override;
};
