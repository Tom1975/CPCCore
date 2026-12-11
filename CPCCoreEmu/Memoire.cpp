#include "stdafx.h"
#include "Memoire.h"
#include "Monitor.h"
#include "VGA.h"
//#include "Shlwapi.h"


#define DEFAUT_VALUE 0
extern unsigned int ListeColorsIndex[0x100];



Memory::Memory(Monitor* monitor) : 
   current_cartridge_bank_(nullptr), 
   lower_rom_available_(false),
   connected_bank_(false),
   inf_rom_connected_(false),
   sup_rom_connected_(false),
   extended_pal_(false),
   rom_number_(0),
   plus_(false),
   asic_io_enabled_(false), 
   rmr2_(0), 
   last_value_read_(0),
   monitor_(monitor)
{
   // Default cartirdge
   cart_default_ = new BankCartridge();
   memset(cart_default_, 0, sizeof(BankCartridge));

   cartridge_list_.push_back(cart_default_);
   current_cartridge_bank_ = cartridge_list_[0];
}


Memory::~Memory(void)
{
   EjectCartridge();
   delete cart_default_;
}


void Memory::InitMemory()
{
   int i;
   connected_bank_ = 0;

   memset(lower_rom_, DEFAUT_VALUE, sizeof(lower_rom_));
   lower_rom_available_ = false;
   for (i = 0; i < 4; i++)
   {
      memset(ram_buffer_[i], DEFAUT_VALUE, sizeof(RamBank));
   }

   memset(extended_ram_buffer_, DEFAUT_VALUE, sizeof(extended_ram_buffer_));

   for (i = 0; i < 256; i++)
   {
      rom_available_[i] = false;
   }
   memset(rom_, DEFAUT_VALUE, sizeof rom_);

   for (i = 0; i < 8; i++)
   {
      extended_ram_available_[i] = false;
   }

   // Default is : 6128 config
   extended_ram_available_[0] = true;
   extended_pal_ = true;
   memset(write_from_, 0, sizeof(write_from_));

   memset(asic_io_, 0, sizeof(asic_io_));
   memset(asic_io_rw_, N, sizeof(asic_io_rw_)); // Default is unused

   memset(asic_mask_w_, 0xFF, sizeof(asic_mask_w_)); // Default is "no mask"
   for (int i = 0; i < 0x1000; i++)  // Writing to any byte in the range &4000-&5000 will be masked with &0F
   {
      asic_mask_w_[i] = 0xF;
   }
   // Palette :When a byte is written to offset 1 and then read back it's value is returned & 0x0f. When writing to offset 0, and then read back, it's value is the same as written.
   for (int i = 0x2400; i < 0x2440; i++)  // Writing to any byte in the range &4000-&5000 will be masked with &0F
   {
      if ( i & 0x1)
         asic_mask_w_[i] = 0xF;
   }
                                                   // ASIC IO
   memset(&asic_io_rw_[0], RW, 0x1000);         // 0x4000 - 0x4FFF : Sprite 0-15 image data

                                                // For each sprite :
   for (int sprinte_index = 0; sprinte_index < 16; sprinte_index++)
   {
      asic_io_rw_[0x2000 + 8 * sprinte_index] = RW;   // X
      asic_io_rw_[0x2001 + 8 * sprinte_index] = RW;   // X
      asic_io_rw_[0x2002 + 8 * sprinte_index] = RW;   // Y
      asic_io_rw_[0x2003 + 8 * sprinte_index] = RW;   // Y
      asic_io_rw_[0x2004 + 8 * sprinte_index] = RW;   // magnification
      asic_io_rw_[0x2005 + 8 * sprinte_index] = RW;   // magnification
      asic_io_rw_[0x2006 + 8 * sprinte_index] = RW;   // magnification
      asic_io_rw_[0x2007 + 8 * sprinte_index] = RW;   // magnification
   }

   // For each color palette
   for (int color_palette_index = 0; color_palette_index < 16; color_palette_index++)
   {
      memset(&asic_io_rw_[0x2400 + 2 * color_palette_index], RW, 2);   // Colour for pen 'color_palette_index'
   }
   memset(&asic_io_rw_[0x2420], RW, 2);   // Colour for border

                                          // Sprite palette
   for (int color_palette_index = 0; color_palette_index < 15; color_palette_index++)
   {
      memset(&asic_io_rw_[0x2422 + 2 * color_palette_index], RW, 2);   // Colour for pen 'color_palette_index'
   }

   // PRI
   memset(&asic_io_rw_[0x2800], W, 1);
   // SPLT
   memset(&asic_io_rw_[0x2801], W, 1);
   // SSA
   memset(&asic_io_rw_[0x2802], W, 2);
   // SSCR
   // at most times, the split value is captured when HCC=R1 (i.e. border starts on horizontal).
   // BUT when VCC=R4 and RCC=R9 (i.e. last scanline of frame) the split value is captured at HCC=R0 and is then used when RCC=1, VCC=0
   memset(&asic_io_rw_[0x2804], W, 1);

   // IVR
   memset(&asic_io_rw_[0x2805], W, 1);

   // Analog input channel : ADC0 - 7
   for (int input_chan_index = 0; input_chan_index < 8; input_chan_index++)
   {
      memset(&asic_io_rw_[0x2808 + input_chan_index], R, 1);
   }

   // DMA
   memset(&asic_io_rw_[0x2C00], W, 2); // SAR0
   memset(&asic_io_rw_[0x2C02], W, 1); // PPR0

   memset(&asic_io_rw_[0x2C04], W, 2); // SAR1
   memset(&asic_io_rw_[0x2C06], W, 1); // PPR1

   memset(&asic_io_rw_[0x2C08], W, 2); // SAR2
   memset(&asic_io_rw_[0x2C0A], W, 1); // PPR2

   memset(&asic_io_rw_[0x2C0F], RW, 1); // DCSR

   asic_io_enabled_ = false;

   // Initial values :
   // IVR bit 1 = 1
   asic_io_[0x2805] = 0x1;

   // sure ???
   rom_number_ = 1;
   sup_rom_connected_ = true;
   SetMemoryMap();
}

