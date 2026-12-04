#include "stdafx.h"
#include "M4Board.h"
#include "Ch376.h"
#include "ExpansionPort.h"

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
   };

   // DATAPORT, ACKPORT (A15-A8), and every OUT with A13 = 0 : the ROM select latch
   const IExpansionDevice::IoRange kM4Ranges[] = { { 0xFF00, M4Board::kDataPort }, { 0xFF00, M4Board::kAckPort },
                                                   { 0x2000, 0x0000 } };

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

M4Board::M4Board() : image_(kRomSize, 0)
{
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
   const bool was_selected = Selected();
   slot_ = slot;
   if (port_ != nullptr && was_selected != Selected())
      port_->UpdateMemory();
   return true;
}

bool M4Board::SetFileSetting(const std::string& key, const std::string& path, const unsigned char* data, size_t size)
{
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
   listing_set_ = false;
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
   return std::string();
}

///////////////////////////////////////////////////
// The card on the connector

int M4Board::IoRanges(const IoRange** ranges) const
{
   *ranges = kM4Ranges;
   return 3;
}

void M4Board::LoadImage()
{
   const bool was_selected = Selected();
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
   if (port_ != nullptr && (was_selected || Selected()))
      port_->UpdateMemory();
}

void M4Board::PowerOn()
{
   // The microcontroller starts : its ROM page from the flash (or the card), no file open, at the root
   CloseAll();
   cwd_.clear();
   listing_set_ = false;
   command_.clear();
   rom_enabled_ = true;
   latch_ = 0;
   LoadImage();
}

void M4Board::Reset()
{
   // The microcontroller is not reset with the CPC : the page, its configuration area and the files are kept. A
   // command cut by the reset is dropped.
   command_.clear();
}

void M4Board::SetLatch(unsigned char latch)
{
   const bool was_selected = Selected();
   latch_ = latch;
   if (port_ != nullptr && was_selected != Selected())
      port_->UpdateMemory();
}

void M4Board::IoWrite(unsigned short address, unsigned char data)
{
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

bool M4Board::GetMemoryWindow(int page, MemoryWindow& window) const
{
   if (page != 3 || !Selected())
      return false;
   window.rom_dis = true;
   window.read = const_cast<unsigned char*>(image_.data());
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
   for (OpenFile& file : files_)
   {
      if (file.handle != IHostStorage::kNoHandle && card_ != nullptr) card_->Close(file.handle);
      file = OpenFile();
   }
}

M4Board::OpenFile* M4Board::File(int fd)
{
   if (fd < 1 || fd >= kNbFds || files_[fd].handle == IHostStorage::kNoHandle || card_ == nullptr)
      return nullptr;
   return &files_[fd];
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
      OpenFile* file = File(fd);
      unsigned char result = FR_OK;
      if (file == nullptr) result = FR_INVALID_OBJECT;
      else if (!file->writable) result = FR_DENIED;
      else if (in.size() > 1 && card_->Write(file->handle, in.data() + 1, static_cast<int>(in.size() - 1)) != static_cast<int>(in.size() - 1))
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
      card_->Close(file->handle);
      *file = OpenFile();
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
      const uint64_t size = card_->Size(file->handle);
      if (position > size)
      {
         if (!file->writable) position = size;
         else card_->Resize(file->handle, position);
      }
      out.push_back(card_->Seek(file->handle, position) ? FR_OK : FR_DISK_ERR);
      break;
   }
   case C_EOF:
   {
      OpenFile* file = File(fd);
      out.push_back(file == nullptr || card_->Tell(file->handle) >= card_->Size(file->handle) ? 1 : 0);
      break;
   }
   case C_FTELL:
   case C_FSIZE:
   {
      OpenFile* file = File(fd);
      Append32(out, file == nullptr ? 0 : command == C_FTELL ? card_->Tell(file->handle) : card_->Size(file->handle));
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
      const std::string name = String(in, 0);
      std::vector<std::string> parts;
      bool exists = false;
      IHostStorage::Entry entry;
      if (name.empty())
      {
         out.push_back(FR_OK);
      }
      else if (card_ != nullptr && Resolve(name, false, parts, exists) && exists
               && (parts.empty() || (card_->Stat(Join(parts), entry) && entry.directory)))
      {
         cwd_ = parts;
         listing_set_ = false;
         out.push_back(FR_OK);
      }
      else
      {
         out.push_back(0xFF);
      }
      break;
   }
   case C_GETPATH:
      Append(out, CurrentPath());
      break;
   case C_FREE:
   {
      char text[64];
      const uint64_t free_k = card_ != nullptr ? card_->FreeSpace() / 1024 : 0;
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
   {
      // "new\0old" for C_RENAME, "source\0destination\0" for C_COPYFILE
      const std::string first = String(in, 0);
      const std::string second = String(in, first.size() + 1);
      std::string message;
      const unsigned char result = command == C_RENAME ? Rename(first, second, message) : CopyFile(first, second, message);
      out.push_back(result);
      Append(out, message);
      break;
   }
   case C_FSTAT:
      Stat(String(in, 0), out);
      break;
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
      // data[0-1] : offset, data[2-3] : size, data[4] : ROM (0 : the M4 ROM, 255 : the NMI ROM, not modelled)
      if (in.size() >= 5 && in[4] == 0)
      {
         const unsigned int to = in[0] | (in[1] << 8);
         const unsigned int size = std::min<unsigned int>(in[2] | (in[3] << 8), static_cast<unsigned int>(in.size() - 5));
         for (unsigned int i = 0; i < size && to + i < kRomSize; i++) image_[to + i] = in[5 + i];
      }
      out.push_back(FR_OK);
      break;
   }
   case C_ROMCP:
   {
      // data[0-1] : destination, data[2] : source bank, data[3-4] : source, data[5] : destination bank, data[6-7] : size
      if (in.size() >= 8 && in[2] == 0 && in[5] == 0)
      {
         const unsigned int to = in[0] | (in[1] << 8), from = in[3] | (in[4] << 8), size = in[6] | (in[7] << 8);
         if (to + size <= kRomSize && from + size <= kRomSize)
            std::memmove(image_.data() + to, image_.data() + from, size);
      }
      out.push_back(FR_OK);
      break;
   }
   case C_M4OFF:
      // The ROM is off until the next power cycle ; the card would then reset the CPC (no /RESET output here)
      rom_enabled_ = false;
      if (port_ != nullptr) port_->UpdateMemory();
      out.push_back(FR_OK);
      break;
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
   return Join(cwd_);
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
   parts = (!name.empty() && (name[0] == '/' || name[0] == '\\')) ? std::vector<std::string>() : cwd_;
   const std::vector<std::string> names = SplitPath(name);
   for (size_t i = 0; i < names.size(); i++)
   {
      const bool last = (i + 1 == names.size());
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
   files_[fd].handle = handle;
   files_[fd].writable = (open_mode != IHostStorage::OpenMode::Read);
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
   else if (wanted != 0 && (read = card_->Read(file->handle, data.data(), static_cast<int>(wanted))) < 0)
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
   if (card_ == nullptr) result = FR_NOT_READY;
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
