#include "stdafx.h"
#include "M4Board.h"
#include "Ch376.h"
#include "ExpansionPort.h"
#include "StateStream.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace
{
   const IDevice::Setting kM4Settings[] = {
      { "SdCard", "microSD card", IDevice::Setting::Type::Folder, "",
        "Host folder seen as the microSD card of the M4", 0, 0, nullptr, nullptr },
      { "SdImage", "microSD card image", IDevice::Setting::Type::Image, "",
        "Raw image of a microSD card with its FAT (FAT12, FAT16, FAT32) ; replaces the folder", 0, 0, nullptr,
        "*.img;*.bin;*.*" },
      { "Rom", "M4 ROM", IDevice::Setting::Type::File, "M4ROM.BIN",
        "Z80 ROM of the M4 (M4ROM.BIN, in the firmware M4FIRM.BIN) ; a M4ROM.BIN at the root of the card replaces it",
        0, 0, nullptr, "*.bin;*.rom" },
      { "RomSlot", "ROM number", IDevice::Setting::Type::Integer, "6",
        "Upper ROM number of the M4 ROM (romconfig.bin) : 6 by default, 7 replaces AMSDOS", 0, 255, nullptr, nullptr },
      { "NmiRom", "NMI ROM", IDevice::Setting::Type::File, "M4NMI.BIN",
        "Hack menu of the M4 (M4NMI.BIN : nmirom.s of github M4Duke/m4hackmenu, in the firmware M4FIRM.BIN)", 0, 0,
        nullptr, "*.bin;*.rom" },
      { "Network", "Network", IDevice::Setting::Type::Bool, "0",
        "WiFi of the M4 : the programs of the CPC reach the network of the host (TCP, HTTP) ; incoming connections on "
        "127.0.0.1 only", 0, 0, nullptr, nullptr },
   };

   // "[@]host[:port]/path[>file]" (|HTTPGET), "host[:port]/path, offset=n" (|HTTPMEM), "http://" removed
   bool ParseUrl(std::string url, std::string& host, uint16_t& port, std::string& path)
   {
      const size_t start = url.find_first_not_of(' ');
      url = start == std::string::npos ? std::string() : url.substr(start);
      if (url.size() > 7 && (url.compare(0, 7, "http://") == 0 || url.compare(0, 7, "HTTP://") == 0)) url = url.substr(7);
      const size_t slash = url.find('/');
      const std::string authority = url.substr(0, slash);
      path = slash == std::string::npos ? "/" : url.substr(slash);
      const size_t colon = authority.find(':');
      host = authority.substr(0, colon);
      port = 80;
      if (colon != std::string::npos)
      {
         const int number = std::atoi(authority.c_str() + colon + 1);
         if (number <= 0 || number > 65535) return false;
         port = static_cast<uint16_t>(number);
      }
      return !host.empty();
   }

   uint32_t Read32(const std::vector<unsigned char>& in, size_t at)
   {
      uint32_t value = 0;
      for (size_t i = 0; i < 4 && at + i < in.size(); i++) value |= static_cast<uint32_t>(in[at + i]) << (8 * i);
      return value;
   }

   std::string IpText(uint32_t ip)
   {
      return std::to_string(ip >> 24) + "." + std::to_string((ip >> 16) & 0xFF) + "." + std::to_string((ip >> 8) & 0xFF)
             + "." + std::to_string(ip & 0xFF);
   }

   uint32_t IpValue(const std::string& text)
   {
      uint32_t ip = 0;
      int parts = 0;
      size_t at = 0;
      while (parts < 4 && at <= text.size())
      {
         ip = (ip << 8) | (static_cast<uint32_t>(std::atoi(text.c_str() + at)) & 0xFF);
         parts++;
         const size_t dot = text.find('.', at);
         if (dot == std::string::npos) break;
         at = dot + 1;
      }
      return parts == 4 ? ip : 0;
   }

   const IDevice::Button kM4Buttons[] = {
      { "Hack", "HACK", "Freezes the running program in the hack menu of the M4 (snapshot, pokes, memory)" },
   };

   // DATAPORT, ACKPORT (A15-A8), every OUT with A13 = 0 (the ROM select latch), and the snooped chips : A15 = 0 (Gate
   // Array, RAM configuration), A14 = 0 (CRTC), A11 = 0 (PPI)
   const IExpansionDevice::IoRange kM4Ranges[] = { { 0xFF00, M4Board::kDataPort }, { 0xFF00, M4Board::kAckPort },
                                                   { 0x2000, 0x0000 }, { 0x8000, 0x0000 }, { 0x4000, 0x0000 },
                                                   { 0x0800, 0x0000 } };

   std::string Upper(std::string text)
   {
      for (char& c : text) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
      return text;
   }

   // "NAME    EXT" -> "NAME.EXT"
   std::string DottedShortName(const std::string& short_name)
   {
      std::string base = short_name.substr(0, 8), ext = short_name.substr(8, 3);
      base.erase(base.find_last_not_of(' ') + 1);
      ext.erase(ext.find_last_not_of(' ') + 1);
      return ext.empty() ? base : base + "." + ext;
   }

   // Wildcards '*' and '?', whatever the case
   bool Glob(const char* pattern, const char* name)
   {
      if (*pattern == 0) return *name == 0;
      if (*pattern == '*')
      {
         for (const char* at = name;; at++)
         {
            if (Glob(pattern + 1, at)) return true;
            if (*at == 0) return false;
         }
      }
      if (*name == 0) return false;
      if (*pattern != '?' && std::toupper(static_cast<unsigned char>(*pattern)) != std::toupper(static_cast<unsigned char>(*name)))
         return false;
      return Glob(pattern + 1, name + 1);
   }

   bool HasWildcards(const std::string& name) { return name.find_first_of("*?") != std::string::npos; }

   std::vector<std::string> SplitPath(const std::string& name)
   {
      std::vector<std::string> parts;
      std::string part;
      for (char c : name + "/")
      {
         if (c == '/' || c == '\\')
         {
            // FAT ignores the trailing spaces of a name
            part.erase(part.find_last_not_of(' ') + 1);
            if (!part.empty()) parts.push_back(part);
            part.clear();
         }
         else
         {
            part += c;
         }
      }
      return parts;
   }

   std::string String(const std::vector<unsigned char>& in, size_t from)
   {
      std::string text;
      for (size_t i = from; i < in.size() && in[i] != 0; i++) text += static_cast<char>(in[i]);
      return text;
   }

   void Append(std::vector<unsigned char>& out, const std::string& text, bool terminator = true)
   {
      out.insert(out.end(), text.begin(), text.end());
      if (terminator) out.push_back(0);
   }

   void Append32(std::vector<unsigned char>& out, uint64_t value)
   {
      const uint32_t v = value > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<uint32_t>(value);
      for (int i = 0; i < 4; i++) out.push_back(static_cast<unsigned char>(v >> (8 * i)));
   }

   // A whole file of the card
   bool ReadCardFile(IHostStorage* card, const std::string& path, std::vector<unsigned char>& content)
   {
      content.clear();
      const IHostStorage::Handle handle = card->Open(path, IHostStorage::OpenMode::Read);
      if (handle == IHostStorage::kNoHandle)
         return false;
      const uint64_t size = card->Size(handle);
      // A DSK image is a few hundred KB : a file far larger is not one
      if (size > 16 * 1024 * 1024)
      {
         card->Close(handle);
         return false;
      }
      content.resize(static_cast<size_t>(size));
      const int read = size == 0 ? 0 : card->Read(handle, content.data(), static_cast<int>(size));
      card->Close(handle);
      return read == static_cast<int>(size);
   }

   bool EndsWithDsk(const std::string& name)
   {
      return name.size() > 4 && Upper(name.substr(name.size() - 4)) == ".DSK";
   }

   // 1 : without the hack menu ; 2 : the NMI ROM and its state at the end ; 3 : the WiFi (power, configuration,
   // C_HTTPGETMEM buffer ; the sockets of the host are not kept : closed by a load)
   constexpr unsigned int kStateVersion = 3;

   // Error texts of ERA, REN, MKDIR and COPYF (PROVISIONAL : the texts of the firmware are not published)
   std::string ErrorText(unsigned char result)
   {
      switch (result)
      {
      case M4Board::FR_NO_FILE: return "File not found.\r\n";
      case M4Board::FR_NO_PATH: return "Path not found.\r\n";
      case M4Board::FR_INVALID_NAME: return "Invalid name.\r\n";
      case M4Board::FR_DENIED: return "Access denied.\r\n";
      case M4Board::FR_EXIST: return "Already exists.\r\n";
      case M4Board::FR_WRITE_PROTECTED: return "Write protected.\r\n";
      case M4Board::FR_NOT_READY: return "No SD card.\r\n";
      default: return "Error.\r\n";
      }
   }
}

M4Board::M4Board() : image_(kRomSize, 0), nmi_image_(kRomSize, 0)
{
}

M4Board::~M4Board()
{
   // The sockets of the host closed, the threads of a lookup or a download ended
   port_ = nullptr;
   CloseNetwork();
}

template <class F> void M4Board::Remap(F change)
{
   const unsigned char* upper = UpperRom();
   const unsigned char* lower = LowerRom();
   const bool nmi_mapped = nmi_mapped_, nmi_ram_dis = nmi_ram_dis_;
   change();
   if (port_ != nullptr
       && (upper != UpperRom() || lower != LowerRom() || nmi_mapped != nmi_mapped_ || nmi_ram_dis != nmi_ram_dis_))
      port_->UpdateMemory();
}

///////////////////////////////////////////////////
// Settings

int M4Board::Settings(const Setting** settings) const
{
   *settings = kM4Settings;
   return static_cast<int>(sizeof kM4Settings / sizeof kM4Settings[0]);
}

std::string M4Board::GetSetting(const std::string& key) const
{
   if (key == "SdCard") return card_path_;
   if (key == "SdImage") return card_image_path_;
   if (key == "Rom") return rom_path_;
   if (key == "RomSlot") return std::to_string(slot_);
   if (key == "NmiRom") return nmi_rom_path_;
   if (key == "Network") return network_allowed_ ? "1" : "0";
   return std::string();
}

bool M4Board::SetSetting(const std::string& key, const std::string& value)
{
   if (key == "Network")
   {
      if (value != "0" && value != "1")
         return false;
      network_allowed_ = value == "1";
      if (network_allowed_ && network_ == nullptr)
      {
         network_.reset(new HostNetwork());
         local_ip_ = HostNetwork::LocalAddress();
      }
      if (!network_allowed_) CloseNetwork();
      return true;
   }
   if (key != "RomSlot" || value.empty() || value.size() > 3
       || !std::all_of(value.begin(), value.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; }))
      return false;
   const int slot = std::stoi(value);
   if (slot > 255)
      return false;
   Remap([&] {
      slot_ = slot;
      if (!config_from_card_) config_.m4_rom_number = slot;
   });
   return true;
}

bool M4Board::SetFileSetting(const std::string& key, const std::string& path, const unsigned char* data, size_t size)
{
   if (key == "NmiRom")
   {
      nmi_rom_path_ = (data != nullptr && size != 0) ? path : std::string();
      nmi_rom_file_.clear();
      if (data != nullptr && size != 0) nmi_rom_file_.assign(data, data + std::min<size_t>(size, kRomSize));
      // As the firmware flashed with a new NMI ROM : loaded again, its snooped registers lost
      Remap([&] { LoadNmiImage(); });
      return path.empty() || !nmi_rom_file_.empty();
   }
   if (key != "Rom")
      return false;
   rom_path_ = (data != nullptr && size != 0) ? path : std::string();
   rom_file_.clear();
   if (data != nullptr && size != 0)
   {
      // A ROM saved by AMSDOS : its 128-byte header first (checksum of bytes 0-66 in 67-68)
      if (size > 128)
      {
         unsigned int sum = 0;
         for (int i = 0; i < 67; i++) sum += data[i];
         if (sum != 0 && (sum & 0xFFFF) == static_cast<unsigned int>(data[67] | (data[68] << 8)))
         {
            data += 128;
            size -= 128;
         }
      }
      rom_file_.assign(data, data + std::min<size_t>(size, kRomSize));
   }
   // As the firmware flashed with a new ROM : the page is loaded again
   LoadImage();
   return path.empty() || !rom_file_.empty();
}