unsigned short Memory::GetDebugMaxAdress(DbgMemAccess acces)
{
   switch (acces)
   {
   case MEM_READ:
   case MEM_WRITE:
   case MEM_RAM_LOWER_BANK:
   case MEM_RAM_BANK:
      return 0xFFFF;
   default:
      return 0x3FFF;
   }
}

unsigned int Memory::GetDebugValue(unsigned char * address_buffer, unsigned short adress_start, unsigned int size_of_buffer, DbgMemAccess acces, unsigned int data)
{
   // Fill the buffer with values from needed acc�s
   unsigned short max_size = 0;
   switch (acces)
   {
   case MEM_READ:
   {
      for (unsigned int i = 0; i < size_of_buffer; i++)
      {
         unsigned short mem_addr = i + adress_start;
         if (asic_io_enabled_ && mem_addr >= 0x4000 && mem_addr <= 0x7FFF)
         {
            address_buffer[i] = ReadAsicRegister(mem_addr);
         }
         else
         {
            address_buffer[i] = (*ram_read_[mem_addr >> 14])[mem_addr & 0x3FFF];
         }
      }
      break;
   }
   case MEM_WRITE:
   {
      unsigned short mem_addr = adress_start;
      for (unsigned int i = 0; i < size_of_buffer; i++)
      {
         address_buffer[i] = (*ram_write_[mem_addr >> 14])[mem_addr & 0x3FFF];
         mem_addr++;
      }
      break;

   }
   case MEM_RAM_LOWER_BANK:
   {
      unsigned short mem_addr = adress_start;
      for (unsigned int i = 0; i < size_of_buffer; i++)
      {
         address_buffer[i] = ram_buffer_[mem_addr >> 14][mem_addr & 0x3FFF];
         mem_addr++;
      }

      break;
   }
   case MEM_RAM_BANK:
   {
      unsigned short mem_addr = adress_start;

      for (unsigned int i = 0; i < size_of_buffer; i++)
      {
         address_buffer[i] = (extended_ram_buffer_[data][mem_addr >> 14])[mem_addr & 0x3FFF];
         mem_addr++;
      }
      break;
   }
   case MEM_LOWER_ROM:
   {
      unsigned short mem_addr = adress_start;
      for (unsigned int i = 0; i < size_of_buffer; i++)
      {
         address_buffer[i] = lower_rom_[mem_addr & 0x3FFF];
         mem_addr++;
      }
      break;
   }
   case MEM_ROM_BANK:
   {
      RamBank* rom_bank;
      unsigned short mem_addr = adress_start;
      // Check ??
      rom_bank = &rom_[data];

      for (unsigned int i = 0; i < size_of_buffer; i++)
      {
         address_buffer[i] = (*rom_bank)[mem_addr & 0x3FFF];
         mem_addr++;
      }
      break;
   }
   case MEM_CART_SLOT:
   {
      RamBank* crt_bank = &current_cartridge_bank_->bank[data&0x1F];
      unsigned short mem_addr = adress_start;
      for (unsigned int i = 0; i < size_of_buffer; i++)
      {
         address_buffer[i] = (*crt_bank)[mem_addr & 0x3FFF];
         mem_addr++;
      }
      break;
   }
   }
   return max_size;
}

