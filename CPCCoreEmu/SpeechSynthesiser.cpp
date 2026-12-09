#include "stdafx.h"
#include "SpeechSynthesiser.h"

#include <cstdio>

#include "StateStream.h"

namespace
{
   const IDevice::Setting kSpeechSettings[] = {
      { "Rom", "SP0256 ROM", IDevice::Setting::Type::File, "SP0256-AL2.BIN",
        "Internal ROM of the SP0256-AL2 (2 KB : the 64 allophones), dumped from the chip", 0, 0, nullptr,
        "*.bin;*.rom" },
   };

   // SSA-1 : A10, A4, A0 low (#FBEE, #FAEE)
   const IExpansionDevice::IoRange kSsa1Ranges[] = { { 0x0411, 0x0000 } };
   // DK'tronics : #FBFE
   const IExpansionDevice::IoRange kDkRanges[] = { { 0xFFFF, 0xFBFE } };

   constexpr unsigned int kStateVersion = 1;
}

int SpeechSynthesiser::Settings(const Setting** settings) const
{
   *settings = kSpeechSettings;
   return static_cast<int>(sizeof kSpeechSettings / sizeof kSpeechSettings[0]);
}

std::string SpeechSynthesiser::GetSetting(const std::string& key) const
{
   return key == "Rom" ? rom_path_ : std::string();
}

bool SpeechSynthesiser::SetFileSetting(const std::string& key, const std::string& path, const unsigned char* data,
                                       size_t size)
{
   if (key != "Rom")
      return false;
   const bool ok = chip_.SetRom(data, size);
   rom_path_ = ok ? path : std::string();
   return ok || data == nullptr || size == 0;
}

std::string SpeechSynthesiser::SettingNote(const std::string& key) const
{
   if (key != "Rom")
      return std::string();
   if (!chip_.HasRom())
      return "no ROM : the chip says nothing";
   if (chip_.RomCrc32() != Sp0256::kRomCrc32)
   {
      char note[64];
      snprintf(note, sizeof note, "not the AL2 ROM known (CRC %08X)", chip_.RomCrc32());
      return note;
   }
   return std::string();
}

void SpeechSynthesiser::PowerOn()
{
   chip_.Reset();
   tick_remainder_ = 0;
}

unsigned int SpeechSynthesiser::Tick()
{
   // The next event of the chip, its clocks converted to 4 MHz ticks (the remainder carried : no drift)
   const unsigned int product = chip_.Step() * ticks_per_sample_ + tick_remainder_;
   tick_remainder_ = product % Sp0256::kClockDivider;
   return product / Sp0256::kClockDivider;
}

void SpeechSynthesiser::SaveState(std::vector<unsigned char>& out) const
{
   StateWriter state(out);
   state.U8(kStateVersion);
   chip_.SaveState(state);
   state.U32(tick_remainder_);
}

bool SpeechSynthesiser::LoadState(const unsigned char* data, size_t size)
{
   StateReader state(data, size);
   if (state.U8() != kStateVersion)
      return false;
   if (!chip_.LoadState(state))
      return false;
   const unsigned int remainder = state.U32();
   if (!state.Ok() || remainder >= Sp0256::kClockDivider)
      return false;
   tick_remainder_ = remainder;
   return true;
}

///////////////////////////////////////////////////
// Amstrad SSA-1

int AmstradSsa1::IoRanges(const IoRange** ranges) const
{
   *ranges = kSsa1Ranges;
   return 1;
}

void AmstradSsa1::IoWrite(unsigned short address, unsigned char data)
{
   if ((address & 0x0411) == 0)
      chip_.Load(data);
}

bool AmstradSsa1::IoRead(unsigned short address, unsigned char& data)
{
   if ((address & 0x0411) != 0)
      return false;
   data = static_cast<unsigned char>(0x3F | (chip_.Sby() ? 0x80 : 0) | (chip_.Lrq() ? 0x40 : 0));
   return true;
}

///////////////////////////////////////////////////
// DK'tronics

int DkTronicsSpeech::IoRanges(const IoRange** ranges) const
{
   *ranges = kDkRanges;
   return 1;
}

void DkTronicsSpeech::IoWrite(unsigned short address, unsigned char data)
{
   if (address == 0xFBFE)
      chip_.Load(data & 0x3F);
}

bool DkTronicsSpeech::IoRead(unsigned short address, unsigned char& data)
{
   if (address != 0xFBFE)
      return false;
   data = static_cast<unsigned char>(0x7F | (chip_.Lrq() ? 0x80 : 0));
   return true;
}