bool M4Board::SetStorageSetting(const std::string& key, const std::string& path, std::unique_ptr<IHostStorage> storage)
{
   // A folder or an image : the last one set is in the slot. The firmware works on the FAT (FatFs) : an image needs one.
   if ((key != "SdCard" && key != "SdImage") || (storage != nullptr && !storage->HasFiles()))
      return false;
   const bool image = key == "SdImage";
   (image ? card_image_path_ : card_path_) = storage != nullptr ? path : std::string();
   if (storage == nullptr && (card_ == nullptr || card_is_image_ != image))
      return true;   // not the one in the slot : nothing removed
   CloseAll();
   card_ = std::move(storage);
   card_is_image_ = image && card_ != nullptr;
   cwd_.clear();
   dsk_ = DskImage();
   dsk_name_.clear();
   listing_set_ = false;
   LoadNetworkConfig();
   // A card inserted : the firmware reads its ROM board again. The ROM page is not loaded again (its M4ROM.BIN is
   // read at power on) : the M4 ROM keeps its variables there while the CPC runs.
   Remap([&] { LoadRomBoard(); });
   return true;
}

std::string M4Board::SettingNote(const std::string& key) const
{
   if (key == "SdCard" || key == "SdImage")
   {
      const bool image = key == "SdImage";
      if ((image ? card_image_path_ : card_path_).empty()) return "empty";
      if (card_ == nullptr) return "empty";
      if (card_is_image_ != image) return "not used : the other medium is in the microSD slot";
      return card_->IsReadOnly() ? "write protected" : std::string();
   }
   if (key == "Rom" && !has_rom_) return "no ROM : the card is not seen";
   if (key == "NmiRom" && !has_nmi_rom_) return "no NMI ROM : the HACK button does nothing";
   if (key == "Network" && network_allowed_) return "IP " + IpText(local_ip_);
   if (key == "RomSlot" && config_from_card_) return "/M4/romconfig.bin : ROM " + std::to_string(config_.m4_rom_number);
   return std::string();
}

///////////////////////////////////////////////////
// The card on the connector

int M4Board::Buttons(const Button** buttons) const
{
   *buttons = kM4Buttons;
   return static_cast<int>(sizeof kM4Buttons / sizeof kM4Buttons[0]);
}

bool M4Board::PressButton(const std::string& key)
{
   // The microcontroller pulls /NMI ; it maps the NMI ROM on the NMI response (NmiAcknowledge)
   if (key != "Hack" || port_ == nullptr || !has_nmi_rom_ || nmi_mapped_ || hack_pending_ || card_ == nullptr
       || card_->IsReadOnly())
      return false;
   // The menu keeps the RAM in /m4/tmp1.bin : the folder of the firmware (made at its first start), made here when
   // the card has none. Without it the menu would restore the RAM from a file it could not write.
   IHostStorage::Entry entry;
   std::vector<std::string> folder;
   bool exists = false;
   if (!Resolve("/M4", true, folder, exists))
      return false;
   if (!exists && !card_->MakeDirectory(Join(folder)))
      return false;
   if (exists && (!card_->Stat(Join(folder), entry) || !entry.directory))
      return false;
   hack_pending_ = true;
   port_->PulseNmi();
   return true;
}

int M4Board::IoRanges(const IoRange** ranges) const
{
   *ranges = kM4Ranges;
   return static_cast<int>(sizeof kM4Ranges / sizeof kM4Ranges[0]);
}

void M4Board::LoadNmiImage()
{
   std::fill(nmi_image_.begin(), nmi_image_.end(), 0);
   std::copy(nmi_rom_file_.begin(), nmi_rom_file_.end(), nmi_image_.begin());
   has_nmi_rom_ = !nmi_rom_file_.empty();
   hack_pending_ = false;
   nmi_mapped_ = false;
   nmi_ram_dis_ = false;
   nmi_off_armed_ = false;
}

void M4Board::LoadImage()
{
   const unsigned char* upper = UpperRom();
   std::fill(image_.begin(), image_.end(), 0);
   has_rom_ = false;
   // The firmware takes M4ROM.BIN at the root of the card when there is one
   std::vector<unsigned char> from_card;
   if (card_ != nullptr)
   {
      bool exists = false;
      std::vector<std::string> parts;
      if (Resolve("/M4ROM.BIN", false, parts, exists) && exists)
      {
         const IHostStorage::Handle handle = card_->Open(Join(parts), IHostStorage::OpenMode::Read);
         if (handle != IHostStorage::kNoHandle)
         {
            from_card.resize(kRomSize);
            const int read = card_->Read(handle, from_card.data(), kRomSize);
            card_->Close(handle);
            from_card.resize(read > 0 ? read : 0);
         }
      }
   }
   const std::vector<unsigned char>& rom = from_card.empty() ? rom_file_ : from_card;
   if (!rom.empty())
   {
      std::copy(rom.begin(), rom.end(), image_.begin());
      has_rom_ = true;
   }
   if (port_ != nullptr && (upper != nullptr || UpperRom() != nullptr))
      port_->UpdateMemory();
}

const unsigned char* M4Board::UpperRom() const
{
   // The M4 ROM, then the slot answering to the number latched
   if (has_rom_ && rom_enabled_ && config_.m4_rom_enabled && latch_ == config_.m4_rom_number && Enabled(latch_))
      return image_.data();
   const int slot = latch_ - config_.range_start;
   if (slot >= 0 && slot < config_.total_roms && Enabled(latch_))
      return SlotRom(slot);
   return nullptr;
}

const unsigned char* M4Board::LowerRom() const
{
   if (!config_.lower_enabled || lower_map_ != 1 || roms_off_ || config_.lower_slot >= config_.total_roms)
      return nullptr;
   return SlotRom(config_.lower_slot);
}

void M4Board::LoadRomBoard()
{
   // Without /M4/romconfig.bin : the M4 ROM at the number of the setting, no slot
   config_ = RomConfig();
   config_.m4_rom_number = slot_;
   config_from_card_ = false;
   for (std::vector<unsigned char>& slot : slots_) slot.clear();
   if (card_ == nullptr)
      return;

   std::vector<std::string> folder, config_path, slots_path;
   bool folder_exists = false, config_exists = false, slots_exists = false;
   IHostStorage::Entry entry;
   if (!Resolve("/M4", false, folder, folder_exists) || !folder_exists || !card_->Stat(Join(folder), entry) || !entry.directory)
      return;
   Resolve("/M4/romconfig.bin", true, config_path, config_exists);
   Resolve("/M4/romslots.bin", true, slots_path, slots_exists);

   // First start of the card with this folder : the two files, no ROM in the slots
   if ((!config_exists || !slots_exists) && !card_->IsReadOnly())
   {
      if (!config_exists)
      {
         std::vector<unsigned char> config(kRomConfigHeader + kNbSlots * kRomConfigEntry, 0);
         const int header[8] = { kNbSlots, slot_, 1, 0, 0, 31, 0, 0 };
         for (int i = 0; i < 8; i++)
            for (int b = 0; b < 4; b++) config[i * 4 + b] = static_cast<unsigned char>(header[i] >> (8 * b));
         const IHostStorage::Handle handle = card_->Open(Join(config_path), IHostStorage::OpenMode::Create);
         if (handle != IHostStorage::kNoHandle)
         {
            card_->Write(handle, config.data(), static_cast<int>(config.size()));
            card_->Close(handle);
         }
      }
      if (!slots_exists)
      {
         const IHostStorage::Handle handle = card_->Open(Join(slots_path), IHostStorage::OpenMode::Create);
         if (handle != IHostStorage::kNoHandle)
         {
            card_->Resize(handle, static_cast<uint64_t>(kNbSlots) * kRomSize);
            card_->Close(handle);
         }
      }
      Resolve("/M4/romconfig.bin", true, config_path, config_exists);
      Resolve("/M4/romslots.bin", true, slots_path, slots_exists);
   }
   if (!config_exists)
      return;

   const IHostStorage::Handle handle = card_->Open(Join(config_path), card_->IsReadOnly() ? IHostStorage::OpenMode::Read
                                                                                         : IHostStorage::OpenMode::ReadWrite);
   if (handle == IHostStorage::kNoHandle)
      return;
   std::vector<unsigned char> config(kRomConfigHeader + kNbSlots * kRomConfigEntry, 0);
   const int read = card_->Read(handle, config.data(), static_cast<int>(config.size()));
   if (read < kRomConfigHeader)
   {
      card_->Close(handle);
      return;
   }
   auto header = [&config](int i) {
      return static_cast<int>(config[i * 4] | (config[i * 4 + 1] << 8) | (config[i * 4 + 2] << 16)
                              | (static_cast<unsigned int>(config[i * 4 + 3]) << 24));
   };
   config_.total_roms = std::max(0, std::min(kNbSlots, header(0)));
   config_.m4_rom_number = header(1) & 0xFF;
   config_.m4_rom_enabled = header(2) != 0;
   config_.range_start = header(3) & 0xFF;
   config_.lower_enabled = header(4) != 0;
   config_.lower_slot = std::max(0, std::min(kNbSlots - 1, header(5)));
   config_from_card_ = true;

   const IHostStorage::Handle slots = slots_exists ? card_->Open(Join(slots_path), IHostStorage::OpenMode::Read)
                                                   : IHostStorage::kNoHandle;
   for (int slot = 0; slot < config_.total_roms; slot++)
   {
      const size_t at = kRomConfigHeader + static_cast<size_t>(slot) * kRomConfigEntry;
      if (at >= static_cast<size_t>(read))
         break;
      const unsigned char flag = config[at];
      // 2 : a new ROM to flash, 3 : a ROM to remove ; the card writes back what it did
      if ((flag == 1 || flag == 2) && slots != IHostStorage::kNoHandle
          && card_->Seek(slots, static_cast<uint64_t>(slot) * kRomSize))
      {
         slots_[slot].assign(kRomSize, 0);
         if (card_->Read(slots, slots_[slot].data(), kRomSize) <= 0) slots_[slot].clear();
      }
      if ((flag == 2 || flag == 3) && !card_->IsReadOnly() && card_->Seek(handle, at))
      {
         const unsigned char done = flag == 2 ? 1 : 0;
         card_->Write(handle, &done, 1);
      }
   }
   if (slots != IHostStorage::kNoHandle) card_->Close(slots);
   card_->Close(handle);
}

void M4Board::PowerOn()
{
   // The microcontroller starts : its ROM page from the flash (or the card), no file open, at the root ; the WiFi
   // module on, no socket, its configuration read from the card
   CloseAll();
   CloseNetwork();
   wifi_power_ = true;
   http_buffer_.clear();
   cwd_.clear();
   dsk_ = DskImage();
   dsk_name_.clear();
   listing_set_ = false;
   dskx_args_.clear();
   command_.clear();
   Remap([&] {
      rom_enabled_ = true;
      latch_ = 0;
      lower_map_ = 1;
      roms_off_ = false;
      roms_off_except_ = -1;
      LoadRomBoard();
      LoadNmiImage();
   });
   LoadImage();
   LoadNetworkConfig();
}

void M4Board::Reset()
{
   // The microcontroller is not reset with the CPC : the page, its configuration area and the files are kept. A
   // command cut by the reset is dropped. The NMI ROM is unmapped : the CPC starts from its own lower ROM.
   command_.clear();
   Remap([&] {
      hack_pending_ = false;
      nmi_mapped_ = false;
      nmi_ram_dis_ = false;
      nmi_off_armed_ = false;
   });
}

void M4Board::SetLatch(unsigned char latch)
{
   Remap([&] { latch_ = latch; });
}

void M4Board::IoWrite(unsigned short address, unsigned char data)
{
   // Each decoder of the card sees the OUT on its own, as the chips of the CPC do (an OUT may reach several)
   if (!nmi_mapped_) Snoop(address, data);

   // RMR (Gate Array, data bits 7-6 = 10) after C_NMIOFF : the NMI ROM leaves #0000-#3FFF
   if ((address & 0xC000) == 0x4000 && (data & 0xC0) == 0x80 && nmi_mapped_ && nmi_off_armed_)
   {
      Remap([&] {
         nmi_mapped_ = false;
         nmi_ram_dis_ = false;
         nmi_off_armed_ = false;
      });
   }

   if ((address & 0x2000) == 0)
   {
      SetLatch(data);
      return;
   }
   switch (address & 0xFF00)
   {
   case kDataPort:
      // A command longer than the page cannot be right : its start is dropped
      if (command_.size() < kRomSize) command_.push_back(data);
      break;
   case kAckPort:
      Execute();
      command_.clear();
      break;
   default:
      break;
   }
}

