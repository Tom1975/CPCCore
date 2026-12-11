#include "stdafx.h"
#include "Digiblaster.h"

#include <algorithm>
#include <cctype>

#include "SoundMixer.h"

namespace
{
   // Digiblaster v3
   constexpr double kR = 10e3;          // R2 ... R14, R16
   constexpr double k2R = 20e3;         // R1, R3 ... R15
   constexpr double kRv1Max = 200e3;
   constexpr double kROut = 47e3 / 2;   // R17 // R18
   constexpr double kC1 = 100e-9;

   const IDevice::Setting kDigiblasterSettings[] = {
      { "Volume", "Volume (RV1)", IDevice::Setting::Type::Integer, "100",
        "Position of the variable resistor RV1 (200K) in series with the output : 100 = 0 ohm, 0 = 200K", 0, 100,
        nullptr, nullptr },
   };
}

Digiblaster::Digiblaster(SoundMixer* mixer) : mixer_(mixer), dac_(0x80)
{
   // Thevenin source of the ladder from the D0 end : R16 to ground and the 20K of D0 ; then at each node the source
   // so far through 10K, in parallel with the 20K of the next pin. The source resistance comes out at 10K
   for (int code = 0; code < 256; code++)
   {
      double v = (code & 1) * kR / (kR + k2R);
      double r = kR * k2R / (kR + k2R);
      for (int bit = 1; bit < 8; bit++)
      {
         const double rs = r + kR;
         const double pin = (code >> bit) & 1;
         v = (v / rs + pin / k2R) / (1 / rs + 1 / k2R);
         r = rs * k2R / (rs + k2R);
      }
      ladder_[code] = v;
   }
   SetVolume(volume_);
   last_input_ = ladder_[dac_];
}

int Digiblaster::Settings(const Setting** settings) const
{
   *settings = kDigiblasterSettings;
   return static_cast<int>(sizeof kDigiblasterSettings / sizeof kDigiblasterSettings[0]);
}

std::string Digiblaster::GetSetting(const std::string& key) const
{
   return key == "Volume" ? std::to_string(volume_) : std::string();
}

bool Digiblaster::SetSetting(const std::string& key, const std::string& value)
{
   if (key != "Volume" || value.empty() || value.size() > 3
       || !std::all_of(value.begin(), value.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; }))
      return false;
   const int volume = std::stoi(value);
   if (volume > 100)
      return false;
   SetVolume(volume);
   return true;
}

void Digiblaster::SetVolume(int volume)
{
   volume_ = volume;
   rv1_ = (100 - volume) * kRv1Max / 100;
   const double r = kR + rv1_ + kROut;
   gain_ = (kR + kROut) / r;
   const double tau = kC1 * r;
   high_pass_ = tau / (tau + kMixerTick);
}

void Digiblaster::Plugged(PrinterPort* port)
{
   IPrinterDevice::Plugged(port);
   // C1 charged to the level of the pins : no click when plugged
   last_input_ = ladder_[dac_];
   output_ = 0;
   if (mixer_ != nullptr)
      mixer_->AddExternalSource(this);
}

void Digiblaster::Unplugged()
{
   if (mixer_ != nullptr)
      mixer_->RemoveExternalSource(this);
   IPrinterDevice::Unplugged();
}

double Digiblaster::GetSoundVolume()
{
   // C1 : first order high pass on the ladder voltage ; +-Vcc/2 of swing gives +-kLevel with RV1 at 0
   const double input = ladder_[dac_];
   output_ = high_pass_ * (output_ + input - last_input_);
   last_input_ = input;
   return output_ * 2 * kLevel * gain_;
}
