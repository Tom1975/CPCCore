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
