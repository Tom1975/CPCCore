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
      { "Rom", "M4 ROM", IDevice::Setting::Type::File, "M4ROM.BIN",
        "Z80 ROM of the M4 (M4ROM.BIN, in the firmware M4FIRM.BIN) ; a M4ROM.BIN at the root of the card replaces it",
        0, 0, nullptr, "*.bin;*.rom" },
      { "RomSlot", "ROM number", IDevice::Setting::Type::Integer, "6",
        "Upper ROM number of the M4 ROM (romconfig.bin) : 6 by default, 7 replaces AMSDOS", 0, 255, nullptr, nullptr },
      { "NmiRom", "NMI ROM", IDevice::Setting::Type::File, "M4NMI.BIN",
        "Hack menu of the M4 (M4NMI.BIN : nmirom.s of github M4Duke/m4hackmenu, in the firmware M4FIRM.BIN)", 0, 0,
        nullptr, "*.bin;*.rom" },
   };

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

   // 1 : without the hack menu ; 2 : the NMI ROM and its state at the end
   constexpr unsigned int kStateVersion = 2;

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
   if (key == "Rom") return rom_path_;
   if (key == "RomSlot") return std::to_string(slot_);
   if (key == "NmiRom") return nmi_rom_path_;
   return std::string();
}

bool M4Board::SetSetting(const std::string& key, const std::string& value)
{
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
   if (key != "SdCard" || (storage != nullptr && !storage->HasFiles()))
      return false;
   CloseAll();
   card_ = std::move(storage);
   card_path_ = card_ != nullptr ? path : std::string();
   cwd_.clear();
   dsk_ = DskImage();
   dsk_name_.clear();
   listing_set_ = false;
   // A card inserted : the firmware reads its ROM board again. The ROM page is not loaded again (its M4ROM.BIN is
   // read at power on) : the M4 ROM keeps its variables there while the CPC runs.
   Remap([&] { LoadRomBoard(); });
   return true;
}

std::string M4Board::SettingNote(const std::string& key) const
{
   if (key == "SdCard")
   {
      if (card_ == nullptr) return "empty";
      return card_->IsReadOnly() ? "write protected" : std::string();
   }
   if (key == "Rom" && !has_rom_) return "no ROM : the card is not seen";
   if (key == "NmiRom" && !has_nmi_rom_) return "no NMI ROM : the HACK button does nothing";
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
   // The microcontroller starts : its ROM page from the flash (or the card), no file open, at the root
   CloseAll();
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
      // The status string, then the status byte : 0, idle
      Append(out, "WiFi not emulated\r\n");
      out.push_back(0);
      break;
   case C_HTTPGET:
   case C_UPGRADE:
      Append(out, "Network not emulated\r\n");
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
}

bool M4Board::LoadState(const unsigned char* data, size_t size)
{
   StateReader state(data, size);
   const unsigned int version = state.U8();
   if (version != 1 && version != kStateVersion)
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
   if (!state.Ok() || image.size() != kRomSize || nmi_image.size() != kRomSize)
      return false;

   CloseAll();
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