unsigned char Memory::ReadAsicRegister(const unsigned short i)
{
   // Ok access here ?
   if ((asic_io_rw_[i - 0x4000] & R) == R)
   {
      // Specific values :
      // Sprite magnification
      if (  ( i >= 0x6000 && i < 0x6080)
         )
      {
         switch (i & 0x3)
         {
         case 0:
         case 2:
            return asic_io_[(i & 0xFFFB) - 0x4000];
         case 1:
            if ((asic_io_[(i & 0xFFFB) - 0x4000] & 0x3) == 0x3)
            {
               return 0xFF;
            }
            else
            {
               return (asic_io_[(i & 0xFFFB) - 0x4000] & 0x3);
            }
         case 3:
            {
               return (asic_io_[(i & 0xFFFB) - 0x4000] & 0x1) ? 0xFF : 0;
            }
         }
      }
      else
         // Analog
         if (i >= 0x6808 && i <= 0x680F)
         {
            // Nothing plugged: a real Plus reads 0x00 on ADC5 and ADC7, 0x3F on
            // the others (https://cpctech.cpcwiki.de/docs/cpcplus.html,
            // "Analogue inputs").
            // TODO : Handle plugged devices
            return (i == 0x680D || i == 0x680F) ? 0x00 : 0x3F;
         }
         else
         return asic_io_[i - 0x4000];
   }
   else
   {
      // It depends :
      // http://cpctech.cpc-live.com/docs/cpcplus.html : See "Sprite Position and magnification information " section
      // Sprite magnification : Read X-Y coord instead
      if ((i >= 0x6000 && i < 0x6080)
         )
      {
         switch (i & 0x3)
         {
         case 0:
         case 2:
            return asic_io_[(i & 0xFFF3) - 0x4000];
         case 1:
            if ((asic_io_[(i & 0xFFF3) - 0x4000] & 0x3) == 0x3)
            {
               return 0xFF;
            }
            else
            {
               return (asic_io_[(i & 0xFFF3) - 0x4000] & 0x3);
            }
         case 3:
         {
            return (asic_io_[(i & 0xFFF3) - 0x4000] & 0x1) ? 0xFF : 00;
         }
         }
      }
      else
      // DCSR
      if (i >= 0x6c00 && i < 0x6C0F)
      {
         return asic_io_[0x2C0F];
      }

      // todo : check behaviour for thoses values !
      // the last byte of the instruction used to do the read is return. e.g. if LD A,(&5000) is done, the last byte of this instruction is
   }
   return last_value_read_;
}

