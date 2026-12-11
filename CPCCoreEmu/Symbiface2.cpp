#include "stdafx.h"
#include "Symbiface2.h"
#include "ExpansionPort.h"

#include <algorithm>
#include <ctime>

#include "StateStream.h"

namespace
{
   // #FD06-#FD0F (IDE), #FD10-#FD17 (mouse, RTC), and the RAM configuration register (A15 = 0)
   const IExpansionDevice::IoRange kSf2Ranges[] = { { 0xFFF0, 0xFD00 }, { 0xFFF8, 0xFD10 }, { 0x8000, 0x0000 } };

   const IDevice::Setting kSf2Settings[] = {
      { "Master", "IDE master", IDevice::Setting::Type::Image, "",
        "Image of the master drive (raw 512-byte sectors : a hard disk or CompactFlash image)", 0, 0, nullptr,
        "*.img;*.hdd;*.bin;*.*" },
      { "Slave", "IDE slave", IDevice::Setting::Type::Image, "",
        "Image of the slave drive (raw 512-byte sectors)", 0, 0, nullptr, "*.img;*.hdd;*.bin;*.*" },
      { "Ram", "512 KB RAM", IDevice::Setting::Type::Bool, "1",
        "The RAM expansion of the board (dk'tronics register, banks 0-7)", 0, 0, nullptr, nullptr },
   };

   RamExpansion::Params RamParams()
   {
      RamExpansion::Params params;
      params.id = "symbiface2_ram";
      params.name = "SYMBiFACE II RAM";
      params.banks = 8;
      params.first_bank = 0;
      params.scheme = RamExpansion::BankScheme::Data;
      return params;
   }

   constexpr unsigned int kStateVersion = 1;
}

Symbiface2::Symbiface2() : master_(0), slave_(1), ram_(RamParams())
{
   SetHostTime();
}

int Symbiface2::IoRanges(const IoRange** ranges) const
{
   *ranges = kSf2Ranges;
   return static_cast<int>(sizeof kSf2Ranges / sizeof kSf2Ranges[0]);
}

void Symbiface2::SetHostTime()
{
   // The battery kept the clock counting : the time of the host
   const std::time_t now = std::time(nullptr);
   std::tm local = {};
#ifdef _WIN32
   localtime_s(&local, &now);
#else
   localtime_r(&now, &local);
#endif
   rtc_.SetTime(local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec,
                local.tm_wday + 1);
}

void Symbiface2::Plugged(ExpansionPort* port)
{
   IExpansionDevice::Plugged(port);
   SetHostTime();
}

void Symbiface2::Unplugged()
{
   ram_.Unplugged();
   IExpansionDevice::Unplugged();
}

void Symbiface2::PowerOn()
{
   ram_.Plugged(port_);   // the RAM content is lost
   Reset();
}

void Symbiface2::Reset()
{
   ram_.Reset();
   master_.Reset();
   slave_.Reset();
   data_high_ = false;
   mouse_bytes_.clear();
}

unsigned int Symbiface2::Tick()
{
   // 1/4096 s : 976.5625 ticks of 4 MHz, the remainder carried
   rtc_.Tick();
   if (++report_count_ >= kTicksPerReport)
   {
      report_count_ = 0;
      MouseReport();
   }
   const unsigned int sixteenths = 15625 + tick_remainder_;
   tick_remainder_ = sixteenths % 16;
   return sixteenths / 16;
}

void Symbiface2::IoWrite(unsigned short address, unsigned char data)
{
   if ((address & 0x8000) == 0 && ram_enabled_)
      ram_.IoWrite(address, data);
   if ((address & 0xFF00) != 0xFD00)
      return;
   switch (address)
   {
   case kAltStatus:
      master_.WriteDeviceControl(data);
      slave_.WriteDeviceControl(data);
      break;
   case kData:
      if (!data_high_)
      {
         data_latch_ = data;
      }
      else
      {
         SelectedDrive().WriteData(static_cast<uint16_t>(data_latch_ | (data << 8)));
      }
      data_high_ = !data_high_;
      break;
   case 0xFD09: case 0xFD0A: case 0xFD0B: case 0xFD0C: case 0xFD0D: case 0xFD0E: case 0xFD0F:
      master_.WriteRegister(address & 7, data);
      slave_.WriteRegister(address & 7, data);
      break;
   case kRtcData:
      rtc_.Write(rtc_address_, data);
      break;
   case kRtcAddress:
      rtc_address_ = data & 0x7F;
      break;
   default:
      break;
   }
}

bool Symbiface2::IoRead(unsigned short address, unsigned char& data)
{
   AtaDrive& drive = SelectedDrive();
   switch (address)
   {
   case kAltStatus:
      data = drive.Present() ? drive.AlternateStatus() : 0x00;
      return true;
   case kDriveAddress:
      data = 0xFF;
      return true;
   case kData:
      if (!data_high_)
      {
         const uint16_t word = drive.Present() ? drive.ReadData() : 0;
         data_latch_ = static_cast<uint8_t>(word >> 8);
         data = static_cast<unsigned char>(word);
      }
      else
      {
         data = data_latch_;
      }
      data_high_ = !data_high_;
      return true;
   case 0xFD09: case 0xFD0A: case 0xFD0B: case 0xFD0C: case 0xFD0D: case 0xFD0E: case 0xFD0F:
      data = drive.Present() ? drive.ReadRegister(address & 7) : 0x00;
      return true;
   case kMouse:
      if (mouse_bytes_.empty())
      {
         data = 0;
      }
      else
      {
         data = mouse_bytes_.front();
         mouse_bytes_.pop_front();
      }
      return true;
   case kRtcData:
      data = rtc_.Read(rtc_address_);
      return true;
   default:
      return false;
   }
}

