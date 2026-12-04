#include "stdafx.h"
#include "RomBoard.h"
#include "ExpansionPort.h"

#include <cstring>

namespace
{
// Every OUT with A13 = 0 : the ROM select latch
const IExpansionDevice::IoRange kRomSelect[] = { { 0x2000, 0x0000 } };
}

RomBoard::RomBoard() : latch_(0)
{
   memset(roms_, 0, sizeof(roms_));
   memset(filled_, 0, sizeof(filled_));
}

int RomBoard::IoRanges(const IoRange** ranges) const
{
   *ranges = kRomSelect;
   return 1;
}

void RomBoard::PowerOn()
{
   // The latch powers up with any value : 0, the firmware selects a ROM before reading one
   SetLatch(0);
}

void RomBoard::IoWrite(unsigned short address, unsigned char data)
{
   if ((address & 0x2000) == 0)
      SetLatch(data);
}

void RomBoard::SetLatch(unsigned char latch)
{
   const bool was_selected = Selected();
   const unsigned char previous = latch_;
   latch_ = latch;
   // ROMDIS, or the ROM it drives, changes : the memory map follows
   if (port_ != nullptr && (was_selected || Selected()) && previous != latch_)
      port_->UpdateMemory();
}

bool RomBoard::GetMemoryWindow(int page, MemoryWindow& window) const
{
   if (page != 3 || !Selected())
      return false;
   window.rom_dis = true;
   window.read = const_cast<unsigned char*>(roms_[latch_]);
   return true;
}

bool RomBoard::LoadSocket(int socket, const unsigned char* rom, unsigned int size, const std::string& source)
{
   if (socket < 0 || socket >= kNbSockets || rom == nullptr || size == 0)
      return false;
   memset(roms_[socket], 0, kRomSize);
   memcpy(roms_[socket], rom, size < kRomSize ? size : kRomSize);
   filled_[socket] = true;
   source_[socket] = source;
   if (port_ != nullptr && latch_ == socket)
      port_->UpdateMemory();
   return true;
}

void RomBoard::ClearSocket(int socket)
{
   if (socket < 0 || socket >= kNbSockets)
      return;
   filled_[socket] = false;
   source_[socket].clear();
   memset(roms_[socket], 0, kRomSize);
   if (port_ != nullptr && latch_ == socket)
      port_->UpdateMemory();
}

std::string RomBoard::RomName(int socket) const
{
   if (!IsFilled(socket))
      return std::string();
   const unsigned char* rom = roms_[socket];
   // Header : type (0 foreground, 1 background, 2 extension), mark, version, modification, then the address of the
   // command name table ; names end with bit 7 set on their last character
   if (rom[0] > 2 && rom[0] != 0x80)
      return std::string();
   const unsigned int table = rom[4] | (rom[5] << 8);
   if (table < 0xC000 || table >= 0xC000 + kRomSize)
      return std::string();
   std::string name;
   for (unsigned int at = table - 0xC000; at < kRomSize && name.size() < 16; at++)
   {
      const unsigned char c = rom[at];
      if (c == 0) break;
      name += static_cast<char>(c & 0x7F);
      if (c & 0x80) break;
   }
   for (char c : name)
      if (c < 0x20 || c > 0x7E) return std::string();
   return name;
}

///////////////////////////////////////////////////
// Settings : the ROM file of each socket

namespace
{
   using Type = IDevice::Setting::Type;
   const char kSocketHelp[] = "16 KB upper ROM (a shorter file is padded with 0) ; reset the CPC to run its init";
   const char kRomFilter[] = "*.rom;*.bin";
   const IDevice::Setting kSocketSettings[RomBoard::kNbSockets] = {
   { "Socket_0", "Socket 0", Type::File, "", kSocketHelp, 0, 0, nullptr, kRomFilter },
   { "Socket_1", "Socket 1", Type::File, "", kSocketHelp, 0, 0, nullptr, kRomFilter },
   { "Socket_2", "Socket 2", Type::File, "", kSocketHelp, 0, 0, nullptr, kRomFilter },
   { "Socket_3", "Socket 3", Type::File, "", kSocketHelp, 0, 0, nullptr, kRomFilter },
   { "Socket_4", "Socket 4", Type::File, "", kSocketHelp, 0, 0, nullptr, kRomFilter },
   { "Socket_5", "Socket 5", Type::File, "", kSocketHelp, 0, 0, nullptr, kRomFilter },
   { "Socket_6", "Socket 6", Type::File, "", kSocketHelp, 0, 0, nullptr, kRomFilter },
   { "Socket_7", "Socket 7", Type::File, "", kSocketHelp, 0, 0, nullptr, kRomFilter },
   { "Socket_8", "Socket 8", Type::File, "", kSocketHelp, 0, 0, nullptr, kRomFilter },
   { "Socket_9", "Socket 9", Type::File, "", kSocketHelp, 0, 0, nullptr, kRomFilter },
   { "Socket_10", "Socket 10", Type::File, "", kSocketHelp, 0, 0, nullptr, kRomFilter },
   { "Socket_11", "Socket 11", Type::File, "", kSocketHelp, 0, 0, nullptr, kRomFilter },
   { "Socket_12", "Socket 12", Type::File, "", kSocketHelp, 0, 0, nullptr, kRomFilter },
   { "Socket_13", "Socket 13", Type::File, "", kSocketHelp, 0, 0, nullptr, kRomFilter },
   { "Socket_14", "Socket 14", Type::File, "", kSocketHelp, 0, 0, nullptr, kRomFilter },
   { "Socket_15", "Socket 15", Type::File, "", kSocketHelp, 0, 0, nullptr, kRomFilter }
   };

   // "Socket_<n>" -> n, -1 for another key
   int SocketOf(const std::string& key)
   {
      for (int socket = 0; socket < RomBoard::kNbSockets; socket++)
         if (key == kSocketSettings[socket].key) return socket;
      return -1;
   }
}

int RomBoard::Settings(const Setting** settings) const
{
   *settings = kSocketSettings;
   return kNbSockets;
}

std::string RomBoard::GetSetting(const std::string& key) const
{
   const int socket = SocketOf(key);
   return socket < 0 ? std::string() : source_[socket];
}

bool RomBoard::SetFileSetting(const std::string& key, const std::string& path, const unsigned char* data, size_t size)
{
   const int socket = SocketOf(key);
   if (socket < 0)
      return false;
   if (data == nullptr || size == 0)
   {
      ClearSocket(socket);
      return path.empty();
   }
   return LoadSocket(socket, data, static_cast<unsigned int>(size < kRomSize ? size : kRomSize), path);
}

std::string RomBoard::SettingNote(const std::string& key) const
{
   const int socket = SocketOf(key);
   if (socket < 0 || !IsFilled(socket))
      return std::string();
   std::string note = RomName(socket);
   if (note.empty()) note = "(no name)";
   if (latch_ == socket) note += " - selected";
   return note;
}