unsigned int Memory::UpdateAsicPalette(unsigned char color_index, unsigned char hardware_color, bool to_inks)
{
   unsigned char r, g, b;
   switch (hardware_color & 0x1F)
   {
   case 0: r = g = b = 6; break;
   case 1: r = g = b = 6; break;
   case 2: r = 0;  g = 15; b = 6 ; break;
   case 3: r = 15; g = 15; b = 6 ; break;
   case 4: r = 0 ; g = 0 ; b = 6; break;
   case 5: r = 15; g = 0; b = 6 ; break;
   case 6: r = 0 ; g = 6; b = 6; break;
   case 7: r = 15; g = 6; b = 6; break;
   case 8: r = 15; g = 0; b = 6; break;
   case 9: r = 15; g = 15; b = 6; break;
   case 10: r = 15; g = 15; b = 0; break;
   case 11: r = 15; g = 15; b = 15; break;
   case 12: r = 15; g = 0 ; b = 0 ; break;
   case 13: r = 15; g = 0 ; b = 15; break;
   case 14: r = 15; g = 6; b = 0 ; break;
   case 15: r = 15; g = 6; b = 15; break;
   case 16: r = 0 ; g = 0 ; b = 6 ; break;
   case 17: r = 0; g = 15; b = 6 ; break;
   case 18: r = 0 ; g = 15; b = 0; break;
   case 19: r = 0 ; g = 15; b = 15; break;
   case 20: r = 0; g = 0; b = 0; break;
   case 21: r = 0; g = 0; b = 15; break;
   case 22: r = 0; g = 6; b = 0; break;
   case 23: r = 0; g = 6; b = 15; break;
   case 24: r = 6; g = 0; b = 6 ; break;
   case 25: r = 6; g = 15; b = 6; break;
   case 26: r = 6; g = 15; b = 0 ; break;
   case 27: r = 6; g = 15; b = 15; break;
   case 28: r = 6; g = 0 ; b = 0 ; break;
   case 29: r = 6; g = 0; b = 15; break;
   case 30: r = 6; g = 6; b = 0; break;
   case 31:
   default:
      r = 6; g = 6; b = 15; break;
   }
   // Pen or border ?
   if (color_index < 16)
   {
      // Pen
      asic_io_[0x2400+ color_index*2] = (b | (r << 4));
      asic_io_[0x2401+ color_index * 2] = (g);

      const unsigned int colour = AsicColour(color_index);
      if (to_inks)
      {
         monitor_->gate_array_->ink_list_[color_index] = colour;
         monitor_->RecomputeAllColors();
      }
      return colour;
   }
   else
   {
      // Border
      asic_io_[0x2420] = (b | (r << 4));
      asic_io_[0x2421] = (g);
      const unsigned int colour = AsicColour(16);
      if (to_inks)
      {
         for (int i = 0; i < NB_BYTE_BORDER; i++)monitor_->gate_array_->video_border_[i] = colour;
      }
      return colour;
   }
}

unsigned int Memory::AsicColour(int entry) const
{
   // Palette register : byte 0 = red (bits 7-4) and blue (bits 3-0), byte 1 = green (bits 3-0).
   // Each 4 bits level drives a linear DAC : level 15 is the full scale, so the 8 bits value is level * 17
   // (#0 -> #00, #6 -> #66, #F -> #FF), not level << 4 (which stops at #F0).
   // The colour goes through the display, as the Gate Array table does (ConvertRGB).
   const unsigned char rb = asic_io_[0x2400 + entry * 2];
   const unsigned int r = (rb >> 4) * 17;
   const unsigned int g = (asic_io_[0x2401 + entry * 2] & 0x0F) * 17;
   const unsigned int b = (rb & 0x0F) * 17;
   const unsigned int rgb = (r << 16) | (g << 8) | b;
   const unsigned int colour = (monitor_ != nullptr && monitor_->screen_ != nullptr) ? monitor_->screen_->ConvertRGB(rgb) : rgb;
   return colour | 0xFF000000;
}