void M4Board::Snoop(unsigned short address, unsigned char data)
{
   // Gate Array (A15 = 0, A14 = 1) : pen select, ink of the pen, RMR
   if ((address & 0xC000) == 0x4000)
   {
      switch (data & 0xC0)
      {
      case 0x00:
         // Bit 4 : the border (pen 16), else bits 0-3
         Sna(kSnaGaPen) = (data & 0x10) ? 0x10 : (data & 0x0F);
         break;
      case 0x40:
         Sna(kSnaPalette + std::min<unsigned int>(Sna(kSnaGaPen), 16)) = data & 0x1F;
         break;
      case 0x80:
         Sna(kSnaRmr) = data;
         break;
      default:
         break;
      }
   }
   // RAM configuration (the PAL of the 6128 : A15 = 0, data bits 7-6 = 11)
   if ((address & 0x8000) == 0 && (data & 0xC0) == 0xC0)
      Sna(kSnaRamConfig) = data & 0x3F;
   // CRTC (A14 = 0, A9 = 0) : A8 = 0 the register select, A8 = 1 its data
   if ((address & 0x4200) == 0)
   {
      if ((address & 0x0100) == 0)
         Sna(kSnaCrtcSelect) = data & 0x1F;
      else if (Sna(kSnaCrtcSelect) < 18)
         Sna(kSnaCrtc + Sna(kSnaCrtcSelect)) = data;
   }
   // ROM select (A13 = 0)
   if ((address & 0x2000) == 0)
      Sna(kSnaRomSelect) = data;
   // PPI (A11 = 0) : A9-A8 the port A, B, C or the control word
   if ((address & 0x0800) == 0)
   {
      const unsigned int port = (address >> 8) & 3;
      if (port < 3)
      {
         Sna(kSnaPpi + port) = data;
      }
      else if (data & 0x80)
      {
         Sna(kSnaPpi + 3) = data;
      }
      else
      {
         // Bit set / reset of the port C
         const unsigned char bit = static_cast<unsigned char>(1 << ((data >> 1) & 7));
         Sna(kSnaPpi + 2) = (data & 1) ? (Sna(kSnaPpi + 2) | bit) : (Sna(kSnaPpi + 2) & ~bit);
      }
      if (port == 0 || port >= 2) SnoopPsg();
   }
}

void M4Board::SnoopPsg()
{
   // The AY latches the port A while BDIR / BC1 (port C bits 7-6) are 11 (register address) or 10 (data)
   const unsigned char port_a = Sna(kSnaPpi);
   switch (Sna(kSnaPpi + 2) & 0xC0)
   {
   case 0xC0:
      Sna(kSnaPsgSelect) = port_a;
      break;
   case 0x80:
      if (Sna(kSnaPsgSelect) < 16) Sna(kSnaPsg + Sna(kSnaPsgSelect)) = port_a;
      break;
   default:
      break;
   }
}

void M4Board::NmiAcknowledge()
{
   if (!hack_pending_)
      return;
   // The NMI response : the NMI ROM on #0000-#3FFF, with RAMDIS on the reads until C_RAMDISOFF. The microcontroller
   // gives the menu the number of the M4 ROM (byte 0).
   nmi_image_[0] = static_cast<unsigned char>(config_.m4_rom_number);
   Remap([&] {
      hack_pending_ = false;
      nmi_mapped_ = true;
      nmi_ram_dis_ = true;
      nmi_off_armed_ = false;
   });
}

bool M4Board::GetMemoryWindow(int page, MemoryWindow& window) const
{
   if (page == 0 && nmi_mapped_)
   {
      // ROMDIS over the lower ROM ; RAMDIS gated by /RD : the reads only
      window.rom_dis = true;
      window.ram_dis = nmi_ram_dis_;
      window.ram_dis_on_writes = false;
      window.read = const_cast<unsigned char*>(nmi_image_.data());
      return true;
   }
   // ROMDIS on the pages of the upper and the lower ROM : the memory map applies it only while that ROM is enabled
   const unsigned char* rom = page == 3 ? UpperRom() : page == 0 ? LowerRom() : nullptr;
   if (rom == nullptr)
      return false;
   window.rom_dis = true;
   window.read = const_cast<unsigned char*>(rom);
   return true;
}

std::vector<unsigned char> M4Board::Send(unsigned short command, const std::vector<unsigned char>& parameters)
{
   IoWrite(kDataPort, static_cast<unsigned char>(parameters.size() + 2));
   IoWrite(kDataPort, command & 0xFF);
   IoWrite(kDataPort, command >> 8);
   for (unsigned char b : parameters) IoWrite(kDataPort, b);
   IoWrite(kAckPort, 0);
   const unsigned int at = ResponseAddress() - 0xC000u;
   if (at + 3 > kRomSize)
      return {};
   const size_t length = std::min<size_t>(response_length_, kRomSize - (at + 3));
   return std::vector<unsigned char>(image_.begin() + at + 3, image_.begin() + at + 3 + length);
}

///////////////////////////////////////////////////
// The microcontroller

void M4Board::Respond(unsigned short command, const std::vector<unsigned char>& data)
{
   // Response buffer : the address at #FF02 of the ROM ("read the value from here", m4info.txt)
   const unsigned int at = ResponseAddress() - 0xC000u;
   if (at + 3 > kRomSize)
      return;
   // The size byte : 2 + the data, its low 8 bits (the ROM uses it for the short responses only)
   image_[at] = static_cast<unsigned char>((data.size() + 2) & 0xFF);
   response_length_ = data.size();
   image_[at + 1] = command & 0xFF;
   image_[at + 2] = command >> 8;
   const size_t room = kRomSize - (at + 3);
   std::copy(data.begin(), data.begin() + std::min(room, data.size()), image_.begin() + at + 3);
}

void M4Board::CloseAll()
{
   for (OpenFile& file : files_) FileClose(file);
}

M4Board::OpenFile* M4Board::File(int fd)
{
   if (fd < 1 || fd >= kNbFds || !files_[fd].IsOpen() || (!files_[fd].in_image && card_ == nullptr))
      return nullptr;
   return &files_[fd];
}

int M4Board::FileRead(OpenFile& file, unsigned char* data, int size)
{
   if (!file.in_image)
      return card_->Read(file.handle, data, size);
   const uint64_t left = file.position < file.data.size() ? file.data.size() - file.position : 0;
   const int read = static_cast<int>(std::min<uint64_t>(left, static_cast<uint64_t>(size)));
   if (read > 0) std::memcpy(data, file.data.data() + file.position, read);
   file.position += read;
   return read;
}

uint64_t M4Board::FileTell(OpenFile& file)
{
   return file.in_image ? file.position : card_->Tell(file.handle);
}

uint64_t M4Board::FileSize(OpenFile& file)
{
   return file.in_image ? file.data.size() : card_->Size(file.handle);
}

bool M4Board::FileSeek(OpenFile& file, uint64_t position)
{
   if (!file.in_image)
      return card_->Seek(file.handle, position);
   file.position = position;
   return true;
}

void M4Board::FileClose(OpenFile& file)
{
   if (!file.in_image && file.handle != IHostStorage::kNoHandle && card_ != nullptr) card_->Close(file.handle);
   file = OpenFile();
}

