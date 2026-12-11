#include "stdafx.h"
#include "FatImageStorage.h"

#include <algorithm>
#include <cstring>
#include <ctime>
#include <fstream>
#include <memory>

namespace
{
   constexpr unsigned int kSector = IHostStorage::kSectorSize;
   constexpr unsigned char ATTR_READ_ONLY = 0x01;
   constexpr unsigned char ATTR_VOLUME_ID = 0x08;
   constexpr unsigned char ATTR_DIRECTORY = 0x10;
   constexpr unsigned char ATTR_ARCHIVE = 0x20;
   constexpr unsigned char ATTR_LONG_NAME = 0x0F;
   constexpr unsigned char kDeleted = 0xE5;
   constexpr unsigned int kLongChars = 13;          // characters of a long name entry (FATGEN §7)

   unsigned int Le16(const unsigned char* p) { return p[0] | (p[1] << 8); }
   uint32_t Le32(const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24); }
   void PutLe16(unsigned char* p, unsigned int v) { p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; }
   void PutLe32(unsigned char* p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (v >> (8 * i)) & 0xFF; }

   std::string Upper(const std::string& s)
   {
      std::string u = s;
      for (char& c : u) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
      return u;
   }

   // A boot sector of a FAT volume (FATGEN §3) : 512-byte sectors only
   bool IsBootSector(const unsigned char* s)
   {
      if (s[510] != 0x55 || s[511] != 0xAA) return false;
      if (s[0] != 0xEB && s[0] != 0xE9) return false;
      const unsigned int per_cluster = s[13];
      return Le16(s + 11) == kSector && per_cluster != 0 && (per_cluster & (per_cluster - 1)) == 0 && Le16(s + 14) != 0
             && s[16] != 0;
   }

   // Characters of a short name (FATGEN §6.1), besides A-Z and 0-9
   bool ShortChar(unsigned char c)
   {
      if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c >= 0x80) return true;
      return c != 0 && strchr("!#$%&'()-@^_`{}~", c) != nullptr;
   }

   unsigned char Checksum(const unsigned char* short_name)
   {
      unsigned char sum = 0;
      for (int i = 0; i < 11; i++) sum = static_cast<unsigned char>(((sum & 1) << 7) + (sum >> 1) + short_name[i]);
      return sum;
   }

   std::u16string Utf16(const std::string& text)
   {
      std::u16string out;
      for (size_t i = 0; i < text.size();)
      {
         const unsigned char c = static_cast<unsigned char>(text[i]);
         uint32_t code = c;
         size_t length = 1;
         if (c >= 0xF0 && i + 3 < text.size()) { code = ((c & 0x07) << 18) | ((text[i + 1] & 0x3F) << 12) | ((text[i + 2] & 0x3F) << 6) | (text[i + 3] & 0x3F); length = 4; }
         else if (c >= 0xE0 && i + 2 < text.size()) { code = ((c & 0x0F) << 12) | ((text[i + 1] & 0x3F) << 6) | (text[i + 2] & 0x3F); length = 3; }
         else if (c >= 0xC0 && i + 1 < text.size()) { code = ((c & 0x1F) << 6) | (text[i + 1] & 0x3F); length = 2; }
         if (code >= 0x10000)
         {
            code -= 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (code >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (code & 0x3FF)));
         }
         else
            out.push_back(static_cast<char16_t>(code));
         i += length;
      }
      return out;
   }

   std::string Utf8(const std::u16string& text)
   {
      std::string out;
      for (size_t i = 0; i < text.size(); i++)
      {
         uint32_t code = text[i];
         if (code >= 0xD800 && code < 0xDC00 && i + 1 < text.size())
            code = 0x10000 + ((code - 0xD800) << 10) + (text[++i] - 0xDC00);
         if (code < 0x80) out.push_back(static_cast<char>(code));
         else if (code < 0x800) { out.push_back(static_cast<char>(0xC0 | (code >> 6))); out.push_back(static_cast<char>(0x80 | (code & 0x3F))); }
         else if (code < 0x10000) { out.push_back(static_cast<char>(0xE0 | (code >> 12))); out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F))); out.push_back(static_cast<char>(0x80 | (code & 0x3F))); }
         else { out.push_back(static_cast<char>(0xF0 | (code >> 18))); out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F))); out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F))); out.push_back(static_cast<char>(0x80 | (code & 0x3F))); }
      }
      return out;
   }

   // The 11 characters of a valid 8.3 name ("README.TXT" -> "README  TXT"), "" when it is not one
   std::string ValidShortName(const std::string& name)
   {
      if (name.empty() || name[0] == '.' || name.size() > 12) return std::string();
      const size_t dot = name.find('.');
      const std::string base = name.substr(0, dot);
      const std::string ext = dot == std::string::npos ? std::string() : name.substr(dot + 1);
      if (base.empty() || base.size() > 8 || ext.size() > 3 || ext.find('.') != std::string::npos) return std::string();
      if (dot != std::string::npos && ext.empty()) return std::string();
      for (char c : base + ext) if (!ShortChar(static_cast<unsigned char>(c))) return std::string();
      std::string fat = base + std::string(8 - base.size(), ' ') + ext + std::string(3 - ext.size(), ' ');
      if (static_cast<unsigned char>(fat[0]) == kDeleted) fat[0] = 0x05;
      return fat;
   }

   void SplitPath(const std::string& path, std::vector<std::string>& parts, bool& valid)
   {
      valid = true;
      size_t at = 0;
      while (at <= path.size())
      {
         size_t slash = path.find_first_of("/\\", at);
         if (slash == std::string::npos) slash = path.size();
         const std::string part = path.substr(at, slash - at);
         if (part == "." || part == "..") valid = false;
         if (!part.empty()) parts.push_back(part);
         at = slash + 1;
      }
   }

   int64_t FromFat(unsigned int date, unsigned int time)
   {
      if (date == 0) return 0;
      std::tm local {};
      local.tm_year = static_cast<int>((date >> 9) + 80);
      local.tm_mon = static_cast<int>(((date >> 5) & 0x0F)) - 1;
      local.tm_mday = static_cast<int>(date & 0x1F);
      local.tm_hour = static_cast<int>(time >> 11);
      local.tm_min = static_cast<int>((time >> 5) & 0x3F);
      local.tm_sec = static_cast<int>((time & 0x1F) * 2);
      local.tm_isdst = -1;
      return static_cast<int64_t>(std::mktime(&local));
   }
}

