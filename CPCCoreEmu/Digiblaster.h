#pragma once

#include <string>

#include "IPrinterDevice.h"
#include "ISound.h"

class SoundMixer;

// Digiblaster : a DAC (resistor ladder) on the printer connector, its output mixed with the sound of the CPC.
//
// The DAC takes the levels of the connector as they are, there is no latch on the card : bits 0-6 from the data pins
// D0-D6, bit 7 from /STROBE (the data pin D7 is grounded on the CPC). /STROBE is the inverted bit 7 of the printer
// latch, so the DAC reads the latch with bit 7 inverted : a signed sample written as is gives an unsigned level.
// BUSY is not driven by the card (pull-up : high). /STROBE on the most significant bit : both schematics (v1 and v3).
//
// Digiblaster v3 (schematic of Bryce, 02.05.2010, rev 0.5, AmstradRessources/16 - Extensions/04 - Digiblaster) :
// - ladder : each pin (D0 pin 2 ... D6 pin 8, /STROBE pin 1) through 20K (R1, R3 ... R15) to a node of a chain of 10K
//   (R2 ... R14), the D0 end to ground through R16 = 10K (an exact R-2R would have 20K : D0 weighs 0.75 step, D1
//   1.875 ...), the output at the /STROBE end : a source of 10K (Thevenin) ;
// - C1 100 nF in series, the variable resistor RV1 (200K), then R17 and R18 (47K) to the left and right outputs,
//   where the sound of the CPC arrives through C2 / C3 (100 nF) : a passive mix, the same level on both channels.
// Model : the Thevenin voltage of the ladder from the pins ; C1 a high pass of time constant C1 x (10K + RV1 + R17 //
// R18), the outputs taken as nodes of low impedance (driven by the CPC) ; the level is the current into them :
// (10K + R17 // R18) / (10K + RV1 + R17 // R18) of the level with RV1 at 0. Setting "Volume" : RV1 = (100 - volume) %
// of 200K (at 0 %, still 1/7 of the full level : RV1 cannot cut the sound).
//
// PROVISIONAL (RealCpc README, 1 bis, P16) : the level with RV1 at 0 (a swing of the ladder of +-Vcc/2 gives
// +-kLevel, as the PSG at full volume) ; the outputs taken as low impedance (the impedance of the sound output of the
// CPC and of the amplifier change the level and the cut-off, not the shape).
class Digiblaster : public IPrinterDevice, public IExternalSource
{
public:
   explicit Digiblaster(SoundMixer* mixer);

   const char* Id() const override { return "digiblaster"; }
   const char* Name() const override { return "Digiblaster"; }
   const char* Description() const override { return "8 bit DAC on the printer port (bit 7 inverted) : sampled sound"; }
   Category GetCategory() const override { return Category::Sound; }

   int Settings(const Setting** settings) const override;
   std::string GetSetting(const std::string& key) const override;
   bool SetSetting(const std::string& key, const std::string& value) override;

   void Plugged(PrinterPort* port) override;
   void Unplugged() override;
   void Pins(unsigned char data, bool strobe) override { dac_ = (data & 0x7F) | (strobe ? 0x00 : 0x80); }
   bool Busy() const override { return true; }

   // Code on the ladder, 0-255 (#80 : /STROBE high, the data pins low)
   unsigned char Dac() const { return dac_; }
   // Thevenin voltage of the ladder for a code, in Vcc
   double LadderVoltage(unsigned char code) const { return ladder_[code]; }

   // Sound output (IExternalSource), called by the mixer every kMixerTick : the ladder through C1 and RV1
   static constexpr double kLevel = 0.5;
   static constexpr double kMixerTick = 8e-6;   // SoundMixer::Tick
   bool SoundOn() override { return port_ != nullptr; }
   double GetSoundVolume() override;

   // RV1, ohms
   double Rv1() const { return rv1_; }

protected:
   void SetVolume(int volume);

   SoundMixer* mixer_;
   unsigned char dac_;
   double ladder_[256];
   int volume_ = 100;
   double rv1_ = 0;
   double gain_ = 1;           // level of the current through RV1 against RV1 at 0
   double high_pass_ = 0;      // C1 : the factor of the high pass for one mixer tick
   double last_input_ = 0;
   double output_ = 0;
};