bool Symbiface2::GetMemoryWindow(int page, MemoryWindow& window) const
{
   return ram_enabled_ && ram_.GetMemoryWindow(page, window);
}

void Symbiface2::HostMove(int dx, int dy)
{
   mouse_dx_ = std::clamp(mouse_dx_ + dx, -256, 256);
   mouse_dy_ = std::clamp(mouse_dy_ - dy, -256, 256);   // the host counts downwards, the report upwards
}

void Symbiface2::HostButtons(unsigned char buttons)
{
   mouse_buttons_ = buttons & (kLeftButton | kRightButton | kMiddleButton);
}

void Symbiface2::HostWheel(int notches)
{
   mouse_wheel_ = std::clamp(mouse_wheel_ - notches, -64, 64);   // positive downwards
}

void Symbiface2::MouseReport()
{
   // A report while something changed, once the previous one is read
   if (!mouse_bytes_.empty() || (mouse_dx_ == 0 && mouse_dy_ == 0 && mouse_wheel_ == 0 && mouse_buttons_ == sent_buttons_))
      return;
   const int x = std::clamp(mouse_dx_, -32, 31);
   const int y = std::clamp(mouse_dy_, -32, 31);
   mouse_dx_ -= x;
   mouse_dy_ -= y;
   mouse_bytes_.push_back(static_cast<unsigned char>(0x40 | (x & 0x3F)));
   mouse_bytes_.push_back(static_cast<unsigned char>(0x80 | (y & 0x3F)));
   mouse_bytes_.push_back(static_cast<unsigned char>(0xC0 | mouse_buttons_));
   sent_buttons_ = mouse_buttons_;
   if (mouse_wheel_ != 0)
   {
      const int wheel = std::clamp(mouse_wheel_, -16, 15);
      mouse_wheel_ -= wheel;
      mouse_bytes_.push_back(static_cast<unsigned char>(0xE0 | (wheel & 0x1F)));
   }
}

int Symbiface2::Settings(const Setting** settings) const
{
   *settings = kSf2Settings;
   return static_cast<int>(sizeof kSf2Settings / sizeof kSf2Settings[0]);
}

std::string Symbiface2::GetSetting(const std::string& key) const
{
   if (key == "Master") return drive_paths_[0];
   if (key == "Slave") return drive_paths_[1];
   if (key == "Ram") return ram_enabled_ ? "1" : "0";
   return std::string();
}

bool Symbiface2::SetSetting(const std::string& key, const std::string& value)
{
   if (key != "Ram" || (value != "0" && value != "1"))
      return false;
   const bool enabled = value == "1";
   if (enabled == ram_enabled_)
      return true;
   ram_enabled_ = enabled;
   if (port_ != nullptr)
      port_->UpdateMemory();
   return true;
}

bool Symbiface2::SetStorageSetting(const std::string& key, const std::string& path, std::unique_ptr<IHostStorage> storage)
{
   const int device = key == "Master" ? 0 : key == "Slave" ? 1 : -1;
   if (device < 0 || (storage != nullptr && !storage->HasSectors()))
      return false;
   drive_paths_[device] = storage != nullptr ? path : std::string();
   Drive(device).SetMedium(std::move(storage));
   return true;
}

std::string Symbiface2::SettingNote(const std::string& key) const
{
   const int device = key == "Master" ? 0 : key == "Slave" ? 1 : -1;
   if (device < 0)
      return std::string();
   AtaDrive& drive = const_cast<Symbiface2*>(this)->Drive(device);
   if (!drive.Present())
      return "no drive";
   const uint64_t megabytes = drive.Medium()->SectorCount() / 2048;
   return std::to_string(megabytes) + " MB" + (drive.Medium()->IsReadOnly() ? ", read only" : "");
}

void Symbiface2::SaveState(std::vector<unsigned char>& out) const
{
   StateWriter state(out);
   state.U8(kStateVersion);
   master_.SaveState(state);
   slave_.SaveState(state);
   state.Bool(data_high_);
   state.U8(data_latch_);
   rtc_.SaveState(state);
   state.U8(rtc_address_);
   state.U32(tick_remainder_);
   state.U32(static_cast<uint32_t>(report_count_));
   std::vector<unsigned char> ram;
   ram_.SaveState(ram);
   state.Bytes(ram);
   state.Bytes(std::vector<unsigned char>(mouse_bytes_.begin(), mouse_bytes_.end()));
   state.U8(sent_buttons_);
}

bool Symbiface2::LoadState(const unsigned char* data, size_t size)
{
   StateReader state(data, size);
   if (state.U8() != kStateVersion)
      return false;
   if (!master_.LoadState(state) || !slave_.LoadState(state))
      return false;
   const bool data_high = state.Bool();
   const uint8_t data_latch = static_cast<uint8_t>(state.U8());
   if (!rtc_.LoadState(state))
      return false;
   const uint8_t rtc_address = static_cast<uint8_t>(state.U8() & 0x7F);
   const unsigned int remainder = static_cast<unsigned int>(state.U32());
   const int report_count = static_cast<int>(state.U32());
   const std::vector<unsigned char> ram = state.Bytes();
   const std::vector<unsigned char> mouse = state.Bytes();
   const uint8_t sent_buttons = static_cast<uint8_t>(state.U8());
   if (!state.Ok() || remainder >= 16 || report_count < 0 || report_count >= kTicksPerReport || mouse.size() > 4
       || !ram_.LoadState(ram.data(), ram.size()))
      return false;
   data_high_ = data_high;
   data_latch_ = data_latch;
   rtc_address_ = rtc_address;
   tick_remainder_ = remainder;
   report_count_ = report_count;
   mouse_bytes_.assign(mouse.begin(), mouse.end());
   sent_buttons_ = sent_buttons;
   return true;
}
