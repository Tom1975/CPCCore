#include "stdafx.h"
#include "RomBoard.h"
#include "ExpansionPort.h"

#include <algorithm>
#include <cstring>

namespace
{
// Every OUT with A13 = 0 : the ROM select latch
const IExpansionDevice::IoRange kRomSelect[] = { { 0x2000, 0x0000 } };
const char kSocketHelp[] = "16 KB upper ROM (a shorter file is padded with 0) ; reset the CPC to run its init";
const char kRomFilter[] = "*.rom;*.bin";
}

RomBoard::RomBoard() : RomBoard(Params())
{
}

RomBoard::RomBoard(const Params& description) : description_(description), latch_(0)
{
   if (description_.nb_sockets < 1) description_.nb_sockets = 1;
   if (description_.nb_sockets > kNbSockets) description_.nb_sockets = kNbSockets;
   description_.decoded_bits = (description_.decoded_bits == 4) ? 4 : 8;
   decode_mask_ = (description_.decoded_bits == 4) ? 0x0F : 0xFF;
   description_.default_roms.resize(description_.nb_sockets);
   roms_.assign(description_.nb_sockets, std::vector<unsigned char>(kRomSize, 0));
   filled_.assign(description_.nb_sockets, false);
   source_.assign(description_.nb_sockets, std::string());
   BuildSettings();
}

void RomBoard::BuildSettings()
{
   // The strings first : the settings point into them
   for (int socket = 0; socket < description_.nb_sockets; socket++)
   {
      setting_keys_.push_back("Socket_" + std::to_string(socket));
      setting_labels_.push_back("Socket " + std::to_string(socket) + " (ROM " + std::to_string(SocketNumber(socket)) + ")");
   }
   for (int socket = 0; socket < description_.nb_sockets; socket++)
   {
      settings_.push_back({ setting_keys_[socket].c_str(), setting_labels_[socket].c_str(), Setting::Type::File,
                            description_.default_roms[socket].c_str(), kSocketHelp, 0, 0, nullptr, kRomFilter });
   }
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

int RomBoard::SelectedSocket() const
{
   // The comparators : the latched number against the number of each socket, on the bits decoded
   for (int socket = 0; socket < description_.nb_sockets; socket++)
      if (((latch_ ^ SocketNumber(socket)) & decode_mask_) == 0)
         return socket;
   return -1;
}

void RomBoard::SetLatch(unsigned char latch)
{
   const int was_selected = Selected() ? SelectedSocket() : -1;
   latch_ = latch;
   const int selected = Selected() ? SelectedSocket() : -1;
   // ROMDIS, or the ROM it drives, changes : the memory map follows
   if (port_ != nullptr && was_selected != selected)
      port_->UpdateMemory();
}

bool RomBoard::GetMemoryWindow(int page, MemoryWindow& window) const
{
   if (page != 3 || !Selected())
      return false;
   window.rom_dis = true;
   window.read = const_cast<unsigned char*>(roms_[SelectedSocket()].data());
   return true;
}

bool RomBoard::LoadSocket(int socket, const unsigned char* rom, unsigned int size, const std::string& source)
{
   if (!ValidSocket(socket) || rom == nullptr || size == 0)
      return false;
   std::fill(roms_[socket].begin(), roms_[socket].end(), 0);
   memcpy(roms_[socket].data(), rom, size < kRomSize ? size : kRomSize);
   filled_[socket] = true;
   source_[socket] = source;
   if (port_ != nullptr && SelectedSocket() == socket)
      port_->UpdateMemory();
   return true;
}

void RomBoard::ClearSocket(int socket)
{
   if (!ValidSocket(socket))
      return;
   const bool was_selected = Selected() && SelectedSocket() == socket;
   filled_[socket] = false;
   source_[socket].clear();
   std::fill(roms_[socket].begin(), roms_[socket].end(), 0);
   if (port_ != nullptr && was_selected)
      port_->UpdateMemory();
}

const std::string& RomBoard::Source(int socket) const
{
   static const std::string kNone;
   return ValidSocket(socket) ? source_[socket] : kNone;
}

bool RomBoard::LoadState(const unsigned char* data, size_t size)
{
   if (size != 1)
      return false;
   SetLatch(data[0]);
   return true;
}

std::string RomBoard::RomName(int socket) const
{
   if (!IsFilled(socket))
      return std::string();
   const unsigned char* rom = roms_[socket].data();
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

int RomBoard::SocketOf(const std::string& key) const
{
   for (int socket = 0; socket < description_.nb_sockets; socket++)
      if (key == setting_keys_[socket]) return socket;
   return -1;
}

int RomBoard::Settings(const Setting** settings) const
{
   *settings = settings_.data();
   return static_cast<int>(settings_.size());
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
   // A ROM file saved by AMSDOS starts with its 128-byte header (checksum of bytes 0-66 in 67-68) : the ROM follows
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
   return LoadSocket(socket, data, static_cast<unsigned int>(size < kRomSize ? size : kRomSize), path);
}

std::string RomBoard::SettingNote(const std::string& key) const
{
   const int socket = SocketOf(key);
   if (socket < 0 || !IsFilled(socket))
      return std::string();
   std::string note = RomName(socket);
   if (note.empty()) note = "(no name)";
   if (SelectedSocket() == socket) note += " - selected";
   return note;
}