void M4Board::Execute()
{
   // The size byte is not used : some ROMs leave it at 0 (the UniDOS M4 node, the C_ROMWRITE of the M4 ROM)
   if (command_.size() < 3)
      return;
   const unsigned short command = command_[1] | (command_[2] << 8);
   std::vector<unsigned char> in(command_.begin() + 3, command_.end());
   std::vector<unsigned char> out;
   const unsigned char fd = in.empty() ? 0 : in[0];
   // |DSKX sends the same command until the end : any other one stops it
   if (command != C_DSKEXT) dskx_args_.clear();

   switch (command)
   {
   case C_OPEN:
      Open(in, out);
      break;
   case C_READ:
   case C_READ2:
      Read(in, out, command == C_READ2);
      break;
   case C_WRITE:
   case C_WRITE2:
   {
      // C_WRITE : fd, the data. C_WRITE2 : fd, the size (2 bytes), the data (more than the 255 bytes of a size byte)
      OpenFile* file = File(fd);
      const size_t from = command == C_WRITE2 ? 3 : 1;
      size_t size = in.size() > from ? in.size() - from : 0;
      if (command == C_WRITE2 && in.size() >= 3) size = std::min<size_t>(size, in[1] | (in[2] << 8));
      unsigned char result = FR_OK;
      if (file == nullptr) result = FR_INVALID_OBJECT;
      else if (file->in_image) result = FR_WRITE_PROTECTED;
      else if (!file->writable) result = FR_DENIED;
      else if (size != 0 && card_->Write(file->handle, in.data() + from, static_cast<int>(size)) != static_cast<int>(size))
         result = FR_DISK_ERR;
      out.push_back(result);
      break;
   }
   case C_CLOSE:
   {
      // 255 for a descriptor not open : the ROM counts them at start up (init_count, fclose)
      OpenFile* file = File(fd);
      if (file == nullptr)
      {
         out.push_back(0xFF);
         break;
      }
      FileClose(*file);
      out.push_back(FR_OK);
      break;
   }
   case C_SEEK:
   {
      OpenFile* file = File(fd);
      if (file == nullptr || in.size() < 5)
      {
         out.push_back(FR_INVALID_OBJECT);
         break;
      }
      uint64_t position = in[1] | (in[2] << 8) | (in[3] << 16) | (static_cast<uint64_t>(in[4]) << 24);
      // f_lseek : past the end, a file open for reading stops at its end, one open for writing grows
      const uint64_t size = FileSize(*file);
      if (position > size)
      {
         if (!file->writable) position = size;
         else card_->Resize(file->handle, position);
      }
      out.push_back(FileSeek(*file, position) ? FR_OK : FR_DISK_ERR);
      break;
   }
   case C_EOF:
   {
      OpenFile* file = File(fd);
      out.push_back(file == nullptr || FileTell(*file) >= FileSize(*file) ? 1 : 0);
      break;
   }
   case C_FTELL:
   case C_FSIZE:
   {
      OpenFile* file = File(fd);
      Append32(out, file == nullptr ? 0 : command == C_FTELL ? FileTell(*file) : FileSize(*file));
      break;
   }
   case C_DIRSETARGS:
      DirSetArgs(String(in, 0));
      out.push_back(FR_OK);
      break;
   case C_READDIR:
      ReadDir(in, out);
      break;
   case C_CD:
   {
      // A directory, or a DSK image entered as one ; ".." leaves the image, "/" goes to the root
      const std::string name = String(in, 0);
      std::vector<std::string> parts;
      bool exists = false;
      IHostStorage::Entry entry;
      unsigned char result = 0xFF;
      if (name.empty())
      {
         result = FR_OK;
      }
      else if (card_ != nullptr && !DskLocal(name) && Resolve(name, false, parts, exists) && exists)
      {
         if (parts.empty() || (card_->Stat(Join(parts), entry) && entry.directory))
         {
            cwd_ = parts;
            dsk_ = DskImage();
            dsk_name_.clear();
            result = FR_OK;
         }
         else if (EnterDsk(parts))
         {
            result = FR_OK;
         }
      }
      if (result == FR_OK) listing_set_ = false;
      out.push_back(result);
      break;
   }
   case C_GETPATH:
      Append(out, CurrentPath());
      break;
   case C_FREE:
   {
      char text[64];
      const uint64_t free_k = InDsk() ? dsk_.FreeKb() : card_ != nullptr ? card_->FreeSpace() / 1024 : 0;
      std::snprintf(text, sizeof text, "\r\n%lluK free\r\n\r\n", static_cast<unsigned long long>(free_k));
      Append(out, text);
      break;
   }
   case C_ERASEFILE:
   case C_MAKEDIR:
   {
      std::string message;
      const unsigned char result = command == C_ERASEFILE ? Erase(String(in, 0), message) : MakeDir(String(in, 0), message);
      out.push_back(result);
      Append(out, message);
      break;
   }
   case C_RENAME:
   case C_COPYFILE:
   case C_COPYFILE2:
   {
      // "new\0old" for C_RENAME, "source\0destination\0" for C_COPYFILE, "destination\0source\0" for C_COPYFILE2
      // (the hack menu)
      const std::string first = String(in, 0);
      const std::string second = String(in, first.size() + 1);
      std::string message;
      const unsigned char result = command == C_RENAME     ? Rename(first, second, message)
                                   : command == C_COPYFILE ? CopyFile(first, second, message)
                                                           : CopyFile(second, first, message);
      out.push_back(result);
      Append(out, message);
      break;
   }
   case C_FSTAT:
      Stat(String(in, 0), out);
      break;
   case C_READSECTOR:
   {
      // data[0] : track, data[1] : sector ID, data[2] : drive (not used) ; the result, then the 512 bytes
      unsigned char sector[DskImage::kSectorSize] = {};
      unsigned char result = FR_OK;
      if (!InDsk() || in.size() < 2) result = FR_INVALID_OBJECT;
      else if (!dsk_.ReadSector(in[0], in[1], sector)) result = FR_DISK_ERR;
      out.push_back(result);
      out.insert(out.end(), sector, sector + sizeof sector);
      break;
   }
   case C_WRITESECTOR:
   {
      // data[0] : track, data[1] : sector ID, data[2] : drive, data[3..514] : the sector
      unsigned char sector[DskImage::kSectorSize] = {};
      if (in.size() > 3) std::memcpy(sector, in.data() + 3, std::min<size_t>(in.size() - 3, sizeof sector));
      out.push_back(in.size() < 3 ? FR_INVALID_OBJECT : WriteDskSector(in[0], in[1], sector));
      break;
   }
   case C_DSKEXT:
   {
      // "destination\0image\0" (the last argument of |DSKX first)
      const std::string destination = String(in, 0);
      ExtractDsk(destination, String(in, destination.size() + 1), out);
      break;
   }
   case C_TIME:
   {
      const std::time_t now = std::time(nullptr);
      std::tm local {};
#ifdef _WIN32
      localtime_s(&local, &now);
#else
      localtime_r(&now, &local);
#endif
      char text[32];
      std::strftime(text, sizeof text, "%H:%M:%S %Y-%m-%d", &local);
      Append(out, text);
      break;
   }
   case C_VERSION:
      Append(out, "M4 Board emulated by Sugarbox (commands of firmware v2.0.8), no WiFi\r\n");
      break;
   case C_NETSTAT:
   case C_SETNETWORK:
   case C_GETNETWORK:
   case C_NETRSSI:
   case C_WIFIPOW:
   case C_NETSOCKET:
   case C_NETCONNECT:
   case C_NETCLOSE:
   case C_NETSEND:
   case C_NETRECV:
   case C_NETHOSTIP:
   case C_NETBIND:
   case C_NETLISTEN:
   case C_NETACCEPT:
      ExecuteNetwork(command, in, out);
      break;
   case C_HTTPGET:
   case C_HTTPGETMEM:
      // Answered when the host has the file (FinishHttp)
      StartHttp(command, in);
      return;
   case C_COPYBUF:
   {
      // data[0-1] : offset in the buffer of C_HTTPGETMEM, data[2-3] : size
      const size_t from = in.size() >= 2 ? (in[0] | (in[1] << 8)) : 0;
      const size_t size = in.size() >= 4 ? (in[2] | (in[3] << 8)) : 0;
      for (size_t i = 0; i < size && from + i < http_buffer_.size() && i < kMaxRead; i++) out.push_back(http_buffer_[from + i]);
      break;
   }
   case C_UPGRADE:
      Append(out, "Upgrade not available in the emulator\r\n");
      break;
   case C_CONFIG:
   {
      // data[0] : offset in the configuration area (the address at #FF04), then the bytes
      const unsigned int area = RomWord(0x3F04) - 0xC000u;
      for (size_t i = 1; i < in.size(); i++)
      {
         const unsigned int at = area + in[0] + static_cast<unsigned int>(i - 1);
         if (at < kRomSize) image_[at] = in[i];
      }
      out.push_back(FR_OK);
      break;
   }
   case C_ROMWRITE:
   {
      // data[0-1] : address (A0-A13 : the offset in the page, the ROM writes #C000-#FFFF, the hack menu #0000-#3FFF),
      // data[2-3] : size, data[4] : ROM (0 : the M4 ROM, 255 : the NMI ROM)
      if (in.size() >= 5 && (in[4] == 0 || in[4] == 0xFF))
      {
         std::vector<unsigned char>& rom = in[4] == 0 ? image_ : nmi_image_;
         const unsigned int to = (in[0] | (in[1] << 8)) & (kRomSize - 1);
         const unsigned int size = std::min<unsigned int>(in[2] | (in[3] << 8), static_cast<unsigned int>(in.size() - 5));
         for (unsigned int i = 0; i < size && to + i < kRomSize; i++) rom[to + i] = in[5 + i];
      }
      out.push_back(FR_OK);
      break;
   }
   case C_NMIOFF:
      // The next RMR write unmaps the NMI ROM
      nmi_off_armed_ = true;
      out.push_back(FR_OK);
      break;
   case C_RAMDISOFF:
      Remap([&] { nmi_ram_dis_ = false; });
      out.push_back(FR_OK);
      break;
   case C_ROMCP:
   {
      // data[0-1] : destination, data[2] : source bank, data[3-4] : source, data[5] : destination bank, data[6-7] : size
      if (in.size() >= 8 && in[2] == 0 && in[5] == 0)
      {
         const unsigned int to = (in[0] | (in[1] << 8)) & (kRomSize - 1), from = (in[3] | (in[4] << 8)) & (kRomSize - 1),
                            size = in[6] | (in[7] << 8);
         if (to + size <= kRomSize && from + size <= kRomSize)
            std::memmove(image_.data() + to, image_.data() + from, size);
      }
      out.push_back(FR_OK);
      break;
   }
   case C_ROMSUPDATE:
      // |ROMUPD : the slots flashed again from /M4/romconfig.bin and /M4/romslots.bin
      Remap([&] { LoadRomBoard(); });
      break;
   case C_ROMLOW:
      Remap([&] { lower_map_ = in.empty() ? 0 : in[0]; });
      out.push_back(FR_OK);
      break;
   case C_ROMSOFF:
      // data[0] : the ROM number that stays (255 : none), data[1] : 1 to reset the CPC. Until the power is cut.
      Remap([&] {
         roms_off_ = true;
         roms_off_except_ = (in.empty() || in[0] == 0xFF) ? -1 : in[0];
      });
      out.push_back(FR_OK);
      Respond(command, out);
      if ((in.size() < 2 || in[1] != 0) && port_ != nullptr) port_->PulseReset();
      return;
   case C_M4OFF:
      // The ROM is off until the next power cycle, and the card resets the CPC
      Remap([&] { rom_enabled_ = false; });
      out.push_back(FR_OK);
      Respond(command, out);
      if (port_ != nullptr) port_->PulseReset();
      return;
   default:
      // Not modelled (network, DSK images, ROM slots...) : an error
      out.push_back(0xFF);
      break;
   }
   Respond(command, out);
}

///////////////////////////////////////////////////
// Paths

std::string M4Board::Join(const std::vector<std::string>& parts)
{
   std::string path;
   for (const std::string& part : parts) path += "/" + part;
   return path.empty() ? std::string("/") : path;
}

std::string M4Board::CurrentPath() const
{
   if (!InDsk())
      return Join(cwd_);
   return DskPath();
}

std::string M4Board::DskPath() const
{
   std::vector<std::string> path = cwd_;
   path.push_back(dsk_name_);
   return Join(path);
}

bool M4Board::ListDirectory(const std::vector<std::string>& dir, std::vector<DirItem>& items) const
{
   items.clear();
   std::vector<IHostStorage::Entry> entries;
   if (card_ == nullptr || !card_->List(Join(dir), entries))
      return false;
   // The 8.3 aliases, given in the order of the directory
   std::vector<std::string> taken;
   for (const IHostStorage::Entry& entry : entries)
   {
      DirItem item;
      item.host_name = entry.name;
      item.short_name = Ch376::ShortName(entry.name, taken);
      item.info = entry;
      taken.push_back(item.short_name);
      items.push_back(item);
   }
   return true;
}

bool M4Board::Resolve(const std::string& name, bool may_be_new, std::vector<std::string>& parts, bool& exists) const
{
   exists = false;
   if (card_ == nullptr)
      return false;
   const bool from_root = !name.empty() && (name[0] == '/' || name[0] == '\\');
   parts = from_root ? std::vector<std::string>() : cwd_;
   // In a DSK image, a relative path leaves it first ("../GAMES") : the image has no directory
   bool leave_dsk = InDsk() && !from_root;
   const std::vector<std::string> names = SplitPath(name);
   for (size_t i = 0; i < names.size(); i++)
   {
      const bool last = (i + 1 == names.size());
      if (leave_dsk)
      {
         if (names[i] != "..")
            return false;
         leave_dsk = false;
         continue;
      }
      if (names[i] == ".")
         continue;
      if (names[i] == "..")
      {
         if (!parts.empty()) parts.pop_back();
         continue;
      }
      std::vector<DirItem> items;
      if (!ListDirectory(parts, items))
         return false;
      // The long name, else the 8.3 alias, whatever the case
      const std::string wanted = Upper(names[i]);
      auto found = std::find_if(items.begin(), items.end(), [&](const DirItem& item) {
         return Upper(item.host_name) == wanted || DottedShortName(item.short_name) == wanted;
      });
      if (found == items.end())
      {
         // A missing directory on the way : false ; a missing last name : true, not existing
         if (!last) return false;
         if (may_be_new) parts.push_back(names[i]);
         return true;
      }
      if (!last && !found->info.directory)
         return false;
      parts.push_back(found->host_name);
   }
   exists = true;
   return true;
}

bool M4Board::SplitPattern(const std::string& name, std::vector<std::string>& dir, std::string& pattern) const
{
   bool exists = false;
   IHostStorage::Entry entry;
   if (name.empty())
   {
      dir = cwd_;
      pattern = "*";
      return true;
   }
   if (!HasWildcards(name) && Resolve(name, false, dir, exists) && exists
       && (dir.empty() || (card_->Stat(Join(dir), entry) && entry.directory)))
   {
      pattern = "*";
      return true;
   }
   const size_t slash = name.find_last_of("/\\");
   pattern = slash == std::string::npos ? name : name.substr(slash + 1);
   const std::string folder = slash == std::string::npos ? std::string() : name.substr(0, slash + 1);
   if (folder.empty())
   {
      dir = cwd_;
      return true;
   }
   return Resolve(folder, false, dir, exists) && exists;
}

bool M4Board::Matches(const DirItem& item, const std::string& pattern)
{
   return Glob(pattern.c_str(), item.host_name.c_str()) || Glob(pattern.c_str(), DottedShortName(item.short_name).c_str());
}

///////////////////////////////////////////////////
// Commands

void M4Board::Open(const std::vector<unsigned char>& in, std::vector<unsigned char>& out)
{
   const unsigned char mode = in.empty() ? 0 : in[0];
   const std::string name = String(in, 1);
   auto fail = [&out](unsigned char result) {
      out.push_back(0xFF);
      out.push_back(result);
   };
   if (card_ == nullptr)
      return fail(FR_NOT_READY);

   // The descriptor : 1 (read) or 2 (write) as AMSDOS, else the first free one of the "real mode"
   int fd = -1;
   if (mode & FA_REALMODE)
   {
      for (int i = kFirstRealFd; i < kNbFds && fd < 0; i++)
         if (files_[i].handle == IHostStorage::kNoHandle) fd = i;
      if (fd < 0) return fail(FR_TOO_MANY_OPEN_FILES);
   }
   else
   {
      fd = (mode & FA_WRITE) ? kWriteFd : kReadFd;
      if (files_[fd].handle != IHostStorage::kNoHandle) return fail(kAlreadyOpen);
   }

   const bool writes = (mode & (FA_WRITE | FA_CREATE_NEW | FA_CREATE_ALWAYS)) != 0;
   const bool creates = (mode & (FA_CREATE_NEW | FA_CREATE_ALWAYS | FA_OPEN_ALWAYS)) != 0;
   std::vector<std::string> parts;
   bool exists = false;
   if (SplitPath(name).empty())
      return fail(FR_INVALID_NAME);
   if (DskLocal(name))
   {
      // A file of the DSK image : read only
      DskImage::File entry;
      if (writes || creates)
         return fail(FR_WRITE_PROTECTED);
      if (!FindDskFile(name, !(mode & FA_REALMODE), entry))
         return fail(FR_NO_FILE);
      OpenFile& file = files_[fd];
      file = OpenFile();
      file.in_image = true;
      file.path = DskPath();
      file.image_name = entry.short_name;
      dsk_.ReadFile(entry.short_name, 0, file.data);
      out.push_back(static_cast<unsigned char>(fd));
      out.push_back(FR_OK);
      return;
   }
   if (!Resolve(name, creates, parts, exists))
      return fail(FR_NO_PATH);
   // AMSDOS reading a name without a type also tries .BAS then .BIN
   if (!exists && !(mode & FA_REALMODE) && !writes && SplitPath(name).back().find('.') == std::string::npos)
   {
      for (const char* type : { ".BAS", ".BIN" })
         if (!exists) Resolve(name + type, false, parts, exists);
   }
   IHostStorage::Entry entry;
   if (exists && card_->Stat(Join(parts), entry) && entry.directory)
      return fail(FR_NO_FILE);
   if (!exists && !creates)
      return fail(FR_NO_FILE);
   if (exists && (mode & FA_CREATE_NEW))
      return fail(FR_EXIST);
   if (writes || !exists)
   {
      if (card_->IsReadOnly()) return fail(FR_WRITE_PROTECTED);
      if (exists && entry.read_only) return fail(FR_DENIED);
   }

   IHostStorage::OpenMode open_mode = IHostStorage::OpenMode::Read;
   if (!exists || (mode & FA_CREATE_ALWAYS)) open_mode = IHostStorage::OpenMode::Create;
   else if (writes) open_mode = IHostStorage::OpenMode::ReadWrite;
   const IHostStorage::Handle handle = card_->Open(Join(parts), open_mode);
   if (handle == IHostStorage::kNoHandle)
      return fail(FR_DENIED);
   files_[fd] = OpenFile();
   files_[fd].handle = handle;
   files_[fd].writable = (open_mode != IHostStorage::OpenMode::Read);
   files_[fd].path = Join(parts);
   out.push_back(static_cast<unsigned char>(fd));
   out.push_back(FR_OK);
}

