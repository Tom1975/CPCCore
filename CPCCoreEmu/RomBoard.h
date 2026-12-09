#pragma once

#include <string>
#include <vector>

#include "IExpansionDevice.h"

// ROM board on the expansion connector (Rombo, DK'tronics ROM box and the like) : sockets of 16 KB upper ROMs.
//
// - A latch takes the ROM number of each OUT with A13 = 0 (#DFxx), as the select latch of the CPC does.
// - A comparator per socket matches the latched number, on the bits the board decodes (8 : one number per socket ;
//   4 : the high nibble is not wired, a socket answers to 16 numbers).
// - While the upper ROM is enabled (#C000-#FFFF read with the ROM on) and the number latched is the one of a filled
//   socket, the board asserts ROMDIS : the internal ROM stays off the bus, the board drives its ROM.
// The internal ROMs, and the ROMs of the machine settings, are still there for the other numbers.
//
// The built-in board ("rom_board") has 16 sockets for the numbers 0-15, 8 bits decoded. Other boards are described
// by a device definition (DeviceDefinition.h) : number of sockets, first number, bits decoded, ROMs by default.
//
// PROVISIONAL (RealCpc README, 1 bis, P21) : a generic board ; the 4 bits decoding of some boards is taken from their
// descriptions (no board measured).
class RomBoard : public IExpansionDevice
{
public:
   static constexpr int kNbSockets = 16;      // most sockets a board has
   static constexpr unsigned int kRomSize = 0x4000;

   struct Params
   {
      std::string id = "rom_board";
      std::string name = "ROM board (16 sockets)";
      std::string description = "16 sockets of upper ROMs, selected by #DFxx (ROMDIS) : a filled socket replaces the ROM of the CPC with that number";
      unsigned int machines = kMachinesWithConnectors;
      int nb_sockets = kNbSockets;
      int first_number = 0;      // ROM number of the socket 0, the next sockets follow
      int decoded_bits = 8;      // 8 or 4
      std::vector<std::string> default_roms;   // per socket, "" for empty
   };

   RomBoard();
   explicit RomBoard(const Params& description);
   // The settings point into the board : not copied
   RomBoard(const RomBoard&) = delete;
   RomBoard& operator=(const RomBoard&) = delete;

   const char* Id() const override { return description_.id.c_str(); }
   const char* Name() const override { return description_.name.c_str(); }
   const char* Description() const override { return description_.description.c_str(); }
   Category GetCategory() const override { return Category::Memory; }
   unsigned int Machines() const override { return description_.machines; }
   int IoRanges(const IoRange** ranges) const override;

   void PowerOn() override;
   void IoWrite(unsigned short address, unsigned char data) override;
   bool GetMemoryWindow(int page, MemoryWindow& window) const override;

   // Settings : the ROM file of each socket (Socket_0 .. Socket_<n-1>)
   int Settings(const Setting** settings) const override;
   std::string GetSetting(const std::string& key) const override;
   bool SetFileSetting(const std::string& key, const std::string& path, const unsigned char* data, size_t size) override;
   std::string SettingNote(const std::string& key) const override;

   // State : the latch (the ROMs are the settings)
   bool HasState() const override { return true; }
   void SaveState(std::vector<unsigned char>& out) const override { out.push_back(latch_); }
   bool LoadState(const unsigned char* data, size_t size) override;

   // Sockets : 0 .. NbSockets() - 1. A ROM shorter than 16 KB is padded with 0.
   int NbSockets() const { return description_.nb_sockets; }
   // ROM number the socket answers to (the lowest when 4 bits are decoded)
   int SocketNumber(int socket) const { return (description_.first_number + socket) & 0xFF; }
   bool LoadSocket(int socket, const unsigned char* rom, unsigned int size, const std::string& source = std::string());
   void ClearSocket(int socket);
   bool IsFilled(int socket) const { return ValidSocket(socket) && filled_[socket]; }
   const std::string& Source(int socket) const;
   const unsigned char* Rom(int socket) const { return ValidSocket(socket) ? roms_[socket].data() : nullptr; }
   // Name of the ROM, from its header (the first name of its command table), empty if none
   std::string RomName(int socket) const;

   unsigned char Latch() const { return latch_; }
   void SetLatch(unsigned char latch);
   // The socket the latch selects (filled or not), -1 for none
   int SelectedSocket() const;

protected:
   bool ValidSocket(int socket) const { return socket >= 0 && socket < description_.nb_sockets; }
   bool Selected() const
   {
      const int socket = SelectedSocket();
      return socket >= 0 && filled_[socket];
   }
   int SocketOf(const std::string& key) const;
   void BuildSettings();

   Params description_;
   unsigned char decode_mask_;
   std::vector<std::vector<unsigned char>> roms_;
   std::vector<bool> filled_;
   std::vector<std::string> source_;
   unsigned char latch_;

   // Settings, with the strings they point to
   std::vector<std::string> setting_keys_;
   std::vector<std::string> setting_labels_;
   std::vector<Setting> settings_;
};
