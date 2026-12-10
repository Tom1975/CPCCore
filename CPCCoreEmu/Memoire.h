#pragma once

#include <vector>
#include <memory.h>
#include <string.h>
#include "IExpansionDevice.h"
#include "DMAStop.h"


class Monitor;


class Memory : public IDmaSTOP
{
   friend class MachineState;

   friend class EmulatorEngine;
   friend class CSnapshot;

public:
   // RAM bank
   typedef unsigned char RamBank [0x4000];

   enum {
      N = 0,
      R = 1,
      W = 2,
      RW= 3
   } asic_rw_;

public:
   Memory(Monitor* monitor);
   ~Memory(void);

   void InitMemory();
   // Power on : clears the RAM, then ResetMapping
   void Initialisation  ();
   // RESET line : back to the initial memory configuration, the RAM content is kept
   void ResetMapping();
   void SetPlus(bool plus) { plus_ = plus; }

   bool ExtendedPAL () { return extended_pal_;}
   // ROMDIS / RAMDIS of the expansion connector, page by page (ExpansionPort::UpdateMemory)
   void SetExpansionWindows(const IExpansionDevice::MemoryWindow windows[4]);

   void ClearRom(int rom_number);
   bool LoadROM (unsigned char rom_number, unsigned char* rom_from, unsigned int size);
   bool LoadLowerROM (unsigned char* rom_from, unsigned int size);

   unsigned char* GetAsicRegisters() {return asic_io_;}
   unsigned char ReadAsicRegister(const unsigned short i);
   unsigned char Get(const unsigned short i) {

      // XPR feature : current ram_read is 
      if ((unsigned int)(0x3FFF - (i&0x3FFF)) < cartridge_list_.size() && (ram_read_[i >> 14] == &current_cartridge_bank_->bank[0]))
      {
         SwitchBank(0x3FFF - (i & 0x3FFF));
      }
      // plus feature ?
      if (asic_io_enabled_ && i >= 0x4000 && i <= 0x7FFF /* ((i & 0xC000 ) == 0x4000)*/)
      {
         return last_value_read_ = ReadAsicRegister(i);
      }
      last_address_read_[(index_addr_read_++)] = i;
      index_addr_read_=index_addr_read_%4;

      return last_value_read_ = (*ram_read_[i>>14]) [ i & 0x3FFF];
   };
   
   unsigned short GetWord(const unsigned short i)
   {
      if (i!=0x3FFF)
      {
         unsigned char * p= &((*ram_read_[i>>14]) [ i & 0x3FFF]);return p[0]|(p[1]<<8);
      }
      else return ( (Get ( i+1 )<<8)|Get(i)  );
   };

   unsigned char GetWrite(unsigned short i)  {return (*ram_write_[i>>14]) [ i & 0x3FFF];};
   unsigned short GetWordWrite(unsigned short i) {return ((GetWrite ( i+1 )<<8) | (GetWrite(i)));};

   void WriteAsicRegister(unsigned short addr, unsigned char data);
   // Palette of the ASIC for a hardware colour (entry 0-15 pen, 16 or more the border) ; the entry is also given to
   // the displayed inks (or border) unless to_inks is false. Returns the colour of the entry.
   unsigned int UpdateAsicPalette(unsigned char color_index, unsigned char hardware_color, bool to_inks = true);
   // Colour of an entry of the ASIC palette (0-15 pens, 16 border, 17-31 sprite inks), in the
   // format of the display, like the colours of the Gate Array
   unsigned int AsicColour(int entry) const;

   void Set ( unsigned short addr, unsigned char data ) {
      last_value_read_ = data;
      if (asic_io_enabled_ && addr >= 0x4000 && addr <= 0x7FFF /* (addr & 0xC000) == 0x4000)*/)
      {
         WriteAsicRegister(addr, data);
         return;
      }

      last_address_write_[(index_addr_write_++)&0x3] = addr;
      // Below write_from_, the page belongs to a card that has ROM there (RAMDIS)
      if ((addr & 0x3FFF) >= write_from_[addr >> 14])
         (*ram_write_[addr>>14])[addr & 0x3FFF] = data;
   };
   void SetWord ( unsigned short addr, unsigned short data )
   {   Set( addr, data&0xff);Set( addr+1, data>>8);};