void M4Board::Read(const std::vector<unsigned char>& in, std::vector<unsigned char>& out, bool read2)
{
   // C_READ : result, data. C_READ2 : result (20 : the end of the file is reached), size, 2 bytes, data (the M4 ROM
   // reads the size at +4 and the data at +8 ; bytes 6-7 : 0, PROVISIONAL). The two read the same bytes : the M4
   // ROM reads the AMSDOS header itself with C_READ.
   OpenFile* file = in.empty() ? nullptr : File(in[0]);
   const unsigned int wanted = in.size() >= 3 ? std::min<unsigned int>(in[1] | (in[2] << 8), kMaxRead) : 0;
   std::vector<unsigned char> data(wanted);
   int read = 0;
   unsigned char result = FR_OK;
   if (file == nullptr)
      result = FR_INVALID_OBJECT;
   else if (wanted != 0 && (read = FileRead(*file, data.data(), static_cast<int>(wanted))) < 0)
      result = FR_DISK_ERR;
   if (read < 0) read = 0;
   if (read2 && result == FR_OK && static_cast<unsigned int>(read) < wanted)
      result = kEndOfFile;
   out.push_back(result);
   if (read2)
   {
      out.push_back(static_cast<unsigned char>(read & 0xFF));
      out.push_back(static_cast<unsigned char>(read >> 8));
      out.push_back(0);
      out.push_back(0);
   }
   out.insert(out.end(), data.begin(), data.begin() + read);
}

void M4Board::DirSetArgs(const std::string& args)
{
   listing_.clear();
   listing_index_ = 0;
   listing_set_ = true;
   listing_args_ = args;
   if (InDsk() && (args.empty() || DskLocal(args)))
   {
      // The files of the image, its system files hidden
      const std::string pattern = args.empty() ? std::string("*") : args;
      for (const DskImage::File& file : dsk_.Files(0))
      {
         if (file.system)
            continue;
         DirItem item;
         item.host_name = file.name;
         item.short_name = file.short_name;
         item.info.size = file.size;
         item.info.read_only = file.read_only;
         if (Matches(item, pattern)) listing_.push_back(item);
      }
      return;
   }
   std::vector<std::string> dir;
   std::string pattern;
   std::vector<DirItem> items;
   if (card_ == nullptr || !SplitPattern(args, dir, pattern) || !ListDirectory(dir, items))
      return;
   for (const DirItem& item : items)
      if (Matches(item, pattern)) listing_.push_back(item);
}

void M4Board::ReadDir(const std::vector<unsigned char>& in, std::vector<unsigned char>& out)
{
   if (!listing_set_)
      DirSetArgs(std::string());
   // The end : no data (response size 2)
   if (listing_index_ >= listing_.size())
      return;
   const DirItem& item = listing_[listing_index_++];
   const unsigned int kbytes = static_cast<unsigned int>(std::min<uint64_t>((item.info.size + 1023) / 1024, 9999));
   char size[8];
   if (!in.empty() && in[0] != 0)
   {
      // |LS : the long name cut at the given length ; then, for a file, its size (PROVISIONAL : "%uK")
      std::string name = item.info.directory ? ">" + item.host_name : item.host_name;
      if (name.size() > in[0]) name.resize(in[0]);
      Append(out, name);
      if (!item.info.directory)
      {
         std::snprintf(size, sizeof size, "%uK", kbytes);
         Append(out, size);
      }
      return;
   }
   if (item.info.directory)
   {
      // '>' and the name on 16 characters (the long name, its alias when it is longer)
      std::string name = item.host_name.size() <= 16 ? item.host_name : DottedShortName(item.short_name);
      name.resize(16, ' ');
      Append(out, ">" + name);
      return;
   }
   // "NAME    .EXT", bit 7 of the first character of the type : read only ; then " 123K", 0, the size in KB (the
   // entry of the AMSDOS catalogue buffer is made from it)
   std::string entry = item.short_name.substr(0, 8) + "." + item.short_name.substr(8, 3);
   if (item.info.read_only) entry[9] = static_cast<char>(entry[9] | 0x80);
   std::snprintf(size, sizeof size, "%4uK", kbytes);
   Append(out, entry + size);
   out.push_back(static_cast<unsigned char>(kbytes & 0xFF));
   out.push_back(static_cast<unsigned char>(kbytes >> 8));
}

unsigned char M4Board::Erase(const std::string& name, std::string& message)
{
   std::vector<std::string> dir;
   std::string pattern;
   std::vector<DirItem> items;
   unsigned char result = FR_NO_FILE;
   if (card_ == nullptr)
      result = FR_NOT_READY;
   else if (DskLocal(name))
      result = FR_WRITE_PROTECTED;
   else if (SplitPath(name).empty() || !SplitPattern(name, dir, pattern) || !ListDirectory(dir, items))
      result = FR_NO_PATH;
   else if (!HasWildcards(pattern) && pattern == "*")
      result = FR_DENIED;   // a directory given alone : its content is not erased
   else if (card_->IsReadOnly())
      result = FR_WRITE_PROTECTED;
   else
   {
      for (const DirItem& item : items)
      {
         if (!Matches(item, pattern) || (item.info.directory && HasWildcards(pattern)))
            continue;
         std::vector<std::string> path = dir;
         path.push_back(item.host_name);
         if (item.info.read_only) result = FR_DENIED;
         else result = card_->Remove(Join(path)) ? FR_OK : FR_DENIED;
         if (result != FR_OK) break;
      }
   }
   // A directory given alone ("|ERA,"games"") : removed when empty
   if (result == FR_DENIED && card_ != nullptr && !card_->IsReadOnly() && !HasWildcards(name))
   {
      bool exists = false;
      std::vector<std::string> path;
      IHostStorage::Entry entry;
      if (Resolve(name, false, path, exists) && exists && !path.empty() && card_->Stat(Join(path), entry)
          && entry.directory && card_->Remove(Join(path)))
         result = FR_OK;
   }
   if (result != FR_OK) message = ErrorText(result);
   return result;
}

unsigned char M4Board::Rename(const std::string& to, const std::string& from, std::string& message)
{
   std::vector<std::string> source, target;
   bool source_exists = false, target_exists = false;
   IHostStorage::Entry entry;
   unsigned char result = FR_OK;
   if (card_ == nullptr) result = FR_NOT_READY;
   else if (DskLocal(from) || DskLocal(to)) result = FR_WRITE_PROTECTED;
   else if (!Resolve(from, false, source, source_exists) || !source_exists || source.empty()) result = FR_NO_FILE;
   else if (SplitPath(to).empty() || !Resolve(to, true, target, target_exists)) result = FR_NO_PATH;
   else if (target_exists && Upper(Join(target)) != Upper(Join(source))) result = FR_EXIST;
   else if (card_->IsReadOnly()) result = FR_WRITE_PROTECTED;
   else if (card_->Stat(Join(source), entry) && entry.read_only) result = FR_DENIED;
   else if (!card_->Rename(Join(source), Join(target))) result = FR_DENIED;
   if (result != FR_OK) message = ErrorText(result);
   return result;
}

unsigned char M4Board::MakeDir(const std::string& name, std::string& message)
{
   std::vector<std::string> path;
   bool exists = false;
   unsigned char result = FR_OK;
   if (card_ == nullptr) result = FR_NOT_READY;
   else if (DskLocal(name)) result = FR_WRITE_PROTECTED;
   else if (SplitPath(name).empty() || !Resolve(name, true, path, exists)) result = FR_NO_PATH;
   else if (exists) result = FR_EXIST;
   else if (card_->IsReadOnly()) result = FR_WRITE_PROTECTED;
   else if (!card_->MakeDirectory(Join(path))) result = FR_DENIED;
   if (result != FR_OK) message = ErrorText(result);
   return result;
}

unsigned char M4Board::CopyFile(const std::string& from, const std::string& to, std::string& message)
{
   std::vector<std::string> source, target;
   bool source_exists = false, target_exists = false;
   IHostStorage::Entry entry;
   unsigned char result = FR_OK;
   DskImage::File image_file;
   if (card_ == nullptr) result = FR_NOT_READY;
   else if (DskLocal(to)) result = FR_WRITE_PROTECTED;
   else if (DskLocal(from))
   {
      // Out of the DSK image
      std::vector<unsigned char> content;
      if (!FindDskFile(from, false, image_file) || !dsk_.ReadFile(image_file.short_name, 0, content)) result = FR_NO_FILE;
      else if (SplitPath(to).empty() || !Resolve(to, true, target, target_exists)) result = FR_NO_PATH;
      else if (card_->IsReadOnly()) result = FR_WRITE_PROTECTED;
      else
      {
         const IHostStorage::Handle out = card_->Open(Join(target), IHostStorage::OpenMode::Create);
         if (out == IHostStorage::kNoHandle) result = FR_DENIED;
         else
         {
            if (!content.empty() && card_->Write(out, content.data(), static_cast<int>(content.size())) != static_cast<int>(content.size()))
               result = FR_DISK_ERR;
            card_->Close(out);
         }
      }
      if (result != FR_OK) message = ErrorText(result);
      return result;
   }
   else if (!Resolve(from, false, source, source_exists) || !source_exists || !card_->Stat(Join(source), entry) || entry.directory)
      result = FR_NO_FILE;
   else if (SplitPath(to).empty() || !Resolve(to, true, target, target_exists)) result = FR_NO_PATH;
   else if (card_->IsReadOnly()) result = FR_WRITE_PROTECTED;
   else if (Upper(Join(target)) == Upper(Join(source))) result = FR_EXIST;
   else
   {
      const IHostStorage::Handle in = card_->Open(Join(source), IHostStorage::OpenMode::Read);
      const IHostStorage::Handle out = in == IHostStorage::kNoHandle ? IHostStorage::kNoHandle
                                                                       : card_->Open(Join(target), IHostStorage::OpenMode::Create);
      if (out == IHostStorage::kNoHandle) result = FR_DENIED;
      unsigned char buffer[4096];
      int read = 0;
      while (result == FR_OK && (read = card_->Read(in, buffer, sizeof buffer)) > 0)
         if (card_->Write(out, buffer, read) != read) result = FR_DISK_ERR;
      if (in != IHostStorage::kNoHandle) card_->Close(in);
      if (out != IHostStorage::kNoHandle) card_->Close(out);
   }
   if (result != FR_OK) message = ErrorText(result);
   return result;
}

