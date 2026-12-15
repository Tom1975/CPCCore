#include "stdafx.h"
#include "DskImage.h"

#include <algorithm>
#include <cstring>
#include <map>

namespace
{
   const char kStandardTag[] = "MV - CPC";
   const char kExtendedTag[] = "EXTENDED CPC DSK File";
   const char kTrackTag[] = "Track-Info";
   constexpr size_t kHeaderSize = 0x100;
   constexpr unsigned int kRecordSize = 128;
   constexpr unsigned int kBlockSize = 1024;
   constexpr unsigned int kRecordsPerBlock = kBlockSize / kRecordSize;
   constexpr unsigned int kRecordsPerExtent = 128;   // 16 blocks of 1 KB : EXM = 0
   constexpr unsigned int kDirectoryEntries = 64;
   constexpr unsigned int kDirectoryBlocks = 2;
}

bool DskImage::Load(const std::vector<unsigned char>& data)
{
   loaded_ = false;
   format_ = Format::None;
   tracks_.clear();
   data_ = data;
   if (data_.size() < kHeaderSize)
      return false;
   const bool extended = std::memcmp(data_.data(), kExtendedTag, sizeof kExtendedTag - 1) == 0;
   if (!extended && std::memcmp(data_.data(), kStandardTag, sizeof kStandardTag - 1) != 0)
      return false;

   const int nb_tracks = data_[0x30];
   const int nb_sides = std::max<int>(1, data_[0x31]);
   const size_t standard_size = data_[0x32] | (data_[0x33] << 8);
   size_t offset = kHeaderSize;
   for (int i = 0; i < nb_tracks * nb_sides; i++)
   {
      // Extended : the size of each track (high byte) at #34, 0 for a track not formatted
      const size_t track_size = extended ? static_cast<size_t>(data_[0x34 + i]) << 8 : standard_size;
      const int side = i % nb_sides;
      Track track;
      if (track_size != 0 && offset + kHeaderSize <= data_.size()
          && std::memcmp(&data_[offset], kTrackTag, sizeof kTrackTag - 1) == 0)
      {
         const unsigned char* info = &data_[offset];
         const size_t size_code_bytes = static_cast<size_t>(kRecordSize) << std::min<int>(info[0x14], 6);
         const int nb_sectors = std::min<int>(info[0x15], 29);
         size_t at = offset + kHeaderSize;
         for (int s = 0; s < nb_sectors; s++)
         {
            const unsigned char* entry = info + 0x18 + 8 * s;
            Sector sector;
            sector.id = entry[2];
            // Extended : the length stored ; standard : the size of the track header (N)
            sector.size = extended ? static_cast<size_t>(entry[6] | (entry[7] << 8)) : size_code_bytes;
            sector.offset = at;
            if (at + sector.size > data_.size())
               break;
            track.sectors.push_back(sector);
            at += sector.size;
         }
      }
      if (side == 0)
         tracks_.push_back(track);
      offset += track_size;
   }
   loaded_ = true;

   // AMSDOS format : the lowest sector ID of track 0
   if (!tracks_.empty() && !tracks_[0].sectors.empty())
   {
      int lowest = 0x100;
      for (const Sector& sector : tracks_[0].sectors) lowest = std::min<int>(lowest, sector.id);
      switch (lowest)
      {
      case 0xC1:
         format_ = Format::Data;
         first_id_ = 0xC1;
         reserved_tracks_ = 0;
         sectors_per_track_ = 9;
         nb_blocks_ = 180;
         break;
      case 0x41:
         format_ = Format::System;
         first_id_ = 0x41;
         reserved_tracks_ = 2;
         sectors_per_track_ = 9;
         nb_blocks_ = 171;
         break;
      case 0x01:
         format_ = Format::Ibm;
         first_id_ = 0x01;
         reserved_tracks_ = 1;
         sectors_per_track_ = 8;
         nb_blocks_ = 156;
         break;
      default:
         break;
      }
   }
   return true;
}

const DskImage::Sector* DskImage::FindSector(int track, int id) const
{
   if (track < 0 || track >= static_cast<int>(tracks_.size()))
      return nullptr;
   for (const Sector& sector : tracks_[track].sectors)
      if (sector.id == id) return &sector;
   return nullptr;
}

bool DskImage::ReadSector(int track, int id, unsigned char* data) const
{
   const Sector* sector = FindSector(track, id);
   if (sector == nullptr)
      return false;
   const size_t size = std::min<size_t>(sector->size, kSectorSize);
   std::memcpy(data, &data_[sector->offset], size);
   std::memset(data + size, 0, kSectorSize - size);
   return true;
}