void Memory::WriteAsicRegister(unsigned short addr, unsigned char data)
{
   // Ok access here ?
   if ((asic_io_rw_[addr - 0x4000] & W) == W)
   {
      if (addr >= 0x6000 && addr < 0x6080)
      {
         asic_io_[addr - 0x4000] = data & asic_mask_w_[addr - 0x4000];

         // Sprites
         int num_sprite = (addr & 0x78 ) >> 3;
         unsigned char* sprite = &asic_io_[0x2000 + (addr & 0x78)];

         if ((addr & 0x6) == 0)
         {
            sprite_info_[num_sprite].x = (sprite[0] + ((sprite[1] & 0x3) << 8));
            if ((sprite_info_[num_sprite].x & 0x300) == 0x300)
            {
               sprite_info_[num_sprite].x = (-1 * ((~sprite_info_[num_sprite].x) & 0xFF)) - 1;
            }
            monitor_->gate_array_->ComputeSpritePerColumn(num_sprite);
         }
         else if ((addr & 0x6) == 2)
         {
            sprite_info_[num_sprite].y = (sprite[2] + ((sprite[3] & 0x1) << 8));
            if (sprite_info_[num_sprite].y & 0x100)
            {
               sprite_info_[num_sprite].y = (-1 * ((~sprite_info_[num_sprite].y) & 0xFF))-1;
            }
            monitor_->gate_array_->ComputeSpritePerLine(num_sprite);
         }
         else if ((addr & 0x7) == 4)
         {
            sprite_info_[num_sprite].zoomx = ((sprite[4] & 0xC) >> 2);
            sprite_info_[num_sprite].zoomy = (sprite[4] & 0x3);
            sprite_info_[num_sprite].displayed = (sprite_info_[num_sprite].zoomx > 0 && sprite_info_[num_sprite].zoomy > 0);
            if (sprite_info_[num_sprite].displayed)
            {
               sprite_info_[num_sprite].sizex = 16 << (sprite_info_[num_sprite].zoomx - 1);
               sprite_info_[num_sprite].sizey = 16 << (sprite_info_[num_sprite].zoomy - 1);
            }
            monitor_->gate_array_->ComputeSpritePerLine(num_sprite);
            monitor_->gate_array_->ComputeSpritePerColumn(num_sprite);
         }

      }

      // DMA
      else if (addr == 0x6C02)
      {
         monitor_->gate_array_->GetDMAChannel(0)->SetPrescalar(data);
         asic_io_[addr - 0x4000] = data & asic_mask_w_[addr - 0x4000];
      }
      else if (addr == 0x6C06)
      {
         monitor_->gate_array_->GetDMAChannel(1)->SetPrescalar(data);
         asic_io_[addr - 0x4000] = data & asic_mask_w_[addr - 0x4000];
      }
      else if (addr == 0x6C0A)
      {
         monitor_->gate_array_->GetDMAChannel(2)->SetPrescalar(data);
         asic_io_[addr - 0x4000] = data & asic_mask_w_[addr - 0x4000];
      }
      else if (addr == 0x6C0F)
      {
         // DCSR (Arnold V 2.6, 2.7) : D2-D0 enable the channels ; a 1 written to D6-D4 resets the interrupt request
         // flip-flop of DMA 0, 1, 2, a 0 leaves it (a request set before the write is kept) ; D7 (the last
         // acknowledge was for the raster) is read only.
         for (int channel = 0; channel < 3; ++channel)
         {
            if (data & (0x40 >> channel))
               monitor_->gate_array_->GetDMAChannel(channel)->AcqInt();
         }
         const unsigned char dcsr = (asic_io_[0x2C0F] & 0xF0 & ~(data & 0x70)) | (data & 0x07);
         asic_io_[0x2C0F] = dcsr;
         // /INT of the ASIC follows the flip-flops : released when no request is left (the expansion connector
         // drives it again in CSig::Propagate if a card holds it)
         CSig* sig = monitor_->gate_array_->sig_handler_;
         if ((dcsr & 0x70) == 0 && !sig->int_is_raster_)
            sig->int_ = false;
      }
      else
      {
         if (addr == 0x6800)
         {
            // If not 0 : Reset raster interrupt (to be tested !)
            if (data != 0 && asic_io_[0x2800] != data)
            {
               if (monitor_->gate_array_->sig_handler_->int_is_gate_array_)
               {
                  monitor_->gate_array_->sig_handler_->int_is_gate_array_ = false;
                  monitor_->gate_array_->sig_handler_->int_is_raster_ = false;
                  monitor_->gate_array_->sig_handler_->int_ = 0;
               }
               // Can trigger interrupt if FF2 is on
               monitor_->gate_array_->sig_handler_->pri_changed_ = true;
            }
         }
         asic_io_[addr - 0x4000] = data & asic_mask_w_[addr - 0x4000];

         // Palette ?
         if (addr >= 0x6400 && addr < 0x6420)
         {
            int p = (addr - 0x6400) >> 1;
            monitor_->gate_array_->ink_list_[p] = AsicColour(p);
         }
         else if (addr == 0x6420 || addr == 0x6421)
         {
            // Border
            const unsigned int colour = AsicColour(16);
            for (int i = 0; i < NB_BYTE_BORDER; i++)monitor_->gate_array_->video_border_[i] = colour;
         }
         // Sprite palette
         else if (addr >= 0x6422 && addr < 0x6440)
         {
            int p = (addr - 0x6420) >> 1;
            monitor_->gate_array_->sprite_ink_list_[p] = AsicColour(16 + p);

         }
         // SSA
         else if (addr == 0x6802 || addr == 0x6803)
         {
            // Delay the timing by 2 us
            monitor_->gate_array_->ssa_new_counter_ = 1;
            monitor_->gate_array_->ssa_new_ = asic_io_[0x2803] + ((asic_io_[0x2802] & 0x3F) << 8);
         }
         // DCSR
         else if (addr == 0x6C0F)
         {
            // Acq DMA channels
            if (data & 0x40)
               monitor_->gate_array_->GetDMAChannel(0)->AcqInt();
            if (data & 0x20)
               monitor_->gate_array_->GetDMAChannel(1)->AcqInt();
            if (data & 0x10)
               monitor_->gate_array_->GetDMAChannel(2)->AcqInt();
         }
      }
   }
   else
   {
      // It depends :
      // http://cpctech.cpc-live.com/docs/cpcplus.html : See "Sprite Position and magnification information " section
      // Sprite magnification : Read X-Y coord instead
      // todo
      
      // Palette : Same
   }
}

