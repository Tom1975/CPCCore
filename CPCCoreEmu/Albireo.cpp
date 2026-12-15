#include "stdafx.h"
#include "Albireo.h"

namespace
{
   const IDevice::Setting kAlbireoSettings[] = {
      { "SdCard", "microSD card", IDevice::Setting::Type::Folder, "",
        "Host folder seen as the microSD card (drive SD: of UniDOS)", 0, 0, nullptr, nullptr },
      { "SdImage", "microSD card image", IDevice::Setting::Type::Image, "",
        "Raw image of a microSD card with its FAT (drive SD: of UniDOS) ; replaces the folder of the slot", 0, 0,
        nullptr, "*.img;*.bin;*.*" },
      { "UsbKey", "USB key", IDevice::Setting::Type::Folder, "",
        "Host folder seen as the USB mass storage (drive UMS: of UniDOS)", 0, 0, nullptr, nullptr },
      { "UsbImage", "USB key image", IDevice::Setting::Type::Image, "",
        "Raw image of a USB key : its sectors (SymbOS and its FAT driver) and the files of its FAT (drive UMS: of "
        "UniDOS) ; replaces the folder of the USB port",
        0, 0, nullptr, "*.img;*.bin;*.*" },
      { "UsbPort", "USB port", IDevice::Setting::Type::Choice, "Storage",
        "What is in the USB port : the USB key (folder or image) or a USB mouse moved by the mouse of the host (SymbOS, "
        "FutureOS)",
        0, 0, "Storage|Mouse", nullptr },
      { "Address", "I/O address", IDevice::Setting::Type::Choice, "#FE80",
        "Solder jumpers JP2 / JP3 : #FE40 for a second Albireo", 0, 0, "#FE80|#FE40", nullptr },
      { "ResetWithCpc", "Reset with the CPC", IDevice::Setting::Type::Bool, "1",
        "DIP switch S2 : the CH376 is reset by the reset of the CPC", 0, 1, nullptr, nullptr },
   };

   // Both places of the jumpers : the card checks the one selected
   const IExpansionDevice::IoRange kAlbireoRanges[] = { { 0xFFFE, 0xFE80 }, { 0xFFFE, 0xFE40 } };

   // The setting of each medium : paths_ index
   enum Source { kSdFolder, kUsbFolder, kUsbImage, kSdImage, kNbSources };

   int SourceOf(const std::string& key)
   {
      if (key == "SdCard") return kSdFolder;
      if (key == "UsbKey") return kUsbFolder;
      if (key == "UsbImage") return kUsbImage;
      if (key == "SdImage") return kSdImage;
      return -1;
   }

   Ch376::Medium MediumOf(int source)
   {
      return source == kSdFolder || source == kSdImage ? Ch376::kSdCard : Ch376::kUsb;
   }
}

int Albireo::Settings(const Setting** settings) const
{
   *settings = kAlbireoSettings;
   return static_cast<int>(sizeof kAlbireoSettings / sizeof kAlbireoSettings[0]);
}

std::string Albireo::GetSetting(const std::string& key) const
{
   const int source = SourceOf(key);
   if (source >= 0) return paths_[source];
   if (key == "Address") return base_ == 0xFE80 ? "#FE80" : "#FE40";
   if (key == "ResetWithCpc") return reset_with_cpc_ ? "1" : "0";
   if (key == "UsbPort") return mouse_in_port_ ? "Mouse" : "Storage";
   return std::string();
}

bool Albireo::SetSetting(const std::string& key, const std::string& value)
{
   if (key == "Address" && (value == "#FE80" || value == "#FE40"))
   {
      base_ = (value == "#FE80") ? 0xFE80 : 0xFE40;
      return true;
   }
   if (key == "UsbPort" && (value == "Storage" || value == "Mouse"))
   {
      mouse_in_port_ = value == "Mouse";
      ch376_.SetUsbDevice(mouse_in_port_ ? &mouse_ : nullptr);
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
   // A folder or an image : the last one set is in the slot / the port. The SD card mode of the CH376 has the file
   // commands only : its image needs a FAT.
   const int source = SourceOf(key);
   if (source < 0 || (storage != nullptr && (source == kUsbImage ? !storage->HasSectors() : !storage->HasFiles())))
      return false;
   paths_[source] = storage != nullptr ? path : std::string();
   const Ch376::Medium medium = MediumOf(source);
   if (storage == nullptr && in_port_[medium] != source)
      return true;   // not the one in the port : nothing removed
   in_port_[medium] = storage != nullptr ? source : -1;
   ch376_.SetMedium(medium, std::move(storage));
   return true;
}

std::string Albireo::SettingNote(const std::string& key) const
{
   const int source = SourceOf(key);
   if (source < 0) return std::string();
   const Ch376::Medium medium = MediumOf(source);
   if (paths_[source].empty()) return "empty";
   if (medium == Ch376::kUsb && mouse_in_port_) return "not used : the mouse is in the USB port";
   if (in_port_[medium] != source)
      return medium == Ch376::kUsb ? "not used : the other medium is in the USB port"
                                   : "not used : the other medium is in the microSD slot";
   const IHostStorage* storage = ch376_.GetMedium(medium);
   if (storage == nullptr) return "empty";
   std::string note = storage->IsReadOnly() ? "write protected" : std::string();
   if (storage->HasSectors() && !storage->HasFiles()) note += std::string(note.empty() ? "" : ", ") + "no FAT : sectors only";
   return note;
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