   // Debug methods :
   unsigned char GetDbg(unsigned short i, unsigned int ram_bank)  {return (*ram_read_[ram_bank]) [ i & 0x3FFF];};
   unsigned short GetWordDbg(unsigned short i, unsigned int ram_bank) {return ((GetDbg ( i+1 , ram_bank)<<8) + (GetDbg(i, ram_bank)));};
   unsigned char GetWriteDbg(unsigned short i, unsigned int ram_bank)  {return (*ram_write_[ram_bank]) [ i & 0x3FFF];};
   unsigned short GetWWriteDbg(unsigned short i, unsigned int ram_bank) {return ((GetWriteDbg ( i+1 , ram_bank)<<8) + (GetWriteDbg(i, ram_bank)));};
   void SetDbg ( unsigned short addr, unsigned char data , unsigned int ram_bank) {(*ram_write_[ram_bank])[addr & 0x3FFF] = data;};
   void SetWordDbg ( unsigned short addr, unsigned short data , unsigned int ram_bank){   SetDbg( addr, data&0xff, ram_bank);SetDbg( addr+1, data>>8, ram_bank);};
   unsigned char *GetRamRead(unsigned int ram_bank) { return *ram_read_[ram_bank]; }

   // Memory window info for debugger
   bool IsLowerRomConnected() const { return inf_rom_connected_; }
   bool IsUpperRomConnected() const { return sup_rom_connected_; }
   unsigned char GetSelectedRom()    const { return rom_number_; }
   unsigned char GetRamBankConfig()  const { return connected_bank_; }

   struct WindowInfo {
      const char* readType;   // "lower_rom", "upper_rom", "ram", "ext_ram", "cart", "unknown"
      int         readIndex;  // bank/slot index
      const char* writeType;  // "ram", "ext_ram", "unknown"
      int         writeIndex;
   };

   WindowInfo GetWindowInfo(int w) const {
      WindowInfo info = { "unknown", -1, "unknown", -1 };
      if (w < 0 || w > 3) return info;

      // ── READ ────────────────────────────────────────────────────────────────
      const RamBank* rd = ram_read_[w];
      if (rd == &lower_rom_) {
         info.readType = "lower_rom"; info.readIndex = -1;
      } else {
         // main ROM banks
         bool found = false;
         for (int i = 0; i < 256 && !found; i++) {
            if (rd == &rom_[i]) { info.readType = "upper_rom"; info.readIndex = i; found = true; }
         }
         // main RAM
         for (int i = 0; i < 4 && !found; i++) {
            if (rd == &ram_buffer_[i]) { info.readType = "ram"; info.readIndex = i; found = true; }
         }
         // extended RAM (8 banks x 4 windows)
         for (int j = 0; j < 8 && !found; j++)
            for (int k = 0; k < 4 && !found; k++)
               if (rd == &extended_ram_buffer_[j][k]) {
                  info.readType = "ext_ram"; info.readIndex = j * 4 + k; found = true;
               }
         // cartridge slots
         if (!found && current_cartridge_bank_)
            for (int i = 0; i < 32 && !found; i++)
               if (rd == &current_cartridge_bank_->bank[i]) {
                  info.readType = "cart"; info.readIndex = i; found = true;
               }
      }

      // ── WRITE ───────────────────────────────────────────────────────────────
      const RamBank* wr = ram_write_[w];
      bool found = false;
      for (int i = 0; i < 4 && !found; i++) {
         if (wr == &ram_buffer_[i]) { info.writeType = "ram"; info.writeIndex = i; found = true; }
      }
      for (int j = 0; j < 8 && !found; j++)
         for (int k = 0; k < 4 && !found; k++)
            if (wr == &extended_ram_buffer_[j][k]) {
               info.writeType = "ext_ram"; info.writeIndex = j * 4 + k; found = true;
            }

      return info;
   }
   //
   unsigned char* GetRomBuffer() {return rom_[0];};
   unsigned char* GetCartridge(int index) {
      current_cartridge_bank_->cart_available[index] = true; return current_cartridge_bank_->bank[index];
};
   // Number of 16 KB pages a cartridge bank holds.
   static constexpr int kCartridgePages = 32;
   // Zeroes every page of the current bank, so a cartridge loaded into it does
   // not inherit the bytes of the one before.
   void ClearCartridgeBank() { memset(current_cartridge_bank_, 0, sizeof(BankCartridge)); }
   // Upper bound on banks an extended cartridge may ask for: each one is 512 KB,
   // and a file of a few hundred bytes must not make us allocate gigabytes.
   static constexpr unsigned int kMaxCartridgeBanks = 64;
   // Ejects the cartridge and leaves `count` empty banks, bank 0 current.
   void ResetCartridgeBanks(unsigned int count)
   {
      EjectCartridge();
      ClearCartridgeBank();
      for (unsigned int i = 1; i < count; i++)
      {
         cartridge_list_.push_back(new BankCartridge());
      }
   }
   // One page of a given bank, for loaders that fill every bank up front.
   unsigned char* GetCartridgePage(unsigned int bank, unsigned int page)
   {
      cartridge_list_[bank]->cart_available[page] = true;
      return cartridge_list_[bank]->bank[page];
   }
   void EjectCartridge() {
      for (auto it : cartridge_list_)
      {
         if (it!= cart_default_)
         {
            delete it;
         }
      }
      cartridge_list_.clear();
      cartridge_list_.push_back(cart_default_);
      current_cartridge_bank_ = cartridge_list_[0];
      cartridge_crc_ = 0;
   }