bool DskImage::WriteSector(int track, int id, const unsigned char* data, size_t& changed_from, size_t& changed_size)
{
   const Sector* sector = FindSector(track, id);
   if (sector == nullptr)
      return false;
   changed_from = sector->offset;
   changed_size = std::min<size_t>(sector->size, kSectorSize);
   std::memcpy(&data_[changed_from], data, changed_size);
   return true;
}

bool DskImage::ReadRecordSector(unsigned int logical_sector, unsigned char* data) const
{
   return ReadSector(reserved_tracks_ + static_cast<int>(logical_sector / sectors_per_track_),
                     first_id_ + static_cast<int>(logical_sector % sectors_per_track_), data);
}

bool DskImage::ReadDirectory(std::vector<unsigned char>& directory) const
{
   if (format_ == Format::None)
      return false;
   directory.assign(kDirectoryEntries * 32, 0xE5);
   const unsigned int sectors = kDirectoryBlocks * kBlockSize / kSectorSize;
   for (unsigned int s = 0; s < sectors; s++)
      if (!ReadRecordSector(s, &directory[s * kSectorSize])) return false;
   return true;
}

std::vector<DskImage::File> DskImage::Files(int user) const
{
   std::vector<File> files;
   std::vector<unsigned char> directory;
   if (!ReadDirectory(directory))
      return files;
   std::map<std::string, size_t> index;
   for (unsigned int e = 0; e < kDirectoryEntries; e++)
   {
      const unsigned char* entry = &directory[e * 32];
      if (entry[0] != user)
         continue;
      std::string short_name;
      for (int i = 1; i <= 11; i++) short_name += static_cast<char>(entry[i] & 0x7F);
      const unsigned int records = std::min<unsigned int>(entry[15], kRecordsPerExtent);
      auto found = index.find(short_name);
      if (found != index.end())
      {
         files[found->second].size += records * kRecordSize;
         continue;
      }
      File file;
      file.short_name = short_name;
      std::string base = short_name.substr(0, 8), ext = short_name.substr(8, 3);
      base.erase(base.find_last_not_of(' ') + 1);
      ext.erase(ext.find_last_not_of(' ') + 1);
      file.name = ext.empty() ? base : base + "." + ext;
      file.user = user;
      file.read_only = (entry[9] & 0x80) != 0;
      file.system = (entry[10] & 0x80) != 0;
      file.size = records * kRecordSize;
      index[short_name] = files.size();
      files.push_back(file);
   }
   return files;
}

bool DskImage::ReadFile(const std::string& short_name, int user, std::vector<unsigned char>& content) const
{
   content.clear();
   std::vector<unsigned char> directory;
   if (!ReadDirectory(directory))
      return false;
   // The extents of the file, by their number (EX + 32 * S2)
   std::map<unsigned int, const unsigned char*> extents;
   for (unsigned int e = 0; e < kDirectoryEntries; e++)
   {
      const unsigned char* entry = &directory[e * 32];
      if (entry[0] != user)
         continue;
      bool same = true;
      for (int i = 0; i < 11 && same; i++) same = (entry[1 + i] & 0x7F) == static_cast<unsigned char>(short_name[i]);
      if (same)
         extents[(entry[12] & 0x1F) | (entry[14] << 5)] = entry;
   }
   if (extents.empty())
      return false;
   unsigned char sector[kSectorSize];
   for (const auto& extent : extents)
   {
      const unsigned char* entry = extent.second;
      const unsigned int records = std::min<unsigned int>(entry[15], kRecordsPerExtent);
      for (unsigned int r = 0; r < records; r++)
      {
         const unsigned int block = entry[16 + r / kRecordsPerBlock];
         if (block < kDirectoryBlocks || block >= nb_blocks_)
            return !content.empty();
         const unsigned int in_block = r % kRecordsPerBlock;
         const unsigned int logical = block * (kBlockSize / kSectorSize) + in_block / (kSectorSize / kRecordSize);
         if (!ReadRecordSector(logical, sector))
            return !content.empty();
         const unsigned char* record = sector + (in_block % (kSectorSize / kRecordSize)) * kRecordSize;
         content.insert(content.end(), record, record + kRecordSize);
      }
   }
   return true;
}

unsigned int DskImage::FreeKb() const
{
   std::vector<unsigned char> directory;
   if (!ReadDirectory(directory))
      return 0;
   std::vector<bool> used(nb_blocks_, false);
   for (unsigned int b = 0; b < kDirectoryBlocks && b < nb_blocks_; b++) used[b] = true;
   for (unsigned int e = 0; e < kDirectoryEntries; e++)
   {
      const unsigned char* entry = &directory[e * 32];
      if (entry[0] == 0xE5)
         continue;
      for (int i = 16; i < 32; i++)
         if (entry[i] != 0 && entry[i] < nb_blocks_) used[entry[i]] = true;
   }
   return static_cast<unsigned int>(std::count(used.begin(), used.end(), false)) * (kBlockSize / 1024);
}
