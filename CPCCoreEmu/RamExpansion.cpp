#include "stdafx.h"
#include "RamExpansion.h"
#include "ExpansionPort.h"

#include <algorithm>
#include <cstring>

namespace
{
// Every OUT with A15 = 0 : the Gate Array / PAL port, D7-D6 tell the RAM configuration
const IExpansionDevice::IoRange kRamConfiguration[] = { { 0x8000, 0x0000 } };
}

RamExpansion::RamExpansion(const Params& description) : description_(description)
{
   description_.banks = std::max(1, std::min(description_.banks, kMaxBanks));
   description_.first_bank = std::max(0, std::min(description_.first_bank, kMaxBanks - 1));
   ram_.assign(static_cast<size_t>(description_.banks) * kBankSize, 0);
}

int RamExpansion::IoRanges(const IoRange** ranges) const
{
   *ranges = kRamConfiguration;
   return 1;
}

void RamExpansion::PowerOn()
{
   // The RAM content is lost ; the latch is cleared as by /RESET
   std::fill(ram_.begin(), ram_.end(), 0);
   bank_ = -1;
   Latch(0, 0);
}

void RamExpansion::Reset()
{
   // /RESET clears the latch (configuration 0, bank 0), the RAM keeps its content
   Latch(0, 0);
}

void RamExpansion::IoWrite(unsigned short address, unsigned char data)
{
   if ((address & 0x8000) != 0 || (data & 0xC0) != 0xC0)
      return;
   int bank = (data >> 3) & 0x07;
   if (description_.scheme == BankScheme::Address)
      bank |= ((~address >> 8) & 0x07) << 3;
   Latch(bank, data & 0x07);
}

void RamExpansion::Latch(int bank, int configuration)
{
   if (bank == bank_ && configuration == configuration_)
      return;
   bank_ = bank;
   configuration_ = configuration;
   if (port_ != nullptr)
      port_->UpdateMemory();
}

bool RamExpansion::GetMemoryWindow(int page, MemoryWindow& window) const
{
   const int card_bank = bank_ - description_.first_bank;
   if (card_bank < 0 || card_bank >= description_.banks)
      return false;

   // Block of the bank shown on this page, -1 when the page shows the base RAM
   int block = -1;
   switch (configuration_)
   {
   case 1: case 3: block = (page == 3) ? 3 : -1; break;
   case 2: block = page; break;
   case 4: case 5: case 6: case 7: block = (page == 1) ? configuration_ - 4 : -1; break;
   default: break;
   }
   if (block < 0)
      return false;

   unsigned char* memory = const_cast<unsigned char*>(&ram_[static_cast<size_t>(card_bank) * kBankSize + block * 0x4000]);
   window.ram_dis = true;
   window.read = memory;
   window.write = memory;
   return true;
}

void RamExpansion::SaveState(std::vector<unsigned char>& out) const
{
   out.push_back(static_cast<unsigned char>(bank_));
   out.push_back(static_cast<unsigned char>(configuration_));
   out.push_back(static_cast<unsigned char>(description_.banks));
   out.insert(out.end(), ram_.begin(), ram_.end());
}

bool RamExpansion::LoadState(const unsigned char* data, size_t size)
{
   // A state of a card of another size is not taken
   if (size != 3 + ram_.size() || data[2] != description_.banks || data[0] >= kMaxBanks || data[1] > 7)
      return false;
   memcpy(ram_.data(), &data[3], ram_.size());
   bank_ = -1;
   Latch(data[0], data[1]);
   return true;
}