void Memory::SetRam ( unsigned char RAMavailable )
{
   extended_pal_ = false;
   for (int i = 0; i < 8; i++)
   {
      extended_ram_available_[i] = ((RAMavailable>>i)&0x01);
      extended_pal_ |= extended_ram_available_[i];
   }
}

void Memory::Initialisation  ()
{
   // Power on : the RAM content is lost
   for (int i = 0; i < 4; i++)
   {
      memset (ram_buffer_[i], DEFAUT_VALUE, sizeof(RamBank));
   }

   memset(extended_ram_buffer_, DEFAUT_VALUE, sizeof( extended_ram_buffer_) );

   ResetMapping();
}

void Memory::ResetMapping()
{
   // The RAM configuration latch (PAL) is reset too : configuration 0
   connected_bank_ = 0;

   memset(sprite_info_, 0, sizeof(sprite_info_));
   memset(monitor_->gate_array_->sprite_lines_, 0, sizeof(monitor_->gate_array_->sprite_lines_));

   // Initial configuraiton
   for (int i = 0; i < 4; i++)
   {
      ram_read_[i] = &ram_buffer_[i];
      ram_write_[i] = &ram_buffer_[i];
   }

   inf_rom_connected_ = true;
   //  #0000 � #003F : r�serv� (copie de la ROM inf�rieure) (64 octets)
   memset(asic_io_, DEFAUT_VALUE, sizeof(asic_io_));

   //
   //m_InfROMConnected = false;
   sup_rom_connected_ = true;
   rom_number_ = 1;
   ResetStockAddress();
   SetMemoryMap();
}

