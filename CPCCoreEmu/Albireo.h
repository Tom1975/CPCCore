#pragma once

#include "IExpansionDevice.h"
#include "Ch376.h"
#include "UsbMouse.h"

// Albireo 2.0 : microSD and USB host card (CPCWiki "Albireo", oldid 126970 ; docs/PERIPHERALS.md in SugarboxV2).
//
// - A CH376 (Ch376.h) on its 8-bit parallel port : PCS# from a full decode of A15-A1 (no mirror), A0 of the CPC on
//   its A0. #FE80 : data (read / write), #FE81 : command (write) and status (read). The solder jumpers JP2 / JP3 move
//   it to #FE40 / #FE41 (a second card) : setting "Address".
// - The microSD slot and the USB port : two host folders (settings "SdCard" and "UsbKey"), the CH376 takes the one of
//   its mode (03H : SD card, 04H-07H : USB host). The USB port can hold an image instead (setting "UsbImage"), read by
//   sectors (DISK_READ / DISK_WRITE) by a driver with its own FAT (SymbOS).
// - Or a USB mouse in the USB port (setting "UsbPort") : a HID mouse (UsbMouse.h) that the drivers of SymbOS,
//   FutureOS or the BASIC one of the Albireo manual drive with the USB transactions of the CH376 ; the mouse of the
//   host moves it. The key settings are kept, not used.
// - DIP switch S2 : the CH376 is reset with the CPC (RSTI on /RESET), setting "ResetWithCpc".
// - Version 1.x had a UART (#FEB0-#FEB7) that also gathered the interrupts ; it is not on the 2.0, and how the 2.0
//   routes INT# of the CH376 is not known (CPCWiki) : INT# is not wired to the CPC, the drivers (UniDOS) poll the
//   status port.
// - The CPC side is software : UniDOS and its Albireo node in ROM (a ROM board), or SymbOS.
class Albireo : public IExpansionDevice
{
public:
   const char* Id() const override { return "albireo"; }
   const char* Name() const override { return "Albireo"; }
   const char* Description() const override
   {
      return "microSD and USB storage or USB mouse (CH376, #FE80-#FE81) : host folders or images ; needs UniDOS and its "
             "Albireo node in ROM, or SymbOS";
   }
   Category GetCategory() const override { return Category::Storage; }

   int Settings(const Setting** settings) const override;
   std::string GetSetting(const std::string& key) const override;
   bool SetSetting(const std::string& key, const std::string& value) override;
   bool SetStorageSetting(const std::string& key, const std::string& path, std::unique_ptr<IHostStorage> storage) override;
   std::string SettingNote(const std::string& key) const override;

   int IoRanges(const IoRange** ranges) const override;
   void PowerOn() override
   {
      ch376_.PowerOn();
      mouse_.BusReset();
   }
   void Reset() override;
   unsigned int Tick() override;
   void IoWrite(unsigned short address, unsigned char data) override;
   bool IoRead(unsigned short address, unsigned char& data) override;

   // State : the CH376 (the address, the switch and the media are settings)
   bool HasState() const override { return true; }
   void SaveState(std::vector<unsigned char>& out) const override { ch376_.SaveState(out); }
   bool LoadState(const unsigned char* data, size_t size) override { return ch376_.LoadState(data, size); }

   Ch376& Chip() { return ch376_; }
   UsbMouse& Mouse() { return mouse_; }
   // The mouse when it is in the USB port, nullptr otherwise
   IHostMouse* PluggedMouse() { return mouse_in_port_ ? &mouse_ : nullptr; }
   // A15-A1 of the CH376 (#FE80 or #FE40)
   unsigned short Base() const { return base_; }

private:
   Ch376 ch376_;
   UsbMouse mouse_;
   bool mouse_in_port_ = false;
   unsigned short base_ = 0xFE80;
   bool reset_with_cpc_ = true;
   // Paths of the settings SdCard, UsbKey, UsbImage ; the setting whose medium is in each port (-1 : none)
   std::string paths_[4];
   int in_port_[Ch376::kNbMedia] = { -1, -1 };
};
