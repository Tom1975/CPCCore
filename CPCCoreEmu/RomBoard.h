#pragma once

#include <string>

#include "IExpansionDevice.h"

// ROM board on the expansion connector (Rombo, DK'tronics ROM box and the like) : sockets of 16 KB upper ROMs.
//
// - A latch takes the ROM number of each OUT with A13 = 0 (#DFxx), as the select latch of the CPC does.
// - While the upper ROM is enabled (#C000-#FFFF read with the ROM on) and the number latched is the one of a filled
//   socket, the board asserts ROMDIS : the internal ROM stays off the bus, the board drives its ROM.
// The internal ROMs, and the ROMs of the machine settings, are still there for the other numbers.
//
// PROVISIONAL (RealCpc README, 1 bis, P21) : a generic board ; it decodes the 8 bits of the ROM number (some boards
// decode 4 bits only, their ROMs answer to 16 numbers).
class RomBoard : public IExpansionDevice
{
public:
   static constexpr int kNbSockets = 16;
   static constexpr unsigned int kRomSize = 0x4000;

   RomBoard();

   const char* Id() const override { return "rom_board"; }
   const char* Name() const override { return "ROM board (16 sockets)"; }
   const char* Description() const override { return "16 sockets of upper ROMs, selected by #DFxx (ROMDIS) : a filled socket replaces the ROM of the CPC with that number"; }
   Category GetCategory() const override { return Category::Memory; }
   // Settings : the ROM file of each socket (Socket_0 .. Socket_15)
   int Settings(const Setting** settings) const override;
   std::string GetSetting(const std::string& key) const override;
   bool SetFileSetting(const std::string& key, const std::string& path, const unsigned char* data, size_t size) override;
   std::string SettingNote(const std::string& key) const override;
   int IoRanges(const IoRange** ranges) const override;

   void PowerOn() override;
   void IoWrite(unsigned short address, unsigned char data) override;
   bool GetMemoryWindow(int page, MemoryWindow& window) const override;

   // Sockets : number 0-15. A ROM shorter than 16 KB is padded with 0.
   bool LoadSocket(int socket, const unsigned char* rom, unsigned int size, const std::string& source = std::string());
   void ClearSocket(int socket);
   bool IsFilled(int socket) const { return socket >= 0 && socket < kNbSockets && filled_[socket]; }
   const std::string& Source(int socket) const { return source_[socket & (kNbSockets - 1)]; }
   const unsigned char* Rom(int socket) const { return roms_[socket & (kNbSockets - 1)]; }
   // Name of the ROM, from its header (the first name of its command table), empty if none
   std::string RomName(int socket) const;

   unsigned char Latch() const { return latch_; }
   void SetLatch(unsigned char latch);

protected:
   bool Selected() const { return latch_ < kNbSockets && filled_[latch_]; }

   unsigned char roms_[kNbSockets][kRomSize];
   bool filled_[kNbSockets];
   std::string source_[kNbSockets];
   unsigned char latch_;
};
