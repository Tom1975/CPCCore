#include "stdafx.h"
#include "Albireo.h"

namespace
{
   const IDevice::Setting kAlbireoSettings[] = {
      { "SdCard", "microSD card", IDevice::Setting::Type::Folder, "",
        "Host folder seen as the microSD card (drive SD: of UniDOS)", 0, 0, nullptr, nullptr },
      { "UsbKey", "USB key", IDevice::Setting::Type::Folder, "",
        "Host folder seen as the USB mass storage (drive UMS: of UniDOS)", 0, 0, nullptr, nullptr },
      { "Address", "I/O address", IDevice::Setting::Type::Choice, "#FE80",
        "Solder jumpers JP2 / JP3 : #FE40 for a second Albireo", 0, 0, "#FE80|#FE40", nullptr },
      { "ResetWithCpc", "Reset with the CPC", IDevice::Setting::Type::Bool, "1",
        "DIP switch S2 : the CH376 is reset by the reset of the CPC", 0, 1, nullptr, nullptr },
   };

   // Both places of the jumpers : the card checks the one selected
   const IExpansionDevice::IoRange kAlbireoRanges[] = { { 0xFFFE, 0xFE80 }, { 0xFFFE, 0xFE40 } };

   int MediumOf(const std::string& key)
   {
      if (key == "SdCard") return Ch376::kSdCard;
      if (key == "UsbKey") return Ch376::kUsb;
      return -1;
   }
}

int Albireo::Settings(const Setting** settings) const
{
   *settings = kAlbireoSettings;
   return static_cast<int>(sizeof kAlbireoSettings / sizeof kAlbireoSettings[0]);
}

std::string Albireo::GetSetting(const std::string& key) const
{
   const int medium = MediumOf(key);
   if (medium >= 0) return paths_[medium];
   if (key == "Address") return base_ == 0xFE80 ? "#FE80" : "#FE40";
   if (key == "ResetWithCpc") return reset_with_cpc_ ? "1" : "0";
   return std::string();
}

bool Albireo::SetSetting(const std::string& key, const std::string& value)
{
   if (key == "Address" && (value == "#FE80" || value == "#FE40"))
   {
      base_ = (value == "#FE80") ? 0xFE80 : 0xFE40;
      return true;
   }
   if (key == "ResetWithCpc" && (value == "0" || value == "1"))
   {
      reset_with_cpc_ = (value == "1");
      return true;
   }
   return false;
}

bool Albireo::SetStorageSetting(const std::string& key, const std::string& path, std::unique_ptr<IHostStorage> storage)
{
   const int medium = MediumOf(key);
   if (medium < 0 || (storage != nullptr && !storage->HasFiles()))
      return false;
   paths_[medium] = storage != nullptr ? path : std::string();
   ch376_.SetMedium(static_cast<Ch376::Medium>(medium), std::move(storage));
   return true;
}

std::string Albireo::SettingNote(const std::string& key) const
{
   const int medium = MediumOf(key);
   if (medium < 0) return std::string();
   const IHostStorage* storage = ch376_.GetMedium(static_cast<Ch376::Medium>(medium));
   if (storage == nullptr) return "empty";
   return storage->IsReadOnly() ? "write protected" : std::string();
}

int Albireo::IoRanges(const IoRange** ranges) const
{
   *ranges = kAlbireoRanges;
   return 2;
}

void Albireo::Reset()
{
   if (reset_with_cpc_)
      ch376_.HardReset();
}

unsigned int Albireo::Tick()
{
   // The firmware of the CH376 counts its times in microseconds : 4 ticks of the 4 MHz clock
   ch376_.Tick1us();
   return 4;
}

void Albireo::IoWrite(unsigned short address, unsigned char data)
{
   if ((address & 0xFFFE) != base_)
      return;
   if (address & 1)
      ch376_.WriteCommand(data);
   else
      ch376_.WriteData(data);
}

bool Albireo::IoRead(unsigned short address, unsigned char& data)
{
   if ((address & 0xFFFE) != base_)
      return false;
   data = (address & 1) ? ch376_.ReadStatus() : ch376_.ReadData();
   return true;
}