   // Identity of the cartridge currently inserted, or 0 for none. Computed
   // once from the .cpr image when it is loaded rather than from the banks on
   // demand: a cartridge is read-only, so the value never changes while it is
   // in, and a save state that hashed half a megabyte of banks every time
   // would be paying that cost on every rewind frame.
   void SetCartridgeCrc(unsigned int crc) { cartridge_crc_ = crc; }
   unsigned int GetCartridgeCrc() const { return cartridge_crc_; }
   void NewXPR()
   {
      for (auto it : cartridge_list_)
      {
         if (it != cart_default_)
         {
            delete it;
         }
      }
      cartridge_list_.clear();
      BankCartridge* newbank = new BankCartridge();
      cartridge_list_.push_back(newbank);
      current_cartridge_bank_ = cartridge_list_[0];
   }
   void AddNewBank()
   {
      BankCartridge* newbank = new BankCartridge();
      cartridge_list_.push_back(newbank);
   }

   void SwitchBank(unsigned int index)
   {
      if (index < cartridge_list_.size())
      {
         current_cartridge_bank_ = cartridge_list_[index];

         if (inf_rom_connected_)
         {
            // RMR2
            // 0-2 : ROM low+
            unsigned int p = (rmr2_ & 0x7);

            // 3-4 : conf ROM/ASIC
            switch (rmr2_ & 0x18)
            {
            case 0x00:
               // ROM p 0x0000-0x3fff
               ram_read_[0] = &current_cartridge_bank_->bank[p];
               break;
            case 0x08:
               // ROM p 0x4000-0x7FFF
               ram_read_[1] = &current_cartridge_bank_->bank[p];
               break;
            case 0x10:
               // ROM p 0x8000-0xBFFF
               ram_read_[2] = &current_cartridge_bank_->bank[p];
               break;
            case 0x18:
               // ROM p 0x0000-0x3fff
               ram_read_[0] = &current_cartridge_bank_->bank[p];
               break;
            }
         }
         if (sup_rom_connected_)
         {
            if ((rom_number_ & 0x80) == 0x80)
            {
               // Physical ROM from cartridge
               ram_read_[3] = &current_cartridge_bank_->bank[rom_number_ & 0x1F];
            }
            else
            {
               // Logical ROM :
               // 0 => Cartridge Physical ROM 1
               // 7 => Cartridge Physical ROM 3

               if (rom_number_ == 0)
                  ram_read_[3] = &current_cartridge_bank_->bank[1];
               else if (rom_number_ == 7)
                  ram_read_[3] = &current_cartridge_bank_->bank[3];
               else
               {
                  if (rom_available_[rom_number_])
                  {
                  }
                  else
                  {
                     ram_read_[3] = &current_cartridge_bank_->bank[1];
                  }
               }
            }
         }
      }
   }
       
   unsigned char* GetRomBuffer(int rom_index) { return rom_[rom_index]; };
   unsigned char* GetRamBuffer() {return ram_buffer_[0];};


   bool* GetAvailableCartridgeSlot() { return current_cartridge_bank_->cart_available; }
   bool* GetAvailableROM() {
      return rom_available_;
   }
   bool IsLowerRomLoaded() {
      return lower_rom_available_;
   }
   bool * GetAvailableRam() {
      return extended_ram_available_;
   }

   typedef enum
   {
      MEM_READ,
      MEM_WRITE,
      MEM_RAM_LOWER_BANK,
      MEM_RAM_BANK,
      MEM_LOWER_ROM,
      MEM_ROM_BANK,
      MEM_CART_SLOT
   } DbgMemAccess   ;