///////////////////////////////////////////////////
// Found entries

std::string FatImageStorage::Found::Name() const
{
   if (!long_name.empty()) return long_name;
   std::string base = short_name.substr(0, 8), ext = short_name.substr(8, 3);
   base.erase(base.find_last_not_of(' ') + 1);
   ext.erase(ext.find_last_not_of(' ') + 1);
   if (!base.empty() && static_cast<unsigned char>(base[0]) == 0x05) base[0] = static_cast<char>(kDeleted);
   // The case flags of Windows NT (byte 12) : base and extension in lower case
   auto lower = [](std::string& s) { for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a'); };
   if (raw[12] & 0x08) lower(base);
   if (raw[12] & 0x10) lower(ext);
   return ext.empty() ? base : base + "." + ext;
}

uint32_t FatImageStorage::Found::Cluster() const
{
   return Le16(raw + 26) | (static_cast<uint32_t>(Le16(raw + 20)) << 16);
}

uint32_t FatImageStorage::Found::FileSize() const
{
   return Le32(raw + 28);
}

///////////////////////////////////////////////////
// Volume

FatImageStorage::FatImageStorage(const std::string& file, bool read_only) : HostImageStorage(file, read_only)
{
   if (valid_) Mount();
}

bool FatImageStorage::Mount()
{
   fat_type_ = 0;
   unsigned char boot[kSector];
   if (!ReadRaw(0, boot)) return false;
   volume_ = 0;
   if (!IsBootSector(boot))
   {
      // MBR : the first FAT partition (FAT12, FAT16, FAT16B, FAT32, FAT32 LBA, FAT16 LBA)
      if (boot[510] != 0x55 || boot[511] != 0xAA) return false;
      bool found = false;
      for (int i = 0; i < 4 && !found; i++)
      {
         const unsigned char* part = boot + 0x1BE + 16 * i;
         const unsigned char type = part[4];
         if (type != 0x01 && type != 0x04 && type != 0x06 && type != 0x0B && type != 0x0C && type != 0x0E) continue;
         unsigned char sector[kSector];
         if (ReadRaw(Le32(part + 8), sector) && IsBootSector(sector))
         {
            volume_ = Le32(part + 8);
            memcpy(boot, sector, kSector);
            found = true;
         }
      }
      if (!found) return false;
   }
   // BPB (FATGEN §3.1-3.3)
   sectors_per_cluster_ = boot[13];
   reserved_sectors_ = Le16(boot + 14);
   nb_fats_ = boot[16];
   root_entries_ = Le16(boot + 17);
   const uint32_t total = Le16(boot + 19) != 0 ? Le16(boot + 19) : Le32(boot + 32);
   fat_sectors_ = Le16(boot + 22) != 0 ? Le16(boot + 22) : Le32(boot + 36);
   if (fat_sectors_ == 0) return false;
   const uint32_t root_sectors = (root_entries_ * 32 + kSector - 1) / kSector;
   const uint64_t meta = reserved_sectors_ + static_cast<uint64_t>(nb_fats_) * fat_sectors_ + root_sectors;
   if (total <= meta) return false;
   root_sector_ = volume_ + reserved_sectors_ + static_cast<uint64_t>(nb_fats_) * fat_sectors_;
   data_sector_ = volume_ + meta;
   nb_clusters_ = static_cast<uint32_t>((total - meta) / sectors_per_cluster_);
   // The type comes from the number of clusters only (FATGEN §3.5)
   const int type = nb_clusters_ < 4085 ? 12 : nb_clusters_ < 65525 ? 16 : 32;
   // An image cut short : the clusters it holds
   if (data_sector_ >= sectors_) return false;
   nb_clusters_ = static_cast<uint32_t>(std::min<uint64_t>(nb_clusters_, (sectors_ - data_sector_) / sectors_per_cluster_));
   root_cluster_ = type == 32 ? Le32(boot + 44) : 0;
   fs_info_ = type == 32 ? Le16(boot + 48) : 0;
   if (fs_info_ == 0xFFFF) fs_info_ = 0;
   // The FAT must hold an entry for each cluster
   const uint64_t entries = static_cast<uint64_t>(fat_sectors_) * kSector * 8 / static_cast<uint64_t>(type);
   if (entries < nb_clusters_ + 2ull) nb_clusters_ = static_cast<uint32_t>(entries - 2);
   fat_type_ = type;
   if (!ReadFat())
   {
      fat_type_ = 0;
      return false;
   }
   return true;
}

bool FatImageStorage::ReadFat()
{
   fat_.assign(static_cast<size_t>(fat_sectors_) * kSector, 0);
   fat_dirty_.assign(fat_sectors_, false);
   for (uint32_t i = 0; i < fat_sectors_; i++)
      if (!ReadRaw(volume_ + reserved_sectors_ + i, &fat_[static_cast<size_t>(i) * kSector])) return false;
   next_free_ = 2;
   return true;
}

uint32_t FatImageStorage::FatEntry(uint32_t cluster) const
{
   switch (fat_type_)
   {
   case 12:
   {
      const size_t at = cluster + cluster / 2;
      const unsigned int value = fat_[at] | (fat_[at + 1] << 8);
      return (cluster & 1) ? value >> 4 : value & 0xFFF;
   }
   case 16:
      return Le16(&fat_[static_cast<size_t>(cluster) * 2]);
   default:
      return Le32(&fat_[static_cast<size_t>(cluster) * 4]) & 0x0FFFFFFF;
   }
}

void FatImageStorage::SetFatEntry(uint32_t cluster, uint32_t value)
{
   switch (fat_type_)
   {
   case 12:
   {
      const size_t at = cluster + cluster / 2;
      if (cluster & 1)
      {
         fat_[at] = static_cast<unsigned char>((fat_[at] & 0x0F) | ((value & 0x0F) << 4));
         fat_[at + 1] = static_cast<unsigned char>((value >> 4) & 0xFF);
      }
      else
      {
         fat_[at] = static_cast<unsigned char>(value & 0xFF);
         fat_[at + 1] = static_cast<unsigned char>((fat_[at + 1] & 0xF0) | ((value >> 8) & 0x0F));
      }
      fat_dirty_[at / kSector] = true;
      fat_dirty_[(at + 1) / kSector] = true;
      break;
   }
   case 16:
      PutLe16(&fat_[static_cast<size_t>(cluster) * 2], value);
      fat_dirty_[cluster * 2 / kSector] = true;
      break;
   default:
   {
      // The 4 high bits are reserved : kept (FATGEN §4)
      unsigned char* p = &fat_[static_cast<size_t>(cluster) * 4];
      PutLe32(p, (Le32(p) & 0xF0000000u) | (value & 0x0FFFFFFF));
      fat_dirty_[cluster * 4 / kSector] = true;
      break;
   }
   }
}

bool FatImageStorage::FlushFat()
{
   bool ok = true;
   bool changed = false;
   for (uint32_t i = 0; i < fat_sectors_; i++)
   {
      if (!fat_dirty_[i]) continue;
      changed = true;
      for (uint32_t copy = 0; copy < nb_fats_; copy++)
         ok = WriteRaw(volume_ + reserved_sectors_ + static_cast<uint64_t>(copy) * fat_sectors_ + i, &fat_[static_cast<size_t>(i) * kSector]) && ok;
      fat_dirty_[i] = false;
   }
   // FAT32 : the free count of FSInfo is a hint, marked unknown (FATGEN §5)
   if (changed && fs_info_ != 0 && !fs_info_done_)
   {
      unsigned char info[kSector];
      if (ReadRaw(volume_ + fs_info_, info) && Le32(info) == 0x41615252)
      {
         PutLe32(info + 488, 0xFFFFFFFF);
         PutLe32(info + 492, 0xFFFFFFFF);
         ok = WriteRaw(volume_ + fs_info_, info) && ok;
      }
      fs_info_done_ = true;
   }
   return ok;
}

bool FatImageStorage::IsEnd(uint32_t value) const
{
   // End of chain, bad cluster, or a value out of the volume (a broken chain is cut there)
   return value < 2 || value >= nb_clusters_ + 2;
}

uint32_t FatImageStorage::EndMark() const
{
   return fat_type_ == 12 ? 0xFFF : fat_type_ == 16 ? 0xFFFF : 0x0FFFFFFF;
}

uint64_t FatImageStorage::ClusterLba(uint32_t cluster) const
{
   return data_sector_ + static_cast<uint64_t>(cluster - 2) * sectors_per_cluster_;
}

uint32_t FatImageStorage::Allocate(uint32_t previous, bool zero)
{
   for (uint32_t n = 0; n < nb_clusters_; n++)
   {
      const uint32_t cluster = 2 + (next_free_ - 2 + n) % nb_clusters_;
      if (FatEntry(cluster) != 0) continue;
      SetFatEntry(cluster, EndMark());
      if (previous != 0) SetFatEntry(previous, cluster);
      next_free_ = cluster + 1 < nb_clusters_ + 2 ? cluster + 1 : 2;
      if (zero)
      {
         unsigned char blank[kSector] = {};
         for (uint32_t i = 0; i < sectors_per_cluster_; i++) WriteRaw(ClusterLba(cluster) + i, blank);
      }
      return cluster;
   }
   return 0;
}

void FatImageStorage::FreeChain(uint32_t first)
{
   uint32_t cluster = first;
   for (uint32_t n = 0; n <= nb_clusters_ && !IsEnd(cluster); n++)
   {
      const uint32_t next = FatEntry(cluster);
      SetFatEntry(cluster, 0);
      cluster = next;
   }
}

///////////////////////////////////////////////////
// Directories

bool FatImageStorage::DirSectors(Dir dir, std::vector<uint64_t>& sectors) const
{
   sectors.clear();
   if (dir == 0 && fat_type_ != 32)
   {
      const uint32_t count = (root_entries_ * 32 + kSector - 1) / kSector;
      for (uint32_t i = 0; i < count; i++) sectors.push_back(root_sector_ + i);
      return true;
   }
   uint32_t cluster = dir == 0 ? root_cluster_ : dir;
   for (uint32_t n = 0; n <= nb_clusters_ && !IsEnd(cluster); n++)
   {
      for (uint32_t i = 0; i < sectors_per_cluster_; i++) sectors.push_back(ClusterLba(cluster) + i);
      cluster = FatEntry(cluster);
   }
   return !sectors.empty();
}

bool FatImageStorage::ReadDir(Dir dir, std::vector<Found>& found, std::vector<unsigned char>* raw)
{
   found.clear();
   std::vector<uint64_t> sectors;
   if (!DirSectors(dir, sectors)) return false;
   std::vector<unsigned char> data(sectors.size() * kSector);
   for (size_t i = 0; i < sectors.size(); i++)
      if (!ReadRaw(sectors[i], &data[i * kSector])) return false;

   // Long name entries before a short entry (FATGEN §7) : their parts, the checksum they carry
   std::vector<std::u16string> parts;
   unsigned int expected = 0;
   unsigned char checksum = 0;
   uint32_t first = 0;
   const uint32_t count = static_cast<uint32_t>(data.size() / 32);
   for (uint32_t i = 0; i < count; i++)
   {
      const unsigned char* e = &data[static_cast<size_t>(i) * 32];
      if (e[0] == 0x00) break;
      if (e[0] == kDeleted)
      {
         expected = 0;
         continue;
      }
      if ((e[11] & 0x3F) == ATTR_LONG_NAME)
      {
         const unsigned int order = e[0] & 0x1F;
         if (e[0] & 0x40)
         {
            parts.assign(order, std::u16string());
            expected = order;
            checksum = e[13];
            first = i;
         }
         if (expected == 0 || order == 0 || order > parts.size() || e[13] != checksum)
         {
            expected = 0;
            continue;
         }
         std::u16string chars;
         static const int kOffsets[kLongChars] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
         for (int offset : kOffsets) chars.push_back(static_cast<char16_t>(Le16(e + offset)));
         parts[order - 1] = chars;
         continue;
      }
      Found entry;
      memcpy(entry.raw, e, 32);
      entry.short_name.assign(reinterpret_cast<const char*>(e), 11);
      entry.index = i;
      entry.first_slot = i;
      if (expected != 0 && Checksum(e) == checksum)
      {
         std::u16string name;
         for (const std::u16string& part : parts) name += part;
         const size_t end = name.find(u'\0');
         if (end != std::u16string::npos) name.resize(end);
         entry.long_name = Utf8(name);
         entry.first_slot = first;
      }
      expected = 0;
      // The volume label is not a file
      if ((e[11] & ATTR_VOLUME_ID) != 0 && (e[11] & ATTR_DIRECTORY) == 0) continue;
      found.push_back(entry);
   }
   if (raw != nullptr) raw->swap(data);
   return true;
}

bool FatImageStorage::ReadDirSlot(Dir dir, uint32_t index, unsigned char* entry)
{
   std::vector<uint64_t> sectors;
   unsigned char sector[kSector];
   if (!DirSectors(dir, sectors) || index / (kSector / 32) >= sectors.size()) return false;
   if (!ReadRaw(sectors[index / (kSector / 32)], sector)) return false;
   memcpy(entry, sector + (index % (kSector / 32)) * 32, 32);
   return true;
}

bool FatImageStorage::WriteDirSlot(Dir dir, uint32_t index, const unsigned char* entry)
{
   std::vector<uint64_t> sectors;
   unsigned char sector[kSector];
   if (!DirSectors(dir, sectors) || index / (kSector / 32) >= sectors.size()) return false;
   const uint64_t lba = sectors[index / (kSector / 32)];
   if (!ReadRaw(lba, sector)) return false;
   memcpy(sector + (index % (kSector / 32)) * 32, entry, 32);
   return WriteRaw(lba, sector);
}

bool FatImageStorage::FreeSlots(Dir dir, uint32_t count, uint32_t& first)
{
   // A long name takes up to 21 entries : a few clusters more at most
   for (int attempt = 0; attempt < 8; attempt++)
   {
      std::vector<Found> found;
      std::vector<unsigned char> raw;
      if (!ReadDir(dir, found, &raw)) return false;
      const uint32_t slots = static_cast<uint32_t>(raw.size() / 32);
      uint32_t run = 0;
      bool end = false;
      for (uint32_t i = 0; i < slots; i++)
      {
         const unsigned char mark = raw[static_cast<size_t>(i) * 32];
         if (mark == 0x00) end = true;
         if (end || mark == kDeleted)
         {
            if (++run == count)
            {
               first = i + 1 - count;
               return true;
            }
         }
         else
            run = 0;
      }
      // The root of FAT12 / FAT16 has a fixed size ; another directory gets a cluster more
      if (dir == 0 && fat_type_ != 32) return false;
      uint32_t last = dir == 0 ? root_cluster_ : dir;
      for (uint32_t n = 0; n <= nb_clusters_ && !IsEnd(FatEntry(last)); n++) last = FatEntry(last);
      if (Allocate(last, true) == 0) return false;
      FlushFat();
   }
   return false;
}

bool FatImageStorage::FindIn(Dir dir, const std::string& name, Found& found)
{
   std::vector<Found> entries;
   if (!ReadDir(dir, entries)) return false;
   const std::string wanted = Upper(name);
   for (const Found& entry : entries)
   {
      Found plain = entry;
      plain.long_name.clear();
      if (Upper(entry.long_name) == wanted || Upper(plain.Name()) == wanted)
      {
         found = entry;
         return true;
      }
   }
   return false;
}

bool FatImageStorage::Lookup(const std::string& path, Dir& parent, Found& found, bool& exists, std::string& name)
{
   std::vector<std::string> parts;
   bool valid = true;
   SplitPath(path, parts, valid);
   if (!valid || fat_type_ == 0) return false;
   parent = 0;
   exists = false;
   name.clear();
   if (parts.empty())
   {
      // The root
      found = Found();
      found.raw[11] = ATTR_DIRECTORY;
      exists = true;
      return true;
   }
   for (size_t i = 0; i < parts.size(); i++)
   {
      Found entry;
      if (!FindIn(parent, parts[i], entry))
      {
         if (i + 1 < parts.size()) return false;
         name = parts[i];
         return true;
      }
      if (i + 1 == parts.size())
      {
         found = entry;
         exists = true;
         return true;
      }
      if (!entry.IsDirectory()) return false;
      parent = entry.Cluster();
   }
   return false;
}

std::string FatImageStorage::MakeShortName(Dir dir, const std::string& name, bool& needs_long)
{
   const std::string valid = ValidShortName(Upper(name));
   needs_long = valid.empty() || Upper(name) != name;
   if (!valid.empty()) return valid;
   // "NAME~N.EXT" : the characters kept upper case, the others '_' (FATGEN §7, "basis-name generation")
   const size_t dot = name.find_last_of('.');
   auto clean = [](const std::string& part, size_t size) {
      std::string out;
      for (char c : Upper(part))
      {
         if (c == ' ' || c == '.') continue;
         out.push_back(ShortChar(static_cast<unsigned char>(c)) ? c : '_');
         if (out.size() == size) break;
      }
      return out;
   };
   const std::string base = clean(dot == std::string::npos || dot == 0 ? name : name.substr(0, dot), 8);
   const std::string ext = clean(dot == std::string::npos || dot == 0 ? std::string() : name.substr(dot + 1), 3);
   std::vector<Found> entries;
   ReadDir(dir, entries);
   for (int n = 1; n < 1000000; n++)
   {
      const std::string tail = "~" + std::to_string(n);
      std::string alias = (base.empty() ? std::string("_") : base).substr(0, 8 - tail.size()) + tail;
      alias += std::string(8 - alias.size(), ' ') + ext + std::string(3 - ext.size(), ' ');
      bool taken = false;
      for (const Found& entry : entries) taken = taken || entry.short_name == alias;
      if (!taken) return alias;
   }
   return std::string();
}

bool FatImageStorage::AddEntry(Dir dir, const std::string& name, const unsigned char* model, uint32_t& index)
{
   bool needs_long = false;
   const std::string short_name = MakeShortName(dir, name, needs_long);
   if (short_name.size() != 11) return false;
   const std::u16string long_name = Utf16(name);
   if (needs_long && long_name.size() > 255) return false;
   const uint32_t nb_long = needs_long ? static_cast<uint32_t>((long_name.size() + kLongChars - 1) / kLongChars) : 0;
   uint32_t first = 0;
   if (!FreeSlots(dir, nb_long + 1, first)) return false;

   unsigned char entry[32];
   memcpy(entry, model, 32);
   memcpy(entry, short_name.data(), 11);
   entry[12] = 0;
   const unsigned char sum = Checksum(entry);
   // Long name entries : the last part first, its order with 40H (FATGEN §7)
   static const int kOffsets[kLongChars] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
   for (uint32_t k = 0; k < nb_long; k++)
   {
      const uint32_t order = nb_long - k;
      unsigned char part[32] = {};
      part[0] = static_cast<unsigned char>(order | (k == 0 ? 0x40 : 0));
      part[11] = ATTR_LONG_NAME;
      part[13] = sum;
      for (unsigned int c = 0; c < kLongChars; c++)
      {
         const size_t at = (order - 1) * kLongChars + c;
         const unsigned int value = at < long_name.size() ? long_name[at] : at == long_name.size() ? 0x0000 : 0xFFFF;
         PutLe16(part + kOffsets[c], value);
      }
      if (!WriteDirSlot(dir, first + k, part)) return false;
   }
   index = first + nb_long;
   return WriteDirSlot(dir, index, entry);
}

bool FatImageStorage::RemoveEntry(Dir dir, const Found& found)
{
   bool ok = true;
   for (uint32_t i = found.first_slot; i <= found.index; i++)
   {
      unsigned char entry[32];
      if (!ReadDirSlot(dir, i, entry)) return false;
      entry[0] = kDeleted;
      ok = WriteDirSlot(dir, i, entry) && ok;
   }
   return ok;
}

void FatImageStorage::Touch(unsigned char* entry, int64_t when) const
{
   const std::time_t t = static_cast<std::time_t>(when);
   std::tm local {};
#ifdef _WIN32
   localtime_s(&local, &t);
#else
   localtime_r(&t, &local);
#endif
   const int year = std::max(1980, std::min(2107, local.tm_year + 1900));
   const unsigned int date = ((year - 1980) << 9) | ((local.tm_mon + 1) << 5) | local.tm_mday;
   const unsigned int time = (local.tm_hour << 11) | (local.tm_min << 5) | (local.tm_sec / 2);
   PutLe16(entry + 22, time);
   PutLe16(entry + 24, date);
   PutLe16(entry + 18, date);
   if (Le16(entry + 16) == 0)
   {
      PutLe16(entry + 14, time);
      PutLe16(entry + 16, date);
   }
}

IHostStorage::Entry FatImageStorage::MakeEntry(const Found& found) const
{
   Entry entry;
   entry.name = found.Name();
   entry.short_name = found.short_name;
   if (!entry.short_name.empty() && static_cast<unsigned char>(entry.short_name[0]) == 0x05) entry.short_name[0] = static_cast<char>(kDeleted);
   entry.directory = found.IsDirectory();
   entry.size = entry.directory ? 0 : found.FileSize();
   entry.read_only = (found.raw[11] & ATTR_READ_ONLY) != 0;
   entry.modified = FromFat(Le16(found.raw + 24), Le16(found.raw + 22));
   return entry;
}

///////////////////////////////////////////////////
// Files

bool FatImageStorage::List(const std::string& directory, std::vector<Entry>& entries)
{
   entries.clear();
   Dir parent = 0;
   Found found;
   bool exists = false;
   std::string name;
   if (!Lookup(directory, parent, found, exists, name) || !exists || !found.IsDirectory()) return false;
   std::vector<Found> list;
   if (!ReadDir(found.Cluster(), list)) return false;
   for (const Found& entry : list)
   {
      if (entry.short_name == ".          " || entry.short_name == "..         ") continue;
      entries.push_back(MakeEntry(entry));
   }
   return true;
}

bool FatImageStorage::Stat(const std::string& path, Entry& entry)
{
   Dir parent = 0;
   Found found;
   bool exists = false;
   std::string name;
   if (!Lookup(path, parent, found, exists, name) || !exists) return false;
   entry = MakeEntry(found);
   return true;
}

FatImageStorage::OpenFile* FatImageStorage::File(Handle handle)
{
   return handle >= 0 && handle < kMaxOpenFiles ? files_[handle] : nullptr;
}

IHostStorage::Handle FatImageStorage::Open(const std::string& path, OpenMode mode)
{
   Dir parent = 0;
   Found found;
   bool exists = false;
   std::string name;
   if (!Lookup(path, parent, found, exists, name)) return kNoHandle;
   const bool write = mode != OpenMode::Read;
   if (write && read_only_) return kNoHandle;
   Handle handle = kNoHandle;
   for (int i = 0; i < kMaxOpenFiles && handle == kNoHandle; i++)
      if (files_[i] == nullptr) handle = i;
   if (handle == kNoHandle) return kNoHandle;

   std::unique_ptr<OpenFile> file(new OpenFile());
   file->dir = parent;
   file->writable = write;
   file->append = mode == OpenMode::Append;
   if (exists)
   {
      if (found.IsDirectory() || (write && (found.raw[11] & ATTR_READ_ONLY) != 0)) return kNoHandle;
      file->index = found.index;
      file->first_cluster = found.Cluster();
      file->size = found.FileSize();
      if (mode == OpenMode::Create)
      {
         FreeChain(file->first_cluster);
         file->first_cluster = 0;
         file->size = 0;
         if (!UpdateEntry(*file)) return kNoHandle;
         FlushFat();
      }
   }
   else
   {
      if (mode == OpenMode::Read || mode == OpenMode::ReadWrite) return kNoHandle;
      unsigned char model[32] = {};
      model[11] = ATTR_ARCHIVE;
      Touch(model, static_cast<int64_t>(std::time(nullptr)));
      if (!AddEntry(parent, name, model, file->index)) return kNoHandle;
   }
   files_[handle] = file.release();
   return handle;
}

uint32_t FatImageStorage::ClusterAt(OpenFile& file, uint64_t position)
{
   const uint64_t number = position / ClusterBytes();
   uint32_t cluster = file.first_cluster;
   uint64_t at = 0;
   if (file.cached_cluster != 0 && file.cached_number <= number)
   {
      cluster = file.cached_cluster;
      at = file.cached_number;
   }
   for (; at < number && !IsEnd(cluster); at++) cluster = FatEntry(cluster);
   if (IsEnd(cluster)) return 0;
   file.cached_number = static_cast<uint32_t>(number);
   file.cached_cluster = cluster;
   return cluster;
}

bool FatImageStorage::Grow(OpenFile& file, uint64_t size)
{
   // The clusters for 'size' bytes, linked at the end of the chain
   const uint64_t needed = (size + ClusterBytes() - 1) / ClusterBytes();
   uint64_t have = 0;
   uint32_t last = 0;
   for (uint32_t cluster = file.first_cluster; !IsEnd(cluster) && have <= nb_clusters_; cluster = FatEntry(cluster))
   {
      last = cluster;
      have++;
   }
   for (; have < needed; have++)
   {
      const uint32_t cluster = Allocate(last, true);
      if (cluster == 0) return false;
      if (file.first_cluster == 0) file.first_cluster = cluster;
      last = cluster;
   }
   return true;
}

int FatImageStorage::Read(Handle handle, unsigned char* data, int size)
{
   OpenFile* file = File(handle);
   if (file == nullptr || size < 0) return -1;
   int done = 0;
   unsigned char sector[kSector];
   while (done < size && file->position < file->size)
   {
      const uint32_t cluster = ClusterAt(*file, file->position);
      if (cluster == 0) break;
      const uint64_t in_cluster = file->position % ClusterBytes();
      if (!ReadRaw(ClusterLba(cluster) + in_cluster / kSector, sector)) return done > 0 ? done : -1;
      const uint64_t offset = in_cluster % kSector;
      const uint64_t length = std::min<uint64_t>({ kSector - offset, static_cast<uint64_t>(size - done), file->size - file->position });
      memcpy(data + done, sector + offset, static_cast<size_t>(length));
      done += static_cast<int>(length);
      file->position += length;
   }
   return done;
}

int FatImageStorage::Write(Handle handle, const unsigned char* data, int size)
{
   OpenFile* file = File(handle);
   if (file == nullptr || !file->writable || read_only_ || size < 0) return -1;
   if (file->append) file->position = file->size;
   // A gap after the end : zeros (the clusters are zeroed when allocated, the end of the last one is cleared here)
   if (file->position > file->size)
   {
      const uint64_t target = file->position;
      file->position = file->size;
      static const unsigned char zeros[kSector] = {};
      while (file->position < target)
      {
         const int chunk = static_cast<int>(std::min<uint64_t>(kSector, target - file->position));
         if (Write(handle, zeros, chunk) != chunk) return -1;
      }
   }
   const uint64_t end = file->position + static_cast<uint64_t>(size);
   if (end > 0xFFFFFFFFull) return -1;
   const bool grown = Grow(*file, end);
   int done = 0;
   unsigned char sector[kSector];
   while (done < size)
   {
      const uint32_t cluster = ClusterAt(*file, file->position);
      if (cluster == 0) break;
      const uint64_t in_cluster = file->position % ClusterBytes();
      const uint64_t lba = ClusterLba(cluster) + in_cluster / kSector;
      const uint64_t offset = in_cluster % kSector;
      const uint64_t length = std::min<uint64_t>(kSector - offset, static_cast<uint64_t>(size - done));
      if (length < kSector && !ReadRaw(lba, sector)) break;
      memcpy(sector + offset, data + done, static_cast<size_t>(length));
      if (!WriteRaw(lba, sector)) break;
      done += static_cast<int>(length);
      file->position += length;
   }
   if (file->position > file->size) file->size = file->position;
   UpdateEntry(*file);
   FlushFat();
   return done > 0 || grown ? done : -1;
}

bool FatImageStorage::Seek(Handle handle, uint64_t position)
{
   OpenFile* file = File(handle);
   if (file == nullptr) return false;
   file->position = position;
   return true;
}

uint64_t FatImageStorage::Tell(Handle handle)
{
   OpenFile* file = File(handle);
   return file != nullptr ? file->position : 0;
}

uint64_t FatImageStorage::Size(Handle handle)
{
   OpenFile* file = File(handle);
   return file != nullptr ? file->size : 0;
}

bool FatImageStorage::Resize(Handle handle, uint64_t size)
{
   OpenFile* file = File(handle);
   if (file == nullptr || !file->writable || read_only_ || size > 0xFFFFFFFFull) return false;
   file->cached_cluster = 0;
   if (size < file->size)
   {
      const uint64_t keep = (size + ClusterBytes() - 1) / ClusterBytes();
      if (keep == 0)
      {
         FreeChain(file->first_cluster);
         file->first_cluster = 0;
      }
      else
      {
         uint32_t cluster = file->first_cluster;
         for (uint64_t n = 1; n < keep && !IsEnd(cluster); n++) cluster = FatEntry(cluster);
         if (!IsEnd(cluster))
         {
            FreeChain(FatEntry(cluster));
            SetFatEntry(cluster, EndMark());
         }
      }
      file->size = size;
   }
   else if (size > file->size)
   {
      // Zeros : the end of the last cluster cleared, the new clusters are zeroed
      const uint64_t position = file->position;
      static const unsigned char zeros[kSector] = {};
      file->position = file->size;
      const uint64_t clear_end = std::min<uint64_t>(size, (file->size + ClusterBytes() - 1) / ClusterBytes() * ClusterBytes());
      bool ok = true;
      while (ok && file->position < clear_end)
      {
         const int chunk = static_cast<int>(std::min<uint64_t>(kSector - file->position % kSector, clear_end - file->position));
         ok = Write(handle, zeros, chunk) == chunk;
      }
      ok = ok && Grow(*file, size);
      file->position = position;
      if (!ok)
      {
         FlushFat();
         return false;
      }
      file->size = size;
   }
   const bool ok = UpdateEntry(*file);
   return FlushFat() && ok;
}

bool FatImageStorage::UpdateEntry(OpenFile& file)
{
   unsigned char entry[32];
   if (!ReadDirSlot(file.dir, file.index, entry)) return false;
   PutLe16(entry + 26, file.first_cluster & 0xFFFF);
   PutLe16(entry + 20, fat_type_ == 32 ? file.first_cluster >> 16 : 0);
   PutLe32(entry + 28, static_cast<uint32_t>(file.size));
   entry[11] |= ATTR_ARCHIVE;
   Touch(entry, static_cast<int64_t>(std::time(nullptr)));
   return WriteDirSlot(file.dir, file.index, entry);
}

bool FatImageStorage::Close(Handle handle)
{
   OpenFile* file = File(handle);
   if (file == nullptr) return false;
   delete file;
   files_[handle] = nullptr;
   return true;
}

void FatImageStorage::CloseAll()
{
   for (int i = 0; i < kMaxOpenFiles; i++) Close(i);
}

bool FatImageStorage::MakeDirectory(const std::string& path)
{
   Dir parent = 0;
   Found found;
   bool exists = false;
   std::string name;
   if (read_only_ || !Lookup(path, parent, found, exists, name) || exists) return false;
   const uint32_t cluster = Allocate(0, true);
   if (cluster == 0) return false;
   unsigned char entry[32] = {};
   entry[11] = ATTR_DIRECTORY;
   PutLe16(entry + 26, cluster & 0xFFFF);
   PutLe16(entry + 20, fat_type_ == 32 ? cluster >> 16 : 0);
   Touch(entry, static_cast<int64_t>(std::time(nullptr)));
   uint32_t index = 0;
   if (!AddEntry(parent, name, entry, index))
   {
      FreeChain(cluster);
      FlushFat();
      return false;
   }
   // "." and ".." (FATGEN §6.1 : ".." of a subdirectory of the root holds 0)
   unsigned char dot[32];
   memcpy(dot, entry, 32);
   memcpy(dot, ".          ", 11);
   WriteDirSlot(cluster, 0, dot);
   memcpy(dot, "..         ", 11);
   PutLe16(dot + 26, parent & 0xFFFF);
   PutLe16(dot + 20, fat_type_ == 32 ? parent >> 16 : 0);
   WriteDirSlot(cluster, 1, dot);
   return FlushFat();
}

bool FatImageStorage::Remove(const std::string& path)
{
   Dir parent = 0;
   Found found;
   bool exists = false;
   std::string name;
   // The root (raw[0] 0) cannot be removed
   if (read_only_ || !Lookup(path, parent, found, exists, name) || !exists || found.raw[0] == 0) return false;
   if (found.IsDirectory())
   {
      std::vector<Found> inside;
      if (!ReadDir(found.Cluster(), inside)) return false;
      for (const Found& entry : inside)
         if (entry.short_name != ".          " && entry.short_name != "..         ") return false;
   }
   FreeChain(found.Cluster());
   const bool ok = RemoveEntry(parent, found);
   return FlushFat() && ok;
}

bool FatImageStorage::Rename(const std::string& from, const std::string& to)
{
   Dir from_parent = 0, to_parent = 0;
   Found found, target;
   bool exists = false, target_exists = false;
   std::string name, new_name;
   if (read_only_ || !Lookup(from, from_parent, found, exists, name) || !exists || found.raw[0] == 0) return false;
   if (!Lookup(to, to_parent, target, target_exists, new_name) || target_exists) return false;
   // A directory into itself
   if (found.IsDirectory())
      for (Dir dir = to_parent; dir != 0;)
      {
         if (dir == found.Cluster()) return false;
         unsigned char dotdot[32];
         if (!ReadDirSlot(dir, 1, dotdot)) break;
         dir = Le16(dotdot + 26) | (static_cast<uint32_t>(Le16(dotdot + 20)) << 16);
      }
   uint32_t index = 0;
   if (!AddEntry(to_parent, new_name, found.raw, index)) return false;
   RemoveEntry(from_parent, found);
   if (found.IsDirectory() && from_parent != to_parent)
   {
      unsigned char dotdot[32];
      if (ReadDirSlot(found.Cluster(), 1, dotdot))
      {
         PutLe16(dotdot + 26, to_parent & 0xFFFF);
         PutLe16(dotdot + 20, fat_type_ == 32 ? to_parent >> 16 : 0);
         WriteDirSlot(found.Cluster(), 1, dotdot);
      }
   }
   for (OpenFile* file : files_)
      if (file != nullptr && file->dir == from_parent && file->index == found.index)
      {
         file->dir = to_parent;
         file->index = index;
      }
   return FlushFat();
}

bool FatImageStorage::SetModified(const std::string& path, int64_t modified)
{
   Dir parent = 0;
   Found found;
   bool exists = false;
   std::string name;
   if (read_only_ || !Lookup(path, parent, found, exists, name) || !exists || found.raw[0] == 0) return false;
   Touch(found.raw, modified);
   return WriteDirSlot(parent, found.index, found.raw);
}

bool FatImageStorage::SetFileReadOnly(const std::string& path, bool read_only)
{
   Dir parent = 0;
   Found found;
   bool exists = false;
   std::string name;
   if (read_only_ || !Lookup(path, parent, found, exists, name) || !exists || found.raw[0] == 0) return false;
   found.raw[11] = static_cast<unsigned char>(read_only ? found.raw[11] | ATTR_READ_ONLY : found.raw[11] & ~ATTR_READ_ONLY);
   return WriteDirSlot(parent, found.index, found.raw);
}

uint64_t FatImageStorage::FreeSpace()
{
   if (fat_type_ == 0) return 0;
   uint64_t free = 0;
   for (uint32_t cluster = 2; cluster < nb_clusters_ + 2; cluster++)
      if (FatEntry(cluster) == 0) free++;
   return free * ClusterBytes();
}

uint64_t FatImageStorage::TotalSpace()
{
   return fat_type_ == 0 ? 0 : static_cast<uint64_t>(nb_clusters_) * ClusterBytes();
}

bool FatImageStorage::FileExtent(Handle handle, uint64_t sector, uint64_t& lba, unsigned int& contiguous)
{
   OpenFile* file = File(handle);
   if (file == nullptr) return false;
   uint32_t cluster = ClusterAt(*file, sector * kSector);
   if (cluster == 0) return false;
   const uint32_t in_cluster = static_cast<uint32_t>(sector % sectors_per_cluster_);
   lba = ClusterLba(cluster) + in_cluster;
   uint64_t count = sectors_per_cluster_ - in_cluster;
   for (uint32_t next = FatEntry(cluster); next == cluster + 1 && count < 0xFFFF; next = FatEntry(cluster))
   {
      cluster = next;
      count += sectors_per_cluster_;
   }
   contiguous = static_cast<unsigned int>(std::min<uint64_t>(count, 0xFFFF));
   return true;
}

bool FatImageStorage::WriteSectors(uint64_t first, unsigned int count, const unsigned char* data)
{
   if (!HostImageStorage::WriteSectors(first, count, data)) return false;
   // The boot sector, the MBR or a FAT written by the CPC : read again
   const uint64_t fat_end = volume_ + reserved_sectors_ + static_cast<uint64_t>(nb_fats_) * fat_sectors_;
   if (fat_type_ == 0 || first < fat_end) Mount();
   return true;
}

///////////////////////////////////////////////////
// A new image

bool FatImageStorage::Create(const std::string& file, uint64_t size, bool partition, int wanted)
{
   const uint64_t sectors = size / kSector;
   const uint64_t start = partition ? 2048 : 0;
   if (sectors < start + 64 || sectors > 0xFFFFFFFFull) return false;
   const uint64_t volume = sectors - start;

   // Type and cluster size (FATGEN §3.5 : the count of clusters decides) ; FAT32 from 512 MB
   int type = 16;
   uint32_t per_cluster = 1, reserved = 1, root_entries = 512;
   if (wanted == 32 || (wanted == 0 && size >= 512ull * 1024 * 1024))
   {
      type = 32;
      reserved = 32;
      root_entries = 0;
      per_cluster = size < 512ull << 20 ? 1 : size < 8ull << 30 ? 8 : size < 16ull << 30 ? 16 : 32;
   }
   else if (wanted == 12)
   {
      type = 12;
      root_entries = 224;
      while (volume / per_cluster >= 4085 && per_cluster < 128) per_cluster *= 2;
   }
   else
   {
      while (volume / per_cluster >= 65525 && per_cluster < 128) per_cluster *= 2;
      if (volume / per_cluster < 4085) type = 12;
      while (type == 12 && volume / per_cluster >= 4085 && per_cluster < 128) per_cluster *= 2;
      if (type == 12) root_entries = 224;
   }
   const uint32_t root_sectors = (root_entries * 32 + kSector - 1) / kSector;
   uint32_t fat_sectors = 1;
   for (int pass = 0; pass < 4; pass++)
   {
      const uint64_t clusters = (volume - reserved - 2ull * fat_sectors - root_sectors) / per_cluster;
      fat_sectors = static_cast<uint32_t>(((clusters + 2) * static_cast<uint64_t>(type) / 8 + kSector - 1) / kSector);
   }
   const uint64_t clusters = (volume - reserved - 2ull * fat_sectors - root_sectors) / per_cluster;
   const int real_type = clusters < 4085 ? 12 : clusters < 65525 ? 16 : 32;
   if (real_type != type) return false;

   std::ofstream out(fs::u8path(file), std::ios::binary | std::ios::trunc);
   if (!out) return false;
   auto put = [&out](uint64_t sector, const unsigned char* data) {
      out.seekp(static_cast<std::streamoff>(sector * kSector));
      out.write(reinterpret_cast<const char*>(data), kSector);
   };
   unsigned char sector[kSector] = {};
   put(sectors - 1, sector);   // the size of the image

   if (partition)
   {
      unsigned char mbr[kSector] = {};
      unsigned char* part = mbr + 0x1BE;
      part[1] = 0xFE; part[2] = 0xFF; part[3] = 0xFF;
      part[4] = type == 32 ? 0x0C : type == 16 ? 0x0E : 0x01;
      part[5] = 0xFE; part[6] = 0xFF; part[7] = 0xFF;
      PutLe32(part + 8, static_cast<uint32_t>(start));
      PutLe32(part + 12, static_cast<uint32_t>(volume));
      mbr[510] = 0x55;
      mbr[511] = 0xAA;
      put(0, mbr);
   }

   unsigned char boot[kSector] = {};
   boot[0] = 0xEB; boot[1] = 0x58; boot[2] = 0x90;
   memcpy(boot + 3, "SUGARBOX", 8);
   PutLe16(boot + 11, kSector);
   boot[13] = static_cast<unsigned char>(per_cluster);
   PutLe16(boot + 14, reserved);
   boot[16] = 2;
   PutLe16(boot + 17, root_entries);
   if (volume < 0x10000 && type != 32) PutLe16(boot + 19, static_cast<unsigned int>(volume));
   else PutLe32(boot + 32, static_cast<uint32_t>(volume));
   boot[21] = 0xF8;
   PutLe16(boot + 24, 63);
   PutLe16(boot + 26, 255);
   PutLe32(boot + 28, static_cast<uint32_t>(start));
   const uint32_t serial = static_cast<uint32_t>(std::time(nullptr));
   if (type == 32)
   {
      PutLe32(boot + 36, fat_sectors);
      PutLe32(boot + 44, 2);
      PutLe16(boot + 48, 1);
      PutLe16(boot + 50, 6);
      boot[64] = 0x80; boot[66] = 0x29;
      PutLe32(boot + 67, serial);
      memcpy(boot + 71, "NO NAME    FAT32   ", 19);
   }
   else
   {
      PutLe16(boot + 22, fat_sectors);
      boot[36] = 0x80; boot[38] = 0x29;
      PutLe32(boot + 39, serial);
      memcpy(boot + 43, type == 16 ? "NO NAME    FAT16   " : "NO NAME    FAT12   ", 19);
   }
   boot[510] = 0x55;
   boot[511] = 0xAA;
   put(start, boot);
   if (type == 32)
   {
      unsigned char info[kSector] = {};
      PutLe32(info, 0x41615252);
      PutLe32(info + 484, 0x61417272);
      PutLe32(info + 488, 0xFFFFFFFF);
      PutLe32(info + 492, 0xFFFFFFFF);
      PutLe32(info + 508, 0xAA550000);
      put(start + 1, info);
      put(start + 6, boot);
      put(start + 7, info);
   }

   // The first sector of each FAT : media and end marks (and the root cluster of FAT32) ; the rest is 0
   unsigned char fat[kSector] = {};
   if (type == 12) { fat[0] = 0xF8; fat[1] = 0xFF; fat[2] = 0xFF; }
   else if (type == 16) { PutLe16(fat, 0xFFF8); PutLe16(fat + 2, 0xFFFF); }
   else { PutLe32(fat, 0x0FFFFFF8); PutLe32(fat + 4, 0x0FFFFFFF); PutLe32(fat + 8, 0x0FFFFFFF); }
   const unsigned char blank[kSector] = {};
   for (uint32_t copy = 0; copy < 2; copy++)
      for (uint32_t i = 0; i < fat_sectors; i++) put(start + reserved + copy * fat_sectors + i, i == 0 ? fat : blank);
   // The root directory (fixed, or cluster 2) : zeros
   const uint64_t root = start + reserved + 2ull * fat_sectors;
   for (uint32_t i = 0; i < (type == 32 ? per_cluster : root_sectors); i++) put(root + i, blank);
   return static_cast<bool>(out);
}