void Memory::ClearRom(int rom_number)
{
   if (rom_number < -1 || rom_number > 256) return;
   unsigned char* rom = (rom_number==-1)?lower_rom_: rom_[rom_number];
   memset(rom, 0, sizeof(RamBank));
}

bool Memory::LoadLowerROM (unsigned char* rom_from, unsigned int size)
{

   unsigned char* rom = lower_rom_;
   memcpy(rom, rom_from, (sizeof(RamBank) < size) ? sizeof(RamBank) : size);
   lower_rom_available_ = true;
   return true;
}

bool Memory::LoadROM (unsigned char rom_number, unsigned char* rom_from, unsigned int size)
{
   unsigned char* rom = rom_[rom_number];
   memcpy(rom, rom_from, (sizeof(RamBank) < size) ? sizeof(RamBank) : size);
   rom_available_[rom_number] = true;
   return true;
}


void Memory::SetExpansionWindows(const IExpansionDevice::MemoryWindow windows[4])
{
   for (int i = 0; i < 4; i++)
      expansion_windows_[i] = windows[i];
   SetMemoryMap();
}


void Memory::SetInfROMConnected (bool set)
{

   inf_rom_connected_ = set;
   SetMemoryMap();
}
void Memory::SetSupROMConnected (bool set)
{

   sup_rom_connected_ = set;

   SetMemoryMap();
}

void Memory::SetLogicalROM ( unsigned char num )
{
   rom_number_ = num;
   // Actuellement, : uniquement ROM 0 et 7
   if (plus_)
   {
      // ROM available ?
      if (rom_number_ & 0x80)
      {
         // Physical ROM
         rom_number_ = num & 0x9F;
      }
      else
      {
         // todo : Check this !!!
         //if (!rom_available_[rom_number_])
         //   rom_number_ = 0;
      }
   }
   else
   {
      if (!rom_available_[rom_number_])
         rom_number_ = 0;
   }
   SetMemoryMap();
}

void Memory::ConnectBank(unsigned char p, unsigned s, unsigned char b)
{
   connected_bank_ = (p << 3) | b | (s << 2);
   SetMemoryMap();
}