   unsigned int GetDebugValue(unsigned char * address_buffer, unsigned short adress_start, unsigned int size_of_buffer, DbgMemAccess acces, unsigned int data = 0);
   unsigned short GetDebugMaxAdress(DbgMemAccess acces);

   void SetInfROMConnected (bool set );
   void SetSupROMConnected (bool set );
   void SetRmr2(unsigned char rmr2) {
      rmr2_ = rmr2; SetMemoryMap();
      asic_io_enabled_ = ((rmr2_ & 0x18) == 0x18);
   }

   void SetRam ( unsigned char ram_available );

   void SetLogicalROM ( unsigned char num );
   void ConnectBank  (unsigned char page, unsigned s, unsigned char bank);

   void SetMemoryMap();

   // Asic registers
   unsigned char GetDCSR() { return asic_io_[0x2C0F]; }
   void SetDCSR(unsigned char dcsr) { asic_io_[0x2C0F] = dcsr; }
   unsigned char GetPRI() {return asic_io_[0x2800];}
   unsigned char GetIVR() { return asic_io_[0x2805]; }
   unsigned char GetSPLT() { return asic_io_[0x2801]; }

   unsigned char GetSSCR() { return asic_io_[0x2804]; }
   unsigned char * GetSprite(int i) { return &asic_io_[0x0000 + i * 0x100]; }

   struct TSpriteInfo
   {
      bool displayed;
      short x;
      short y;
      int zoomx;
      int zoomy;
      int sizex;
      int sizey;
   };

   TSpriteInfo* GetSpriteInfo(int i) { return &sprite_info_[i]; }

   unsigned char * GetSpritePalette() { return &asic_io_[0x2422]; }

   // DMA
   unsigned char* GetDMARegister(int channel) { return &asic_io_[0x2C00+channel*4]; }
   unsigned short GetDMAAdress(int channel) { return (asic_io_[0x2C00+channel*4] & 0xFFFE) + (asic_io_[0x2C01 + channel * 4]<<8); }
   unsigned short GetDMAPrescaler(int channel) { return (asic_io_[0x2C02 + channel * 4] ) ; }

   virtual void DMAStop(int channel);

   unsigned char GetLastValueRead() { return last_value_read_; };
   void ResetStockAddress() { index_addr_write_ = index_addr_read_ = 0; memset(last_address_read_, 0, sizeof last_address_read_); memset(last_address_write_, 0, sizeof last_address_write_); };

   // RAM
   RamBank rom_[256];
   RamBank ram_buffer_[4];

   //RamBank cartridge_[32]; // Plugged cartridge
   //bool cart_available_[32];
   typedef struct 
   {
      RamBank bank[32];
      bool cart_available[32];
   } BankCartridge;

   std::vector<BankCartridge*> cartridge_list_;
   BankCartridge * current_cartridge_bank_;
   BankCartridge* cart_default_;
   unsigned int cartridge_crc_ = 0;

   bool lower_rom_available_;
   unsigned short last_address_read_[4];
   unsigned short last_address_write_[4];
   unsigned int index_addr_read_;
   unsigned int index_addr_write_;
   // Expansion connector : what the cards assert on each page, and where their writes start
   IExpansionDevice::MemoryWindow expansion_windows_[4];
   unsigned short write_from_[4];
   // Writes nobody receives (RAMDIS asserted by a card without RAM on the page)
   RamBank write_sink_;

protected:
   bool LoadROM(unsigned char* rom, unsigned char* rom_from, unsigned int size);

   // Memoires disponibles :

   unsigned char connected_bank_;
   bool inf_rom_connected_;
   bool sup_rom_connected_;

   // RAM
   RamBank* ram_read_ [4];
   RamBank* ram_write_ [4];

   RamBank asic_io_;
   unsigned char asic_mask_w_[0x4000];
   unsigned char asic_io_rw_[0x4000];

   // Extension
   bool extended_pal_;
   bool extended_ram_available_ [8];
   RamBank extended_ram_buffer_[8][4];
   // ROMs
   unsigned char rom_number_;
   RamBank lower_rom_;
   bool rom_available_[256];
   bool plus_;
   bool asic_io_enabled_;          // true if ASIC io is paged
   TSpriteInfo sprite_info_[16];
   unsigned char rmr2_;
   unsigned char last_value_read_;  // Last value read (ofr unmapped register)
   Monitor* monitor_;
};

