#include "stdafx.h"
#include "HackIt.h"
#include "ExpansionPort.h"

#include <algorithm>
#include <cctype>
#include <cstring>

#include "HackItV7.rom.h"

namespace
{
   // Every OUT with A13 = 0 : the ROM select
   const IExpansionDevice::IoRange kRomSelect[] = { { 0x2000, 0x0000 } };

   const IDevice::Setting kHackItSettings[] = {
      { "Switch", "Switch ON", IDevice::Setting::Type::Bool, "1",
        "ON : the EPROM answers to its ROM number ; OFF : the card is off the bus (the BASIC starts)", 0, 0, nullptr,
        nullptr },
      { "RomNumber", "ROM number", IDevice::Setting::Type::Integer, "0",
        "Upper ROM number the EPROM answers to : 0 runs it in place of the BASIC at reset", 0, 255, nullptr, nullptr },
      { "Rom", "EPROM", IDevice::Setting::Type::File, "",
        "16 KB image of the EPROM (HackIt / Le Hackeur) ; empty : HackIt V7 built in", 0, 0, nullptr, "*.rom;*.bin" },
   };

   const IDevice::Button kHackItButtons[] = {
      { "Reset", "RESET", "Pulls /RESET : the CPC restarts, its RAM kept, and HackIt takes over (switch ON)" },
   };

   bool Digits(const std::string& value)
   {
      return !value.empty() && value.size() <= 3
             && std::all_of(value.begin(), value.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; });
   }
}

HackIt::HackIt() : rom_(kRomSize, 0)
{
   LoadBuiltInRom();
}

void HackIt::LoadBuiltInRom()
{
   std::fill(rom_.begin(), rom_.end(), 0);
   memcpy(rom_.data(), HackitROMV07, std::min<size_t>(sizeof HackitROMV07, kRomSize));
}

template <typename Change> void HackIt::Update(Change change)
{
   const bool was = Selected();
   change();
   if (port_ != nullptr && was != Selected())
      port_->UpdateMemory();
}

int HackIt::IoRanges(const IoRange** ranges) const
{
   *ranges = kRomSelect;
   return 1;
}

void HackIt::PowerOn()
{
   // The latch powers up with any value : 0, the firmware selects a ROM before reading one
   Update([this] { latch_ = 0; });
}

void HackIt::IoWrite(unsigned short address, unsigned char data)
{
   if ((address & 0x2000) == 0)
      Update([this, data] { latch_ = data; });
}

bool HackIt::GetMemoryWindow(int page, MemoryWindow& window) const
{
   if (page != 3 || !Selected())
      return false;
   window.rom_dis = true;
   window.read = const_cast<unsigned char*>(rom_.data());
   return true;
}

int HackIt::Settings(const Setting** settings) const
{
   *settings = kHackItSettings;
   return static_cast<int>(sizeof kHackItSettings / sizeof kHackItSettings[0]);
}

std::string HackIt::GetSetting(const std::string& key) const
{
   if (key == "Switch") return switch_on_ ? "1" : "0";
   if (key == "RomNumber") return std::to_string(number_);
   if (key == "Rom") return rom_path_;
   return std::string();
}

bool HackIt::SetSetting(const std::string& key, const std::string& value)
{
   if (key == "Switch")
   {
      if (value != "0" && value != "1")
         return false;
      Update([this, value] { switch_on_ = value == "1"; });
      return true;
   }
   if (key != "RomNumber" || !Digits(value))
      return false;
   const int number = std::stoi(value);
   if (number > 255)
      return false;
   Update([this, number] { number_ = number; });
   return true;
}

bool HackIt::SetFileSetting(const std::string& key, const std::string& path, const unsigned char* data, size_t size)
{
   if (key != "Rom")
      return false;
   if (data == nullptr || size == 0)
   {
      // No file : the V7 built in
      LoadBuiltInRom();
      rom_path_.clear();
   }
   else
   {
      // A ROM saved by AMSDOS starts with its 128-byte header (checksum of bytes 0-66 in 67-68) : the ROM follows
      if (size > 128)
      {
         unsigned int sum = 0;
         for (int i = 0; i < 67; i++) sum += data[i];
         if ((sum & 0xFFFF) == static_cast<unsigned int>(data[67] | (data[68] << 8)) && sum != 0)
         {
            data += 128;
            size -= 128;
         }
      }
      std::fill(rom_.begin(), rom_.end(), 0);
      memcpy(rom_.data(), data, std::min<size_t>(size, kRomSize));
      rom_path_ = path;
   }
   if (port_ != nullptr && Selected())
      port_->UpdateMemory();
   return data != nullptr || path.empty();
}

std::string HackIt::SettingNote(const std::string& key) const
{
   if (key == "Rom" && rom_path_.empty())
      return "HackIt V7 built in";
   return std::string();
}

int HackIt::Buttons(const Button** buttons) const
{
   *buttons = kHackItButtons;
   return static_cast<int>(sizeof kHackItButtons / sizeof kHackItButtons[0]);
}

bool HackIt::PressButton(const std::string& key)
{
   if (key != "Reset" || port_ == nullptr)
      return false;
   port_->PulseReset();
   return true;
}

bool HackIt::LoadState(const unsigned char* data, size_t size)
{
   if (size != 1)
      return false;
   Update([this, data] { latch_ = data[0]; });
   return true;
}
