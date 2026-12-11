#pragma once

#include <string>
#include <vector>

#include "IExpansionDevice.h"

// RAM expansion on the expansion connector (DK'tronics 64K / 256K, Dobbertin, Silicon Disc, X-Mem and the like),
// described by a device definition (DeviceDefinition.h).
//
// The card decodes the RAM configuration register as the PAL of the 6128 does : an OUT with A15 = 0 and D7-D6 = 11
// loads a latch with D5-D3 (the 64 KB bank) and D2-D0 (the configuration c0-c7). The 'address' bank scheme also
// takes A10-A8 inverted as the bank bits 5-3 (#7Fxx : banks 0-7, #7Exx : 8-15 ... #78xx : 56-63), as the 4 MB
// expansions do.
// While the latched bank is one of the card (first_bank .. first_bank + banks - 1), the card asserts RAMDIS on the
// pages where the configuration shows a block of an extra bank, and drives them with its RAM :
// - c1 : #C000-#FFFF = block 3 ; c2 : #0000-#FFFF = blocks 0-3 ; c3 : #C000-#FFFF = block 3 ;
// - c4-c7 : #4000-#7FFF = block 0-3.
// c3 also shows the block 3 of the base RAM at #4000-#7FFF : that is the PAL of a 6128, the card does not drive it
// (on a 464 the page stays the base block 1). With the upper ROM enabled, RAMDIS only takes the writes of #C000-#FFFF :
// the reads stay with the ROM.
// On a 6128 the internal 64 KB answer to the bank 0 : a card for the 6128 starts at the bank 1.
//
// PROVISIONAL (RealCpc README, 1 bis, P23) : register and pages from the descriptions of the expansions (no card
// measured) ; the 'address' scheme, the behaviour of c3 on a 464, the RAM content at power on (0).
class RamExpansion : public IExpansionDevice
{
public:
   static constexpr unsigned int kBankSize = 0x10000;
   static constexpr int kMaxBanks = 64;

   enum class BankScheme
   {
      Data,       // D5-D3 : 8 banks of 64 KB at most
      Address     // and A10-A8 inverted : 64 banks
   };

   struct Params
   {
      std::string id;
      std::string name;
      std::string description;
      unsigned int machines = kMachinesWithConnectors;
      int banks = 4;           // 64 KB banks of the card
      int first_bank = 1;      // bank number of its first bank
      BankScheme scheme = BankScheme::Data;
   };

   explicit RamExpansion(const Params& description);

   const char* Id() const override { return description_.id.c_str(); }
   const char* Name() const override { return description_.name.c_str(); }
   const char* Description() const override { return description_.description.c_str(); }
   Category GetCategory() const override { return Category::Memory; }
   unsigned int Machines() const override { return description_.machines; }
   int IoRanges(const IoRange** ranges) const override;

   void PowerOn() override;
   void Reset() override;
   void IoWrite(unsigned short address, unsigned char data) override;
   bool GetMemoryWindow(int page, MemoryWindow& window) const override;

   // State : the latch and the RAM
   bool HasState() const override { return true; }
   void SaveState(std::vector<unsigned char>& out) const override;
   bool LoadState(const unsigned char* data, size_t size) override;

   int Banks() const { return description_.banks; }
   int FirstBank() const { return description_.first_bank; }
   // Latched bank (0-63) and configuration (0-7)
   int LatchedBank() const { return bank_; }
   int Configuration() const { return configuration_; }
   unsigned char* Ram(int bank) { return (bank >= 0 && bank < description_.banks) ? &ram_[bank * kBankSize] : nullptr; }

protected:
   void Latch(int bank, int configuration);

   Params description_;
   std::vector<unsigned char> ram_;
   int bank_ = 0;
   int configuration_ = 0;
};
