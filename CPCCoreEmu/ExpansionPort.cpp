#include "stdafx.h"
#include "ExpansionPort.h"
#include "IClockable.h"
#include "Memoire.h"
#include "CRTC.h"
#include "SoundMixer.h"

#include <cstring>

ExpansionPort::ExpansionPort() : nb_devices_(0), nb_int_(0), nmi_line_(nullptr), memory_(nullptr)
{
   memset(devices_, 0, sizeof(devices_));
   memset(deadline_, 0, sizeof(deadline_));
   memset(int_, 0, sizeof(int_));
   memset(io_table_, 0, sizeof(io_table_));
}

bool ExpansionPort::Plug(IExpansionDevice* device)
{
   if (device == nullptr || nb_devices_ == kMaxDevices || IsPlugged(device))
      return false;

   devices_[nb_devices_] = device;
   deadline_[nb_devices_] = 0;
   int_[nb_devices_] = false;
   wait_[nb_devices_] = false;
   ++nb_devices_;
   RebuildDecodeTable();

   // Powered by the CPC from now on
   device->Plugged(this);
   UpdateMemory();
   UpdateSound();
   return true;
}

bool ExpansionPort::Unplug(IExpansionDevice* device)
{
   for (int i = 0; i < nb_devices_; i++)
   {
      if (devices_[i] != device)
         continue;

      // Its lines go back to inactive
      if (int_[i]) --nb_int_;
      if (wait_[i]) --nb_wait_;

      for (int j = i; j < nb_devices_ - 1; j++)
      {
         devices_[j] = devices_[j + 1];
         deadline_[j] = deadline_[j + 1];
         int_[j] = int_[j + 1];
         wait_[j] = wait_[j + 1];
      }
      --nb_devices_;
      devices_[nb_devices_] = nullptr;
      RebuildDecodeTable();

      wait_[nb_devices_] = false;
      device->Unplugged();
      UpdateMemory();
      UpdateSound();
      return true;
   }
   return false;
}

bool ExpansionPort::IsPlugged(const IExpansionDevice* device) const
{
   for (int i = 0; i < nb_devices_; i++)
      if (devices_[i] == device) return true;
   return false;
}

void ExpansionPort::RebuildDecodeTable()
{
   memset(io_table_, 0, sizeof(io_table_));
   for (int i = 0; i < nb_devices_; i++)
   {
      const IExpansionDevice::IoRange* ranges = nullptr;
      const int nb_ranges = devices_[i]->IoRanges(&ranges);
      for (unsigned int high = 0; high < 256; high++)
      {
         // A window reaches this value of A15-A8 when some address with these high bits matches it
         bool decoded = false;
         for (int r = 0; r < nb_ranges && !decoded; r++)
         {
            decoded = (((high << 8) ^ ranges[r].value) & ranges[r].mask & 0xFF00) == 0;
         }
         if (decoded)
         {
            IoEntry& entry = io_table_[high];
            entry.index[entry.nb++] = static_cast<unsigned char>(i);
         }
      }
   }
}

unsigned char ExpansionPort::InterruptAcknowledge()
{
   unsigned char data = 0xFF;
   for (int i = 0; i < nb_devices_; i++)
   {
      unsigned char vector = 0xFF;
      if (devices_[i]->InterruptAcknowledge(vector))
         data &= vector;
   }
   return data;
}

void ExpansionPort::Reset()
{
   for (int i = 0; i < nb_devices_; i++)
      devices_[i]->Reset();
}

void ExpansionPort::PowerOn()
{
   for (int i = 0; i < nb_devices_; i++)
   {
      deadline_[i] = 0;
      devices_[i]->PowerOn();
   }
}

void ExpansionPort::SetInt(const IExpansionDevice* device, bool active)
{
   for (int i = 0; i < nb_devices_; i++)
   {
      if (devices_[i] == device)
      {
         if (int_[i] != active)
         {
            int_[i] = active;
            nb_int_ += active ? 1 : -1;
         }
         return;
      }
   }
}

void ExpansionPort::PulseLpen()
{
   if (crtc_ != nullptr)
      crtc_->LightPenStrobe();
}

void ExpansionPort::PulseNmi()
{
   if (nmi_line_ != nullptr)
      nmi_line_->Tick();
}

void ExpansionPort::UpdateMemory()
{
   if (memory_ == nullptr)
      return;

   // ROMDIS and RAMDIS are two open collector lines : a ROM card can take the reads of a page while a RAM card takes
   // its writes (the upper ROM enabled over an expansion bank). Each line, and the memory behind it, comes from the
   // first card of the chain that asserts it.
   IExpansionDevice::MemoryWindow windows[4];
   for (int page = 0; page < 4; page++)
   {
      IExpansionDevice::MemoryWindow& merged = windows[page];
      for (int i = 0; i < nb_devices_ && !(merged.rom_dis && merged.ram_dis); i++)
      {
         IExpansionDevice::MemoryWindow window;
         if (!devices_[i]->GetMemoryWindow(page, window))
            continue;
         if (window.rom_dis && !merged.rom_dis)
         {
            merged.rom_dis = true;
            merged.rom_read = window.read;
         }
         if (window.ram_dis && !merged.ram_dis)
         {
            merged.ram_dis = true;
            merged.ram_dis_on_writes = window.ram_dis_on_writes;
            merged.read = window.read;
            merged.write = window.write;
            merged.write_from = window.write_from;
         }
      }
   }
   memory_->SetExpansionWindows(windows);
}

void ExpansionPort::SetWait(const IExpansionDevice* device, bool active)
{
   for (int i = 0; i < nb_devices_; i++)
   {
      if (devices_[i] == device)
      {
         if (wait_[i] != active)
         {
            wait_[i] = active;
            nb_wait_ += active ? 1 : -1;
         }
         return;
      }
   }
}

void ExpansionPort::UpdateSound()
{
   int nb_sound = 0;
   for (int i = 0; i < nb_devices_; i++)
      if (devices_[i]->HasSound()) ++nb_sound;
   if (mixer_ != nullptr)
   {
      if (nb_sound_ == 0 && nb_sound != 0) mixer_->AddExternalSource(this);
      if (nb_sound_ != 0 && nb_sound == 0) mixer_->RemoveExternalSource(this);
   }
   nb_sound_ = nb_sound;
}

double ExpansionPort::GetSoundVolume()
{
   double level = 0.0;
   for (int i = 0; i < nb_devices_; i++)
      if (devices_[i]->HasSound()) level += devices_[i]->SoundLevel();
   return level;
}
