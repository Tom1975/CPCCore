#pragma once

#include "HostStorage.h"

#include <cstdint>
#include <string>
#include <vector>

// A raw image (sd.img, a USB key) with its FAT file system : the sectors of HostImageStorage, and the files of the
// FAT read and written in them, as the firmware of a controller with a file system (CH376, M4 Board) does with a real
// medium.
//
// FAT12, FAT16 and FAT32 (Microsoft "FAT: General Overview of On-Disk Format" 1.03, cited FATGEN §), on the whole
// image (a "superfloppy") or on the first FAT partition of its MBR. Long names (VFAT) are read ; a name that is not a
// valid 8.3 one is written with its long name entries and a "NAME~N.EXT" short name. Dates are local times, as FAT
// stores them. Without a FAT the image keeps its sectors only (HasFiles false).
//
// The FAT is kept in memory and written to every copy at each change ; a sector write by the CPC (the driver of a
// card that runs its own FAT, SymbOS) that touches the boot sector or a FAT reads them again. Directories are read
// from the image at each use.
class FatImageStorage : public HostImageStorage
{
public:
   static constexpr int kMaxOpenFiles = 16;

   explicit FatImageStorage(const std::string& file, bool read_only = false);
   ~FatImageStorage() override { CloseAll(); }

   // A blank image of 'size' bytes with a FAT (FAT12 / FAT16 below 512 MB, FAT32 above, or 'type' 12, 16, 32 when
   // given ; one partition when 'partition'), for tests and the "new image" of the frontends. False when the size does
   // not suit the type.
   static bool Create(const std::string& file, uint64_t size, bool partition = true, int type = 0);

   int FatType() const { return fat_type_; }

   bool HasFiles() const override { return fat_type_ != 0; }
   bool List(const std::string& directory, std::vector<Entry>& entries) override;
   bool Stat(const std::string& path, Entry& entry) override;
   Handle Open(const std::string& path, OpenMode mode) override;
   int Read(Handle handle, unsigned char* data, int size) override;
   int Write(Handle handle, const unsigned char* data, int size) override;
   bool Seek(Handle handle, uint64_t position) override;
   uint64_t Tell(Handle handle) override;
   uint64_t Size(Handle handle) override;
   bool Resize(Handle handle, uint64_t size) override;
   bool Close(Handle handle) override;
   void CloseAll() override;
   bool MakeDirectory(const std::string& path) override;
   bool Remove(const std::string& path) override;
   bool Rename(const std::string& from, const std::string& to) override;
   bool SetModified(const std::string& path, int64_t modified) override;
   bool SetFileReadOnly(const std::string& path, bool read_only) override;
   uint64_t FreeSpace() override;
   uint64_t TotalSpace() override;
   bool FileExtent(Handle handle, uint64_t sector, uint64_t& lba, unsigned int& contiguous) override;

   bool WriteSectors(uint64_t first, unsigned int count, const unsigned char* data) override;

private:
   // A directory : its first cluster, 0 for the fixed root directory of FAT12 / FAT16
   using Dir = uint32_t;

   // An entry found in a directory
   struct Found
   {
      std::string long_name;        // "" without long name entries
      std::string short_name;       // 11 characters
      unsigned char raw[32] = {};
      uint32_t index = 0;           // of the short entry, in 32-byte entries from the start of the directory
      uint32_t first_slot = 0;      // of its first long name entry (index when none)
      std::string Name() const;     // the long name, else "NAME.EXT"
      bool IsDirectory() const { return (raw[11] & 0x10) != 0; }
      uint32_t Cluster() const;
      uint32_t FileSize() const;
   };

   struct OpenFile
   {
      Dir dir = 0;
      uint32_t index = 0;           // of its entry in 'dir'
      uint32_t first_cluster = 0;
      uint64_t size = 0;
      uint64_t position = 0;
      bool writable = false;
      bool append = false;
      // Last cluster reached : its number in the chain and the cluster
      uint32_t cached_number = 0;
      uint32_t cached_cluster = 0;
   };

   // Sectors of the image without the check of WriteSectors
   bool ReadRaw(uint64_t sector, unsigned char* data) { return HostImageStorage::ReadSectors(sector, 1, data); }
   bool WriteRaw(uint64_t sector, const unsigned char* data) { return HostImageStorage::WriteSectors(sector, 1, data); }
   bool Mount();
   bool ReadFat();
   uint32_t FatEntry(uint32_t cluster) const;
   void SetFatEntry(uint32_t cluster, uint32_t value);
   bool FlushFat();
   bool IsEnd(uint32_t value) const;
   uint32_t EndMark() const;
   uint64_t ClusterLba(uint32_t cluster) const;
   uint32_t ClusterBytes() const { return sectors_per_cluster_ * kSectorSize; }
   // A free cluster linked after 'previous' (0 : a new chain), zeroed when 'zero' ; 0 when the medium is full
   uint32_t Allocate(uint32_t previous, bool zero);
   void FreeChain(uint32_t first);

   // Sectors of a directory, in order
   bool DirSectors(Dir dir, std::vector<uint64_t>& sectors) const;
   bool ReadDir(Dir dir, std::vector<Found>& found, std::vector<unsigned char>* raw = nullptr);
   bool WriteDirSlot(Dir dir, uint32_t index, const unsigned char* entry);
   bool ReadDirSlot(Dir dir, uint32_t index, unsigned char* entry);
   // Free run of 'count' slots in 'dir' (the directory grows when needed) : its first index
   bool FreeSlots(Dir dir, uint32_t count, uint32_t& first);
   // The directory and the entry of a path ; 'exists' false (with 'name' its last name) when only the last name is
   // missing. False when a directory on the way is missing.
   bool Lookup(const std::string& path, Dir& parent, Found& found, bool& exists, std::string& name);
   bool FindIn(Dir dir, const std::string& name, Found& found);
   // A new entry 'name' in 'dir' with the 32 bytes of 'model' (its name replaced) : its index
   bool AddEntry(Dir dir, const std::string& name, const unsigned char* model, uint32_t& index);
   bool RemoveEntry(Dir dir, const Found& found);
   std::string MakeShortName(Dir dir, const std::string& name, bool& needs_long);
   void Touch(unsigned char* entry, int64_t when) const;
   Entry MakeEntry(const Found& found) const;
   bool UpdateEntry(OpenFile& file);
   OpenFile* File(Handle handle);
   // Cluster holding the byte 'position' of the file (0 : past its chain)
   uint32_t ClusterAt(OpenFile& file, uint64_t position);
   bool Grow(OpenFile& file, uint64_t size);

   int fat_type_ = 0;               // 12, 16, 32 ; 0 : no FAT
   uint64_t volume_ = 0;            // first sector of the FAT volume
   uint32_t sectors_per_cluster_ = 0;
   uint32_t reserved_sectors_ = 0;
   uint32_t nb_fats_ = 0;
   uint32_t fat_sectors_ = 0;
   uint32_t root_entries_ = 0;      // FAT12 / FAT16
   uint64_t root_sector_ = 0;       // FAT12 / FAT16
   uint32_t root_cluster_ = 0;      // FAT32
   uint64_t data_sector_ = 0;
   uint32_t nb_clusters_ = 0;
   uint32_t fs_info_ = 0;           // FAT32 : sector of FSInfo in the volume, 0 none
   std::vector<unsigned char> fat_;
   std::vector<bool> fat_dirty_;    // per FAT sector
   uint32_t next_free_ = 2;
   bool fs_info_done_ = false;      // FAT32 : the free count of FSInfo marked unknown at the first change
   OpenFile* files_[kMaxOpenFiles] = {};
};
