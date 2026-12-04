#pragma once

#include "IPrinterDevice.h"
#include "ISound.h"

class SoundMixer;

// Digiblaster : an 8 bits DAC (resistor ladder) on the printer connector, its output mixed with the sound of the CPC.
//
// The DAC takes the levels of the connector as they are, there is no latch on the card : bits 0-6 from the data pins
// D0-D6, bit 7 from /STROBE (the data pin D7 is grounded on the CPC). /STROBE is the inverted bit 7 of the printer
// latch, so the DAC reads the latch with bit 7 inverted : a signed sample written as is gives an unsigned level.
// BUSY is not driven by the card (pull-up : high).
//
// PROVISIONAL (RealCpc README, 1 bis, P16) : the bit 7 wiring (from /STROBE) and the mixing level against the PSG.
class Digiblaster : public IPrinterDevice, public IExternalSource
{
public:
   explicit Digiblaster(SoundMixer* mixer) : mixer_(mixer), dac_(0x80) {}

   const char* Id() const override { return "digiblaster"; }
   const char* Name() const override { return "Digiblaster"; }
   const char* Description() const override { return "8 bit DAC on the printer port (bit 7 inverted) : sampled sound"; }
   Category GetCategory() const override { return Category::Sound; }

   void Plugged(PrinterPort* port) override;
   void Unplugged() override;
   void Pins(unsigned char data, bool strobe) override { dac_ = (data & 0x7F) | (strobe ? 0x00 : 0x80); }
   bool Busy() const override { return true; }

   // Level of the DAC, 0-255 (#80 : middle)
   unsigned char Dac() const { return dac_; }

   // Sound output (IExternalSource) : -kLevel .. +kLevel around the middle of the ladder
   static constexpr double kLevel = 0.5;
   bool SoundOn() override { return port_ != nullptr; }
   double GetSoundVolume() override { return (static_cast<int>(dac_) - 0x80) * (kLevel / 128.0); }

protected:
   SoundMixer* mixer_;
   unsigned char dac_;
};