void Memory::SetMemoryMap ()
{
   unsigned char p = connected_bank_ & 0x38;
   p = p >> 3;
   unsigned char b = connected_bank_ & 0x3;
   unsigned char s = connected_bank_ & 0x4;
   s = s >> 2;

   if (!extended_ram_available_[p])
   {
      p = 0;
   }

   for (int i = 0; i < 4; i++)
   {
      ram_read_[i] = &ram_buffer_[i];
      ram_write_[i] = &ram_buffer_[i];
   }

   if ( s == 0)
   {
      // depending on bank :
      switch (b)
      {
      case 0: // RAM centrale lineaire bank deconnect�es
         {
         }
         break;
      case 1: // Bank 3 de la premiere page en &c000 - &ffff
         ram_read_[3] = &extended_ram_buffer_[p][3];
         ram_write_[3] = &extended_ram_buffer_[p][3];
         break;

      case 2:  // Premiere page en &0000-&ffff
         {
            for (int i = 0; i < 4; i++)
            {
               ram_read_[i] = &extended_ram_buffer_[p][i];
               ram_write_[i] = &extended_ram_buffer_[p][i];
            }
         }
         break;

      case 3:  // Bank 3 de la premiere page en &c000-&ffff et RAM centrale &c000-&ffff en &4000-&7fff
         ram_read_[3] = &extended_ram_buffer_[p][3];
         ram_write_[3] = &extended_ram_buffer_[p][3];

         ram_read_[1] = &ram_buffer_[3];
         ram_write_[1] = &ram_buffer_[3];

         break;
      default:
         // ERROR !
         break;
      }
   }
   else
   {
      // Connect page p bank b to &4000-&7FFF
      ram_read_[1] = &extended_ram_buffer_[p][b];
      ram_write_[1] = &extended_ram_buffer_[p][b];

   }
   // Pages where an internal ROM is enabled (ROMDIS acts on them, RAMDIS on the others)
   bool rom_page[4] = { false, false, false, false };
   if (inf_rom_connected_)
   {
      if (plus_)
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
            rom_page[0] = true;
            // ASIC IO unpaged
            asic_io_enabled_ = false;
            break;
         case 0x08:
            // ROM p 0x4000-0x7FFF
            ram_read_[1] = &current_cartridge_bank_->bank[p];
            rom_page[1] = true;
            // ASIC IO unpaged
            asic_io_enabled_ = false;
            break;
         case 0x10:
            // ROM p 0x8000-0xBFFF
            ram_read_[2] = &current_cartridge_bank_->bank[p];
            rom_page[2] = true;
            // ASIC IO unpaged
            asic_io_enabled_ = false;
            break;
         case 0x18:
            // ROM p 0x0000-0x3fff
            ram_read_[0] = &current_cartridge_bank_->bank[p];
            rom_page[0] = true;
            // ASIC IO paged
            asic_io_enabled_ = true;
            break;
         default:
            asic_io_enabled_ = true;
            break;
         }
      }
      else
      {
         ram_read_[0] = &lower_rom_;
         rom_page[0] = true;
      }
   }
   if (sup_rom_connected_)
   {
      // An upper ROM is enabled on #C000-#FFFF whichever one is selected
      rom_page[3] = true;
      if (plus_)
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
                  ram_read_[3] = &rom_[rom_number_];
               }
               else
               {
                  ram_read_[3] = &current_cartridge_bank_->bank[1];
               }
            }
         }
      }
      else
      {
         if (!rom_available_[rom_number_])
            rom_number_ = 0;

         ram_read_[3] = &rom_[rom_number_];
      }
   }

   // Expansion connector (ACCC : ROMDIS / RAMDIS of the 50 pins connector) : ROMDIS keeps the enabled ROM of a page
   // off the bus, RAMDIS deselects the internal RAM of the page, the card drives the bus instead.
   // PROVISIONAL (RealCpc README, 1 bis, P15) : RAMDIS also keeps the internal RAM from being written (gated /CAS).
   for (int i = 0; i < 4; i++)
   {
      const IExpansionDevice::MemoryWindow& window = expansion_windows_[i];
      write_from_[i] = 0;
      unsigned char* read = rom_page[i] ? (window.rom_dis ? window.rom_read : nullptr) : (window.ram_dis ? window.read : nullptr);
      if (read != nullptr)
         ram_read_[i] = reinterpret_cast<RamBank*>(read);
      if (window.ram_dis && window.ram_dis_on_writes)
      {
         if (window.write != nullptr)
         {
            ram_write_[i] = reinterpret_cast<RamBank*>(window.write);
            write_from_[i] = window.write_from;
         }
         else
         {
            ram_write_[i] = &write_sink_;
         }
      }
   }
}

void Memory::DMAStop(int channel)
{
   // Set DCSR bit to 0
   asic_io_[0x2C0F] &= ~( 1<<channel);
}
