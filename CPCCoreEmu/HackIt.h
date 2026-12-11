#pragma once

#include <string>
#include <vector>

#include "IExpansionDevice.h"

// HackIt / Le Hackeur (Siren Software, 1989 ; Duchet Computers in France) : a 16 KB EPROM on the expansion connector,
// an ON / OFF switch and a RESET push button. No RAM and no NMI : the ROM (V7 : a foreground ROM "HACKIT", text at
// #0066, no RETN) takes the CPC over through the reset of the firmware, which keeps the user RAM.
//
// Model :
// - a latch takes the data bus on every OUT with A13 = 0 (#DFxx, the ROM select of the Gate Array), a comparator
//   checks it against the number of the card ; when they match and the switch is ON, the card asserts ROMDIS on the
//   upper ROM page (#C000-#FFFF) and drives its EPROM there ;
// - number 0 by default : the firmware starts the foreground ROM 0 at reset, so HackIt runs in place of the BASIC
//   (checked : the firmware enters #C010 of the V7 at power on) ; the switch OFF gives the BASIC back ;
// - RESET pulls /RESET of the connector (the reset of the CPC, the RAM kept).
// The ROM it calls AMSDOS from (KL INIT BACK at #EBE9 : its DISC command) is not initialised by the firmware here :
// a foreground ROM 0 does not walk the background ROMs.
//
// PROVISIONAL (RealCpc README, 1 bis, P28) : the bits of the number the comparator decodes (all 8 here), the number
// of the card (0, a setting), the latch not cleared by /RESET (the firmware writes it before reading a ROM).
class HackIt : public IExpansionDevice
{
public:
   static constexpr unsigned int kRomSize = 0x4000;

   HackIt();

   const char* Id() const override { return "hackit"; }
   const char* Name() const override { return "HackIt / Le Hackeur"; }
   const char* Description() const override
   {
      return "Siren Software HackIt : 16 KB EPROM in place of an upper ROM (0 : instead of the BASIC), ON / OFF switch, "
             "RESET button";
   }
   Category GetCategory() const override { return Category::Other; }
   int IoRanges(const IoRange** ranges) const override;

   void PowerOn() override;
   void IoWrite(unsigned short address, unsigned char data) override;
   bool GetMemoryWindow(int page, MemoryWindow& window) const override;

   int Settings(const Setting** settings) const override;
   std::string GetSetting(const std::string& key) const override;
   bool SetSetting(const std::string& key, const std::string& value) override;
   bool SetFileSetting(const std::string& key, const std::string& path, const unsigned char* data, size_t size) override;
   std::string SettingNote(const std::string& key) const override;

   int Buttons(const Button** buttons) const override;
   bool PressButton(const std::string& key) override;

   // State : the latch (the switch, the number and the ROM are settings)
   bool HasState() const override { return true; }
   void SaveState(std::vector<unsigned char>& out) const override { out.push_back(latch_); }
   bool LoadState(const unsigned char* data, size_t size) override;

   unsigned char Latch() const { return latch_; }
   bool SwitchOn() const { return switch_on_; }
   int Number() const { return number_; }
   const unsigned char* Rom() const { return rom_.data(); }
   // The card drives the upper ROM page now
   bool Selected() const { return switch_on_ && latch_ == number_; }

protected:
   // The latch, the switch or the number changed : ROMDIS follows
   template <typename Change> void Update(Change change);
   void LoadBuiltInRom();

   std::vector<unsigned char> rom_;
   std::string rom_path_;
   unsigned char latch_ = 0;
   bool switch_on_ = true;
   int number_ = 0;
};