void M4Board::Stat(const std::string& name, std::vector<unsigned char>& out)
{
   // error, size (4), date (2), time (2), attributes, short name (13), long name (258)
   std::vector<std::string> path;
   bool exists = false;
   DskImage::File image_file;
   if (DskLocal(name))
   {
      // A file of the DSK image : no date
      if (!FindDskFile(name, false, image_file))
      {
         out.push_back(FR_NO_FILE);
         return;
      }
      out.push_back(FR_OK);
      Append32(out, image_file.size);
      for (int i = 0; i < 4; i++) out.push_back(0);
      out.push_back(static_cast<unsigned char>((image_file.read_only ? 0x01 : 0) | (image_file.system ? 0x04 : 0) | 0x20));
      std::string short_name = image_file.name;
      short_name.resize(13, 0);
      Append(out, short_name, false);
      std::string long_name = image_file.name;
      long_name.resize(258, 0);
      Append(out, long_name, false);
      return;
   }
   if (card_ == nullptr || !Resolve(name, false, path, exists) || !exists || path.empty())
   {
      out.push_back(FR_NO_FILE);
      return;
   }
   std::vector<std::string> dir(path.begin(), path.end() - 1);
   std::vector<DirItem> items;
   ListDirectory(dir, items);
   auto item = std::find_if(items.begin(), items.end(), [&](const DirItem& i) { return i.host_name == path.back(); });
   if (item == items.end())
   {
      out.push_back(FR_NO_FILE);
      return;
   }
   out.push_back(FR_OK);
   Append32(out, item->info.size);
   // FAT date and time, local time of the host
   const std::time_t modified = static_cast<std::time_t>(item->info.modified);
   std::tm local {};
#ifdef _WIN32
   localtime_s(&local, &modified);
#else
   localtime_r(&modified, &local);
#endif
   const int year = std::max(0, std::min(127, local.tm_year - 80));
   const unsigned int date = (year << 9) | ((local.tm_mon + 1) << 5) | local.tm_mday;
   const unsigned int time = (local.tm_hour << 11) | (local.tm_min << 5) | (local.tm_sec / 2);
   out.push_back(date & 0xFF);
   out.push_back(date >> 8);
   out.push_back(time & 0xFF);
   out.push_back(time >> 8);
   out.push_back(static_cast<unsigned char>((item->info.read_only ? 0x01 : 0) | (item->info.directory ? 0x10 : 0x20)));
   std::string short_name = DottedShortName(item->short_name);
   short_name.resize(13, 0);
   Append(out, short_name, false);
   std::string long_name = item->host_name.substr(0, 257);
   long_name.resize(258, 0);
   Append(out, long_name, false);
}

///////////////////////////////////////////////////
// DSK images

bool M4Board::DskLocal(const std::string& name) const
{
   return InDsk() && !name.empty() && name.find_first_of("/\\") == std::string::npos && name != "." && name != "..";
}

bool M4Board::FindDskFile(const std::string& name, bool try_types, DskImage::File& file) const
{
   // The name, then (AMSDOS reading a name without a type) the types .BAS and .BIN
   std::string wanted = Upper(name);
   while (!wanted.empty() && (wanted.back() == ' ' || wanted.back() == '.')) wanted.pop_back();
   const std::vector<DskImage::File> files = dsk_.Files(0);
   std::vector<std::string> candidates = { wanted };
   if (try_types && wanted.find('.') == std::string::npos)
   {
      candidates.push_back(wanted + ".BAS");
      candidates.push_back(wanted + ".BIN");
   }
   for (const std::string& candidate : candidates)
   {
      for (const DskImage::File& entry : files)
      {
         if (Upper(entry.name) == candidate)
         {
            file = entry;
            return true;
         }
      }
   }
   return false;
}

bool M4Board::EnterDsk(const std::vector<std::string>& path)
{
   if (path.empty() || !EndsWithDsk(path.back()))
      return false;
   std::vector<unsigned char> content;
   DskImage image;
   if (!ReadCardFile(card_.get(), Join(path), content) || !image.Load(content))
      return false;
   cwd_.assign(path.begin(), path.end() - 1);
   dsk_name_ = path.back();
   dsk_ = std::move(image);
   return true;
}

unsigned char M4Board::WriteDskSector(int track, int sector, const unsigned char* data)
{
   if (!InDsk() || card_ == nullptr)
      return FR_INVALID_OBJECT;
   IHostStorage::Entry entry;
   if (card_->IsReadOnly() || (card_->Stat(DskPath(), entry) && entry.read_only))
      return FR_WRITE_PROTECTED;
   size_t from = 0, size = 0;
   if (!dsk_.WriteSector(track, sector, data, from, size))
      return FR_DISK_ERR;
   // Into the image file too
   const IHostStorage::Handle handle = card_->Open(DskPath(), IHostStorage::OpenMode::ReadWrite);
   if (handle == IHostStorage::kNoHandle)
      return FR_DENIED;
   unsigned char result = FR_OK;
   if (!card_->Seek(handle, from) || card_->Write(handle, dsk_.Data().data() + from, static_cast<int>(size)) != static_cast<int>(size))
      result = FR_DISK_ERR;
   card_->Close(handle);
   return result;
}

void M4Board::ExtractDsk(const std::string& destination, const std::string& image_name, std::vector<unsigned char>& out)
{
   // One file per command : result 0 and its name while there is one, 255 at the end or on an error
   auto stop = [&](unsigned char result) {
      out.push_back(result == FR_OK ? 0xFF : result);
      Append(out, result == FR_OK ? std::string() : ErrorText(result));
      dskx_args_.clear();
   };
   const std::string args = destination + '\n' + image_name;
   if (dskx_args_ != args)
   {
      dskx_args_ = args;
      dskx_index_ = 0;
   }
   std::vector<std::string> image_path, target;
   bool exists = false;
   std::vector<unsigned char> content;
   DskImage image;
   IHostStorage::Entry entry;
   if (card_ == nullptr)
      return stop(FR_NOT_READY);
   if (DskLocal(image_name) || !Resolve(image_name, false, image_path, exists) || !exists
       || !ReadCardFile(card_.get(), Join(image_path), content) || !image.Load(content) || image.GetFormat() == DskImage::Format::None)
      return stop(FR_NO_FILE);
   if (DskLocal(destination) || !Resolve(destination, true, target, exists))
      return stop(FR_NO_PATH);
   if (card_->IsReadOnly())
      return stop(FR_WRITE_PROTECTED);
   if (!exists && !card_->MakeDirectory(Join(target)))
      return stop(FR_DENIED);
   if (exists && !target.empty() && (!card_->Stat(Join(target), entry) || !entry.directory))
      return stop(FR_NO_PATH);

   const std::vector<DskImage::File> files = image.Files(0);
   if (dskx_index_ >= files.size())
      return stop(FR_OK);
   const DskImage::File& file = files[dskx_index_++];
   std::vector<unsigned char> data;
   image.ReadFile(file.short_name, 0, data);
   target.push_back(file.name);
   const IHostStorage::Handle handle = card_->Open(Join(target), IHostStorage::OpenMode::Create);
   if (handle == IHostStorage::kNoHandle)
      return stop(FR_DENIED);
   const bool written = data.empty() || card_->Write(handle, data.data(), static_cast<int>(data.size())) == static_cast<int>(data.size());
   card_->Close(handle);
   if (!written)
      return stop(FR_DISK_ERR);
   out.push_back(FR_OK);
   Append(out, file.name + "\r\n");
}

///////////////////////////////////////////////////
// Saved states

void M4Board::SaveState(std::vector<unsigned char>& out) const
{
   StateWriter state(out);
   state.U8(kStateVersion);
   state.Bytes(image_);
   state.U8(has_rom_);
   state.U8(rom_enabled_);
   state.U8(latch_);
   state.Bytes(command_);
   state.U32(response_length_);
   state.U32(cwd_.size());
   for (const std::string& part : cwd_) state.Text(part);
   state.Text(InDsk() ? dsk_name_ : std::string());
   state.U8(listing_set_);
   state.Text(listing_args_);
   state.U32(listing_index_);
   state.Text(dskx_args_);
   state.U32(dskx_index_);
   for (int fd = 1; fd < kNbFds; fd++)
   {
      const OpenFile& file = files_[fd];
      state.U8(file.IsOpen());
      if (!file.IsOpen())
         continue;
      state.U8(file.in_image);
      state.U8(file.writable);
      state.Text(file.path);
      state.Text(file.image_name);
      state.U64(file.in_image ? file.position : (card_ != nullptr ? card_->Tell(file.handle) : 0));
   }
   state.U32(config_.total_roms);
   state.U32(config_.m4_rom_number);
   state.U8(config_.m4_rom_enabled);
   state.U32(config_.range_start);
   state.U8(config_.lower_enabled);
   state.U32(config_.lower_slot);
   state.U8(config_from_card_);
   state.U8(lower_map_);
   state.U8(roms_off_);
   state.U32(static_cast<uint32_t>(roms_off_except_));
   // The flash of the slots : what the card read, the files may have changed since
   for (int slot = 0; slot < kNbSlots; slot++) state.Bytes(slots_[slot]);
   // Hack menu : the NMI ROM with its snooped registers, the mapping
   state.Bytes(nmi_image_);
   state.U8(has_nmi_rom_);
   state.U8(hack_pending_);
   state.U8(nmi_mapped_);
   state.U8(nmi_ram_dis_);
   state.U8(nmi_off_armed_);
   state.U8(wifi_power_);
   state.U32(net_config_.size());
   for (const auto& item : net_config_)
   {
      state.Text(item.first);
      state.Text(item.second);
   }
   state.Bytes(http_buffer_);
}

bool M4Board::LoadState(const unsigned char* data, size_t size)
{
   StateReader state(data, size);
   const unsigned int version = state.U8();
   if (version < 1 || version > kStateVersion)
      return false;
   std::vector<unsigned char> image = state.Bytes();
   const bool has_rom = state.U8() != 0;
   const bool rom_enabled = state.U8() != 0;
   const unsigned char latch = static_cast<unsigned char>(state.U8());
   std::vector<unsigned char> command = state.Bytes();
   const size_t response_length = static_cast<size_t>(state.U32());
   std::vector<std::string> cwd(static_cast<size_t>(std::min<uint64_t>(state.U32(), 256)));
   for (std::string& part : cwd) part = state.Text();
   const std::string dsk_name = state.Text();
   const bool listing_set = state.U8() != 0;
   const std::string listing_args = state.Text();
   const size_t listing_index = static_cast<size_t>(state.U32());
   const std::string dskx_args = state.Text();
   const size_t dskx_index = static_cast<size_t>(state.U32());
   struct SavedFile
   {
      bool open = false, in_image = false, writable = false;
      std::string path, image_name;
      uint64_t position = 0;
   } saved[kNbFds];
   for (int fd = 1; fd < kNbFds; fd++)
   {
      saved[fd].open = state.U8() != 0;
      if (!saved[fd].open)
         continue;
      saved[fd].in_image = state.U8() != 0;
      saved[fd].writable = state.U8() != 0;
      saved[fd].path = state.Text();
      saved[fd].image_name = state.Text();
      saved[fd].position = state.U64();
   }
   RomConfig config;
   config.total_roms = static_cast<int>(std::min<uint64_t>(state.U32(), kNbSlots));
   config.m4_rom_number = static_cast<int>(state.U32() & 0xFF);
   config.m4_rom_enabled = state.U8() != 0;
   config.range_start = static_cast<int>(state.U32() & 0xFF);
   config.lower_enabled = state.U8() != 0;
   config.lower_slot = static_cast<int>(std::min<uint64_t>(state.U32(), kNbSlots - 1));
   const bool config_from_card = state.U8() != 0;
   const unsigned char lower_map = static_cast<unsigned char>(state.U8());
   const bool roms_off = state.U8() != 0;
   const int roms_off_except = static_cast<int>(static_cast<int32_t>(state.U32()));
   std::vector<unsigned char> slots[kNbSlots];
   for (std::vector<unsigned char>& slot : slots)
   {
      slot = state.Bytes();
      if (!slot.empty() && slot.size() != kRomSize) slot.clear();
   }
   // Version 1 : no hack menu state, the NMI ROM as loaded now
   std::vector<unsigned char> nmi_image = nmi_image_;
   bool has_nmi_rom = has_nmi_rom_, hack_pending = false, nmi_mapped = false, nmi_ram_dis = false, nmi_off_armed = false;
   if (version >= 2)
   {
      nmi_image = state.Bytes();
      has_nmi_rom = state.U8() != 0;
      hack_pending = state.U8() != 0;
      nmi_mapped = state.U8() != 0;
      nmi_ram_dis = state.U8() != 0;
      nmi_off_armed = state.U8() != 0;
   }
   bool wifi_power = true;
   std::map<std::string, std::string> net_config = net_config_;
   std::vector<unsigned char> http_buffer;
   if (version >= 3)
   {
      wifi_power = state.U8() != 0;
      net_config.clear();
      const uint64_t nb = std::min<uint64_t>(state.U32(), 64);
      for (uint64_t i = 0; i < nb; i++)
      {
         const std::string key = state.Text();
         net_config[key] = state.Text();
      }
      http_buffer = state.Bytes();
      if (http_buffer.size() > kHttpBuffer) http_buffer.resize(kHttpBuffer);
   }
   if (!state.Ok() || image.size() != kRomSize || nmi_image.size() != kRomSize)
      return false;

   CloseAll();
   CloseNetwork();
   wifi_power_ = wifi_power;
   net_config_ = net_config;
   http_buffer_ = http_buffer;
   Remap([&] {
      image_ = image;
      has_rom_ = has_rom;
      rom_enabled_ = rom_enabled;
      latch_ = latch;
      config_ = config;
      config_from_card_ = config_from_card;
      lower_map_ = lower_map;
      roms_off_ = roms_off;
      roms_off_except_ = roms_off_except;
      for (int slot = 0; slot < kNbSlots; slot++) slots_[slot] = slots[slot];
      nmi_image_ = nmi_image;
      has_nmi_rom_ = has_nmi_rom;
      hack_pending_ = hack_pending;
      nmi_mapped_ = nmi_mapped;
      nmi_ram_dis_ = nmi_ram_dis;
      nmi_off_armed_ = nmi_off_armed;
   });
   // The page may have changed while the same ROM stays selected
   if (port_ != nullptr) port_->UpdateMemory();
   command_ = command;
   response_length_ = response_length;

   // The directory and the image, as they are on the card now
   cwd_ = cwd;
   dsk_ = DskImage();
   dsk_name_.clear();
   if (!dsk_name.empty() && card_ != nullptr)
   {
      std::vector<std::string> path = cwd;
      path.push_back(dsk_name);
      EnterDsk(path);
   }
   listing_set_ = false;
   if (listing_set)
   {
      DirSetArgs(listing_args);
      listing_index_ = std::min(listing_index, listing_.size());
   }
   dskx_args_ = dskx_args;
   dskx_index_ = dskx_index;

   // The open files, opened again at their position (a file gone stays closed)
   for (int fd = 1; fd < kNbFds; fd++)
   {
      const SavedFile& file = saved[fd];
      if (!file.open || card_ == nullptr)
         continue;
      OpenFile& open = files_[fd];
      if (file.in_image)
      {
         std::vector<unsigned char> content;
         DskImage image_file;
         if (ReadCardFile(card_.get(), file.path, content) && image_file.Load(content)
             && image_file.ReadFile(file.image_name, 0, open.data))
         {
            open.in_image = true;
            open.path = file.path;
            open.image_name = file.image_name;
            open.position = file.position;
         }
         continue;
      }
      const IHostStorage::Handle handle = card_->Open(file.path, file.writable ? IHostStorage::OpenMode::ReadWrite
                                                                                 : IHostStorage::OpenMode::Read);
      if (handle == IHostStorage::kNoHandle)
         continue;
      card_->Seek(handle, std::min(file.position, card_->Size(handle)));
      open.handle = handle;
      open.writable = file.writable;
      open.path = file.path;
   }
   return true;
}

