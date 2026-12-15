#include "stdafx.h"
#include "MultifaceII.h"
#include "ExpansionPort.h"

#include <cstring>

#include "Multiface Two (Romantic Robot) (8D) (AmsDOS v05)_rom.h"

namespace
{
// Paging ports, then the snooped registers of the CPC
const IExpansionDevice::IoRange kMultifaceRanges[] = {
   { 0xFFFC, 0xFEE8 },   // #FEE8 / #FEE9 : page in, #FEEA / #FEEB : page out (A1)
   { 0xFF00, 0x7F00 },   // Gate Array
   { 0xFF00, 0xBC00 },   // CRTC register selection
   { 0xFF00, 0xBD00 },   // CRTC register write
   { 0xFF00, 0xF700 },   // PPI control
   { 0xFF00, 0xDF00 },   // upper ROM selection
};

// Where the card keeps the snooped registers (offsets in its #0000-#3FFF window, read by its ROM)
constexpr unsigned short kPpiControl = 0x37FF;
constexpr unsigned short kRomSelect = 0x3AAC;
constexpr unsigned short kCrtcSelect = 0x3CFF;
constexpr unsigned short kCrtcRegisters = 0x3DB0;
constexpr unsigned short kGaPen = 0x3FCF;
constexpr unsigned short kGaColours = 0x3F90;   // pens 0-15, border (pen bit 4) at #3FD0
constexpr unsigned short kGaRomConfig = 0x3FEF;
constexpr unsigned short kRamConfig = 0x3FFF;
}

MultifaceII::MultifaceII() : paged_in_(false), stop_pending_(false)
{
   memset(memory_, 0, sizeof(memory_));
   memcpy(memory_, MultiROMV05, sizeof(MultiROMV05));
}

int MultifaceII::IoRanges(const IoRange** ranges) const
{
   *ranges = kMultifaceRanges;
   return static_cast<int>(sizeof(kMultifaceRanges) / sizeof(kMultifaceRanges[0]));
}

void MultifaceII::PowerOn()
{
   memset(&memory_[kRamStart], 0, kMemorySize - kRamStart);
   stop_pending_ = false;
   SetPagedIn(false);
}

void MultifaceII::Reset()
{
   // The RAM keeps its content
   stop_pending_ = false;
   SetPagedIn(false);
}

void MultifaceII::SetState(bool paged_in, bool stop_pending)
{
   stop_pending_ = stop_pending;
   paged_in_ = !paged_in;
   SetPagedIn(paged_in);
}

void MultifaceII::SetPagedIn(bool paged_in)
{
   if (paged_in_ == paged_in)
      return;
   paged_in_ = paged_in;
   if (port_ != nullptr)
      port_->UpdateMemory();
}

bool MultifaceII::GetMemoryWindow(int page, MemoryWindow& window) const
{
   if (!paged_in_ || page != 0)
      return false;

   window.rom_dis = true;
   window.ram_dis = true;
   window.read = const_cast<unsigned char*>(memory_);
   window.write = const_cast<unsigned char*>(memory_);
   window.write_from = kRamStart;
   return true;
}

namespace
{
   const IDevice::Button kMultifaceButtons[] = {
      { "Stop", "STOP", "Freezes the running program in the menu of the Multiface II (NMI)" },
   };
}

int MultifaceII::Buttons(const Button** buttons) const
{
   *buttons = kMultifaceButtons;
   return static_cast<int>(sizeof kMultifaceButtons / sizeof kMultifaceButtons[0]);
}

bool MultifaceII::PressButton(const std::string& key)
{
   return key == "Stop" && Stop();
}

bool MultifaceII::Stop()
{
   if (port_ == nullptr || paged_in_)
      return false;
   stop_pending_ = true;
   port_->PulseNmi();
   return true;
}

void MultifaceII::NmiAcknowledge()
{
   if (stop_pending_)
   {
      stop_pending_ = false;
      SetPagedIn(true);
   }
}

void MultifaceII::IoWrite(unsigned short address, unsigned char data)
{
   switch (address >> 8)
   {
   case 0xFE:
      if ((address & 0xFFFC) == 0xFEE8)
         SetPagedIn((address & 0x0002) == 0);
      break;

   case 0x7F:
      // Gate Array : the function is in bits 7-6 of the data
      switch (data & 0xC0)
      {
      case 0x00:
         memory_[kGaPen] = data;
         break;
      case 0x40:
      {
         const unsigned char pen = memory_[kGaPen];
         memory_[kGaColours | ((pen & 0x10) << 2) | (pen & 0x0F)] = data;
         break;
      }
      case 0x80:
         memory_[kGaRomConfig] = data;
         break;
      default:
         memory_[kRamConfig] = data;
         break;
      }
      break;

   case 0xBC:
      memory_[kCrtcSelect] = data;
      break;

   case 0xBD:
      memory_[kCrtcRegisters + (memory_[kCrtcSelect] & 0x0F)] = data;
      break;

   case 0xF7:
      memory_[kPpiControl] = data;
      break;

   case 0xDF:
      memory_[kRomSelect] = data;
      break;

   default:
      break;
   }
}