///////////////////////////////////////////////////
// Network (WiFi module and NETAPI)

void M4Board::Plugged(ExpansionPort* port)
{
   IExpansionDevice::Plugged(port);
}

void M4Board::Unplugged()
{
   CloseNetwork();
   IExpansionDevice::Unplugged();
}

unsigned int M4Board::Tick()
{
   if (http_.valid() && http_.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
      FinishHttp();
   if (network_ != nullptr) PollNetwork();
   return kTickPeriod;
}

unsigned char* M4Board::SockInfoAt(int socket)
{
   const unsigned int at = static_cast<unsigned int>(RomWord(0x3F06)) - 0xC000u + static_cast<unsigned int>(socket) * 16;
   if (RomWord(0x3F06) < 0xC000 || socket < 0 || socket >= kNbSockets || at + 16 > kRomSize)
      return nullptr;
   return &image_[at];
}

const unsigned char* M4Board::SockInfo(int socket) const
{
   return const_cast<M4Board*>(this)->SockInfoAt(socket);
}

void M4Board::SetSockStatus(int socket, unsigned char status, unsigned char last_command)
{
   unsigned char* info = SockInfoAt(socket);
   if (info == nullptr)
      return;
   info[0] = status;
   info[1] = last_command;
}

void M4Board::SetSockReceived(int socket)
{
   unsigned char* info = SockInfoAt(socket);
   if (info == nullptr)
      return;
   const size_t received = sockets_[socket].received.size();
   info[2] = static_cast<unsigned char>(received & 0xFF);
   info[3] = static_cast<unsigned char>(received >> 8);
}

void M4Board::CloseSocket(int socket)
{
   NetSocket& net = sockets_[socket];
   if (network_ != nullptr && net.host != HostNetwork::kNoSocket) network_->Close(net.host);
   net = NetSocket();
   unsigned char* info = SockInfoAt(socket);
   if (info != nullptr) std::fill(info, info + 16, 0);
}

void M4Board::CloseNetwork()
{
   for (int socket = 0; socket < kNbSockets; socket++) CloseSocket(socket);
   // A lookup or a download in progress is left to end (the threads have their timeout) ; its result is dropped
   if (lookup_.valid()) lookup_.wait();
   lookup_ = std::future<std::pair<bool, uint32_t>>();
   if (http_.valid())
   {
      http_.wait();
      FinishHttp();
   }
}

void M4Board::PollNetwork()
{
   // Host name lookup : socket 0
   if (lookup_.valid() && lookup_.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
   {
      const std::pair<bool, uint32_t> found = lookup_.get();
      unsigned char* info = SockInfoAt(0);
      if (info != nullptr && found.first)
         for (int i = 0; i < 4; i++) info[4 + i] = static_cast<unsigned char>(found.second >> (8 * i));
      SetSockStatus(0, found.first ? kSockIdle : kSockError, 2);
   }

   for (int socket = 1; socket < kNbSockets; socket++)
   {
      NetSocket& net = sockets_[socket];
      if (!net.used || net.host == HostNetwork::kNoSocket)
         continue;
      if (net.connecting)
      {
         const HostNetwork::Progress progress = network_->ConnectProgress(net.host);
         if (progress == HostNetwork::Progress::Pending)
            continue;
         net.connecting = false;
         net.connected = progress == HostNetwork::Progress::Done;
         SetSockStatus(socket, net.connected ? kSockIdle : kSockError, net.connected ? 3 : 6);
         continue;
      }
      if (net.accepting)
      {
         uint32_t ip = 0;
         uint16_t port = 0;
         const HostNetwork::Socket accepted = network_->Accept(net.host, ip, port);
         if (accepted == HostNetwork::kNoSocket)
            continue;
         // The connection takes the place of the listening socket
         network_->Close(net.host);
         net.host = accepted;
         net.accepting = false;
         net.connected = true;
         unsigned char* info = SockInfoAt(socket);
         if (info != nullptr)
         {
            for (int i = 0; i < 4; i++) info[4 + i] = static_cast<unsigned char>(ip >> (8 * i));
            info[8] = static_cast<unsigned char>(port & 0xFF);
            info[9] = static_cast<unsigned char>(port >> 8);
         }
         SetSockStatus(socket, kSockIdle, 4);
         continue;
      }
      if (!net.connected)
         continue;
      // Data to send
      if (!net.to_send.empty())
      {
         const int sent = network_->Send(net.host, net.to_send.data(), static_cast<int>(net.to_send.size()));
         if (sent < 0)
         {
            net.to_send.clear();
            SetSockStatus(socket, kSockError, 6);
            continue;
         }
         net.to_send.erase(net.to_send.begin(), net.to_send.begin() + sent);
         if (net.to_send.empty()) SetSockStatus(socket, kSockIdle, 1);
      }
      // Data received, into the buffer of the card
      if (!net.remote_closed && net.received.size() < kReceiveBuffer)
      {
         unsigned char buffer[kReceiveBuffer];
         const int received = network_->Receive(net.host, buffer, static_cast<int>(kReceiveBuffer - net.received.size()));
         // M4FIRM.BIN v2.0.8 (0x0800C332) : each data message of the ESP sets the last command to 5 ; one of 0
         // bytes (the peer closed) sets the status to 3 at once, the data still waiting in the buffer
         if (received > 0)
         {
            net.received.insert(net.received.end(), buffer, buffer + received);
            SetSockReceived(socket);
            unsigned char* info = SockInfoAt(socket);
            if (info != nullptr) info[1] = 5;
         }
         else if (received == HostNetwork::kClosed)
         {
            net.remote_closed = true;
            SetSockStatus(socket, kSockRemoteClosed, 5);
         }
         else if (received == HostNetwork::kError)
         {
            net.remote_closed = true;
            SetSockStatus(socket, kSockError, 6);
            continue;
         }
      }
   }
}

std::string M4Board::NetworkStatusText() const
{
   // The texts of the firmware (M4FIRM.BIN v2.0.8), by status : 0 "Idle.", 1 "Connecting.", 2 "Wrong password.",
   // 3 "No AP found.", 4 "Connect failed.", 5 "Got IP a.b.c.d" (|NETSTAT shows the text only when not 5)
   if (!NetworkUp())
      return "Idle.\r\n";
   return "Got IP " + IpText(local_ip_) + "\r\n";
}

void M4Board::ExecuteNetwork(unsigned short command, const std::vector<unsigned char>& in, std::vector<unsigned char>& out)
{
   const int socket = in.empty() ? -1 : in[0];
   const bool user_socket = socket >= 1 && socket < kNbSockets && sockets_[socket].used;
   switch (command)
   {
   case C_NETSTAT:
      // The status string, then the status byte : 5 connected, 0 idle (network off : PROVISIONAL)
      Append(out, NetworkStatusText());
      out.push_back(NetworkUp() ? 5 : 0);
      break;
   case C_NETRSSI:
      out.push_back(NetworkUp() ? 20 : 31);
      break;
   case C_WIFIPOW:
      wifi_power_ = !in.empty() && in[0] != 0;
      if (!wifi_power_)
         for (int s = 0; s < kNbSockets; s++) CloseSocket(s);
      out.push_back(FR_OK);
      break;
   case C_SETNETWORK:
   {
      // "name=CPC6128, ssid=NETGEAR, pw=12345678, dhcp=1, dns1=8.8.8.8" : the keys given are changed
      const std::string text = String(in, 0);
      size_t at = 0;
      while (at < text.size())
      {
         size_t comma = text.find(',', at);
         if (comma == std::string::npos) comma = text.size();
         const std::string item = text.substr(at, comma - at);
         const size_t equal = item.find('=');
         if (equal != std::string::npos)
         {
            std::string key = item.substr(0, equal), value = item.substr(equal + 1);
            key.erase(0, key.find_first_not_of(' '));
            key.erase(key.find_last_not_of(' ') + 1);
            value.erase(0, value.find_first_not_of(' '));
            value.erase(value.find_last_not_of(' ') + 1);
            for (char& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (!key.empty()) net_config_[key] = value;
         }
         at = comma + 1;
      }
      SaveNetworkConfig();
      out.push_back(FR_OK);
      break;
   }
   case C_GETNETWORK:
   {
      // char name[16], ssid[32], password[64] ; ip, nm, gw, dns1, dns2, dhcp, timezone (32 bits) ; ntp[48] ; 2
      // reserved ; mac[6]
      auto text = [&out, this](const char* key, size_t size) {
         const auto found = net_config_.find(key);
         const std::string value = found != net_config_.end() ? found->second : std::string();
         for (size_t i = 0; i < size; i++) out.push_back(i < value.size() && i + 1 < size ? static_cast<unsigned char>(value[i]) : 0);
      };
      auto number = [&out](uint32_t value) {
         for (int i = 0; i < 4; i++) out.push_back(static_cast<unsigned char>(value >> (8 * i)));
      };
      // An address : a.b.c.d as a, b, c, d (|NETSTAT shows these bytes in memory order, disp_ip of M4ROM.s)
      auto address = [&out](uint32_t ip) {
         for (int i = 3; i >= 0; i--) out.push_back(static_cast<unsigned char>(ip >> (8 * i)));
      };
      auto config = [this](const char* key) {
         const auto found = net_config_.find(key);
         return found != net_config_.end() ? found->second : std::string();
      };
      text("name", 16);
      text("ssid", 32);
      text("pw", 64);
      const bool dhcp = config("dhcp") != "0";
      address(dhcp || config("ip").empty() ? local_ip_ : IpValue(config("ip")));
      address(IpValue(config("nm").empty() ? "255.255.255.0" : config("nm")));
      address(IpValue(config("gw")));
      address(IpValue(config("dns1")));
      address(IpValue(config("dns2")));
      number(dhcp ? 1 : 0);
      number(static_cast<uint32_t>(std::atoi(config("tz").c_str())));
      text("ntp", 48);
      out.push_back(0);
      out.push_back(0);
      const unsigned char mac[6] = { 0x02, 0x53, 0x42, 0x4F, 0x58, 0x34 };   // locally administered
      out.insert(out.end(), mac, mac + 6);
      break;
   }
   case C_NETSOCKET:
   {
      // data[0] domain, data[1] type, data[2] protocol : TCP only. The socket number, 255 when none.
      unsigned char result = 0xFF;
      if (NetworkUp() && network_ != nullptr)
      {
         for (int s = 1; s < kNbSockets && result == 0xFF; s++)
         {
            if (sockets_[s].used)
               continue;
            const HostNetwork::Socket host = network_->OpenTcp();
            if (host == HostNetwork::kNoSocket)
               break;
            CloseSocket(s);
            sockets_[s].used = true;
            sockets_[s].host = host;
            result = static_cast<unsigned char>(s);
         }
      }
      out.push_back(result);
      break;
   }
   case C_NETCONNECT:
   {
      // data[1-4] : IP (low byte first : the last number of a.b.c.d), data[5-6] : port
      unsigned char result = 0xFF;
      if (user_socket && in.size() >= 7 && NetworkUp())
      {
         NetSocket& net = sockets_[socket];
         const uint32_t ip = Read32(in, 1);
         const uint16_t port = static_cast<uint16_t>(in[5] | (in[6] << 8));
         if (network_->Connect(net.host, ip, port))
         {
            net.connecting = true;
            SetSockStatus(socket, kSockConnecting, 3);
            result = 0;
         }
      }
      out.push_back(result);
      break;
   }
   case C_NETCLOSE:
      if (socket >= 1 && socket < kNbSockets) CloseSocket(socket);
      out.push_back(0);
      break;
   case C_NETSEND:
   {
      // data[1-2] : size, data[3..] : the data
      unsigned char result = 0xFF;
      if (user_socket && sockets_[socket].connected && in.size() >= 3)
      {
         NetSocket& net = sockets_[socket];
         const size_t size = std::min<size_t>(in[1] | (in[2] << 8), in.size() - 3);
         net.to_send.insert(net.to_send.end(), in.begin() + 3, in.begin() + 3 + static_cast<std::ptrdiff_t>(size));
         if (!net.to_send.empty()) SetSockStatus(socket, kSockSending, 1);
         result = 0;
      }
      out.push_back(result);
      break;
   }
   case C_NETRECV:
   {
      // data[1-2] : size wanted (0x800 at most). Return 0, the size, the data.
      if (!user_socket || in.size() < 3)
      {
         out.push_back(0xFF);
         out.push_back(0);
         out.push_back(0);
         break;
      }
      NetSocket& net = sockets_[socket];
      const size_t size = std::min<size_t>({ static_cast<size_t>(in[1] | (in[2] << 8)), net.received.size(), kMaxRead });
      out.push_back(0);
      out.push_back(static_cast<unsigned char>(size & 0xFF));
      out.push_back(static_cast<unsigned char>(size >> 8));
      out.insert(out.end(), net.received.begin(), net.received.begin() + static_cast<std::ptrdiff_t>(size));
      net.received.erase(net.received.begin(), net.received.begin() + static_cast<std::ptrdiff_t>(size));
      SetSockReceived(socket);
      break;
   }
   case C_NETHOSTIP:
   {
      // The lookup runs on the host ; socket 0 : status 5 until the address is at +4. Return 1 : in progress.
      const std::string host = String(in, 0);
      if (!NetworkUp() || host.empty() || lookup_.valid())
      {
         out.push_back(0xFF);
         break;
      }
      SetSockStatus(0, kSockLookup, 2);
      lookup_ = std::async(std::launch::async, [host]() {
         uint32_t ip = 0;
         const bool found = HostNetwork::Resolve(host, ip);
         return std::make_pair(found, ip);
      });
      out.push_back(1);
      break;
   }
   case C_NETBIND:
   {
      // data[1-4] : IP (0 : any), data[5-6] : port. The host listens on 127.0.0.1 only.
      unsigned char result = 0xFF;
      if (user_socket && in.size() >= 7 && NetworkUp())
      {
         const uint16_t port = static_cast<uint16_t>(in[5] | (in[6] << 8));
         if (network_->Bind(sockets_[socket].host, 0x7F000001, port)) result = 0;
      }
      out.push_back(result);
      break;
   }
   case C_NETLISTEN:
      out.push_back(user_socket && NetworkUp() && network_->Listen(sockets_[socket].host) ? 0 : 0xFF);
      break;
   case C_NETACCEPT:
   {
      unsigned char result = 0xFF;
      if (user_socket && NetworkUp())
      {
         sockets_[socket].accepting = true;
         SetSockStatus(socket, kSockAccepting, 4);
         result = 0;
      }
      out.push_back(result);
      break;
   }
   default:
      out.push_back(0xFF);
      break;
   }
}

void M4Board::StartHttp(unsigned short command, const std::vector<unsigned char>& in)
{
   // C_HTTPGET : "[@]url[>file]". C_HTTPGETMEM : data[0-1] size, then "url, offset=n".
   HttpRequest request;
   request.command = command;
   uint64_t offset = 0, size = 0;
   std::string text;
   if (command == C_HTTPGETMEM)
   {
      size = in.size() >= 2 ? std::min<size_t>(in[0] | (in[1] << 8), kHttpBuffer) : 0;
      text = String(in, 2);
      const size_t comma = text.find(',');
      if (comma != std::string::npos)
      {
         const std::string option = text.substr(comma + 1);
         const size_t equal = option.find('=');
         if (equal != std::string::npos) offset = std::strtoull(option.c_str() + equal + 1, nullptr, 0);
         text = text.substr(0, comma);
      }
   }
   else
   {
      text = String(in, 0);
      if (!text.empty() && text[0] == '@')
      {
         request.silent = true;
         text = text.substr(1);
      }
      const size_t arrow = text.find('>');
      if (arrow != std::string::npos)
      {
         request.file_name = text.substr(arrow + 1);
         text = text.substr(0, arrow);
      }
   }
   request.url = text;
   http_request_ = request;
   http_start_ = std::chrono::steady_clock::now();

   std::string host, path;
   uint16_t port = 80;
   const bool valid = NetworkUp() && ParseUrl(text, host, port, path);
   http_ = std::async(std::launch::async, [valid, host, port, path, offset, size]() {
      HostNetwork::HttpResult result;
      if (!valid)
         result.error = "No network";
      else
         HostNetwork::HttpGet(host, port, path, offset, size, result);
      return result;
   });
   // The ROM reads the response after the OUT : held there while the host downloads. Without a port (tests of the
   // card alone) : answered now.
   if (port_ != nullptr)
      port_->SetWait(this, true);
   else
      FinishHttp();
}

void M4Board::FinishHttp()
{
   if (!http_.valid())
      return;
   const HostNetwork::HttpResult result = http_.get();
   std::vector<unsigned char> out;
   const bool ok = result.error.empty();
   if (http_request_.command == C_HTTPGETMEM)
   {
      http_buffer_ = ok ? result.body : std::vector<unsigned char>();
      if (http_buffer_.size() > kHttpBuffer) http_buffer_.resize(kHttpBuffer);
      out.push_back(static_cast<unsigned char>(http_buffer_.size() & 0xFF));
      out.push_back(static_cast<unsigned char>(http_buffer_.size() >> 8));
   }
   else
   {
      // The file : the name after '>', else the attachment name, else the last part of the URL
      std::string name = http_request_.file_name;
      if (name.empty()) name = result.file_name;
      if (name.empty())
      {
         std::string url = http_request_.url;
         const size_t query = url.find('?');
         if (query != std::string::npos) url = url.substr(0, query);
         const size_t slash = url.find_last_of('/');
         name = slash == std::string::npos ? std::string() : url.substr(slash + 1);
      }
      bool done = false;
      if (ok && card_ != nullptr && !card_->IsReadOnly() && !InDsk() && !name.empty())
      {
         std::vector<std::string> parts;
         bool exists = false;
         const IHostStorage::Handle handle = Resolve(name, true, parts, exists)
                                                ? card_->Open(Join(parts), IHostStorage::OpenMode::Create)
                                                : IHostStorage::kNoHandle;
         if (handle != IHostStorage::kNoHandle)
         {
            const int size = static_cast<int>(result.body.size());
            done = size == 0 || card_->Write(handle, result.body.data(), size) == size;
            card_->Close(handle);
         }
      }
      // M4FIRM.BIN v2.0.8 (handler of C_HTTPGET, 0x0800A57C) : '@' gives 0 and the error code of the download ;
      // else "Downloaded in n s" (the seconds, 1 at least) or, for any failure, "Error occurred."
      if (http_request_.silent)
      {
         out.push_back(0);
         out.push_back(done ? 0 : 1);   // the error code : its values are of the ESP (PROVISIONAL)
      }
      else if (done)
      {
         const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - http_start_).count();
         Append(out, "Downloaded in " + std::to_string(seconds == 0 ? 1 : seconds) + " s\r\n");
      }
      else
      {
         Append(out, "Error occurred.\r\n");
      }
   }
   Respond(http_request_.command, out);
   if (port_ != nullptr) port_->SetWait(this, false);
}

void M4Board::LoadNetworkConfig()
{
   // /M4/config.txt : "key=value" lines ; the defaults of the firmware without it
   net_config_.clear();
   net_config_["name"] = "cpc";
   net_config_["dhcp"] = "1";
   net_config_["ntp"] = "ntp.inet.tele.dk";
   if (card_ == nullptr)
      return;
   std::vector<std::string> parts;
   bool exists = false;
   std::vector<unsigned char> content;
   if (!Resolve("/M4/config.txt", false, parts, exists) || !exists || !ReadCardFile(card_.get(), Join(parts), content))
      return;
   const std::string text(content.begin(), content.end());
   size_t at = 0;
   while (at < text.size())
   {
      size_t end = text.find('\n', at);
      if (end == std::string::npos) end = text.size();
      std::string line = text.substr(at, end - at);
      if (!line.empty() && line.back() == '\r') line.pop_back();
      const size_t equal = line.find('=');
      if (equal != std::string::npos && equal > 0) net_config_[line.substr(0, equal)] = line.substr(equal + 1);
      at = end + 1;
   }
}

void M4Board::SaveNetworkConfig()
{
   if (card_ == nullptr || card_->IsReadOnly())
      return;
   std::vector<std::string> folder, file;
   bool exists = false;
   if (!Resolve("/M4", true, folder, exists))
      return;
   if (!exists && !card_->MakeDirectory(Join(folder)))
      return;
   if (!Resolve("/M4/config.txt", true, file, exists))
      return;
   // The lines of the firmware (M4FIRM.BIN v2.0.8), in its order ; its defaults : name cpc, dhcp 1, ntp
   // ntp.inet.tele.dk
   auto value = [this](const char* key, const char* missing) {
      const auto found = net_config_.find(key);
      return found != net_config_.end() ? found->second : std::string(missing);
   };
   std::string text;
   text += "ssid=" + value("ssid", "") + "\r\n";
   text += "pw=" + value("pw", "") + "\r\n";
   text += "name=" + value("name", "cpc") + "\r\n";
   text += "dhcp=" + value("dhcp", "1") + "\r\n";
   for (const char* key : { "ip", "nm", "gw", "dns1", "dns2" })
      text += std::string(key) + "=" + IpText(IpValue(value(key, "0.0.0.0"))) + "\r\n";
   text += "tz=" + std::to_string(std::atoi(value("tz", "0").c_str())) + "\r\n";
   text += "ntp=" + value("ntp", "ntp.inet.tele.dk") + "\r\n";
   const IHostStorage::Handle handle = card_->Open(Join(file), IHostStorage::OpenMode::Create);
   if (handle == IHostStorage::kNoHandle)
      return;
   if (!text.empty()) card_->Write(handle, reinterpret_cast<const unsigned char*>(text.data()), static_cast<int>(text.size()));
   card_->Close(handle);
}
