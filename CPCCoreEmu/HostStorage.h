#pragma once

#include <cstdint>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

// Storage of the host seen by a device : the SD card of an M4 Board, the USB key or SD card of an Albireo...
// (docs/PERIPHERALS.md in SugarboxV2, "Host storage"). The engine makes it from a setting (IDevice::Setting, types
// Folder and Image) and hands it to the device : a device never opens a host file itself.
//
// Two levels, a medium has one or both :
// - files (HasFiles) : what the cards with a file system in their controller use (CH376, M4). Paths are relative to
//   the root of the medium, separated by '/' ; "" or "/" is the root. A name is found whatever its case, as on FAT.
//   ".." and the names that leave the root are refused.
// - sectors of 512 bytes (HasSectors) : what a card that runs its own file system uses.
// Calls come from the emulation thread, between two instructions : they are synchronous.
class IHostStorage
{
public:
   static constexpr unsigned int kSectorSize = 512;

   struct Entry
   {
      std::string name;          // name on the host
      bool directory = false;
      uint64_t size = 0;
      bool read_only = false;
      int64_t modified = 0;      // seconds since 1970-01-01 UTC
      std::string short_name;    // a medium with a FAT : its 8.3 name, 11 characters ("README  TXT") ; "" otherwise
   };

   enum class OpenMode
   {
      Read,          // existing file, read only
      ReadWrite,     // existing file
      Create,        // new file, or the existing one emptied
      Append         // existing or new file, writes at its end
   };

   using Handle = int;
   static constexpr Handle kNoHandle = -1;

   virtual ~IHostStorage() = default;

   // What the medium is, for the user ("folder D:\cpc", "image sd.img")
   virtual std::string Describe() const = 0;
   // Write protection : every write is refused (the switch of an SD card)
   bool IsReadOnly() const { return read_only_; }
   void SetReadOnly(bool read_only) { read_only_ = read_only; }

   // Files
   virtual bool HasFiles() const { return false; }
   virtual bool List(const std::string& /*directory*/, std::vector<Entry>& /*entries*/) { return false; }
   virtual bool Stat(const std::string& /*path*/, Entry& /*entry*/) { return false; }
   virtual Handle Open(const std::string& /*path*/, OpenMode /*mode*/) { return kNoHandle; }
   // Bytes read or written, -1 on an error
   virtual int Read(Handle /*handle*/, unsigned char* /*data*/, int /*size*/) { return -1; }
   virtual int Write(Handle /*handle*/, const unsigned char* /*data*/, int /*size*/) { return -1; }
   virtual bool Seek(Handle /*handle*/, uint64_t /*position*/) { return false; }
   virtual uint64_t Tell(Handle /*handle*/) { return 0; }
   virtual uint64_t Size(Handle /*handle*/) { return 0; }
   // New size of an open file (cut or extended with zeros) ; the position does not move
   virtual bool Resize(Handle /*handle*/, uint64_t /*size*/) { return false; }
   virtual bool Close(Handle /*handle*/) { return false; }
   virtual void CloseAll() {}
   virtual bool MakeDirectory(const std::string& /*path*/) { return false; }
   // A file, or an empty directory
   virtual bool Remove(const std::string& /*path*/) { return false; }
   virtual bool Rename(const std::string& /*from*/, const std::string& /*to*/) { return false; }
   // Date of the last write (seconds since 1970-01-01 UTC) ; write protection of a file
   virtual bool SetModified(const std::string& /*path*/, int64_t /*modified*/) { return false; }
   virtual bool SetFileReadOnly(const std::string& /*path*/, bool /*read_only*/) { return false; }
   virtual uint64_t FreeSpace() { return 0; }
   virtual uint64_t TotalSpace() { return 0; }
   // A medium with both levels : the sector of the medium that holds the sector 'sector' of an open file, and the
   // number of sectors of the file that follow it there (contiguous, itself included). False on a folder.
   virtual bool FileExtent(Handle /*handle*/, uint64_t /*sector*/, uint64_t& /*lba*/, unsigned int& /*contiguous*/)
   {
      return false;
   }

   // Sectors
   virtual bool HasSectors() const { return false; }
   virtual uint64_t SectorCount() { return 0; }
   virtual bool ReadSectors(uint64_t /*first*/, unsigned int /*count*/, unsigned char* /*data*/) { return false; }
   virtual bool WriteSectors(uint64_t /*first*/, unsigned int /*count*/, const unsigned char* /*data*/) { return false; }

protected:
   bool read_only_ = false;
};

// A folder of the host, at the file level. Nothing outside the folder can be reached.
class HostFolderStorage : public IHostStorage
{
public:
   static constexpr int kMaxOpenFiles = 16;

   // False from IsValid when 'folder' is not a directory
   explicit HostFolderStorage(const std::string& folder);
   ~HostFolderStorage() override { CloseAll(); }
   bool IsValid() const { return valid_; }

   std::string Describe() const override;
   bool HasFiles() const override { return true; }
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

   // Host path of a path of the medium : its existing part found whatever the case, the last name kept as given when
   // it does not exist and 'may_be_new'. False when it leaves the folder or a directory on the way is missing.
   bool Resolve(const std::string& path, bool may_be_new, std::string& host_path) const;

protected:
   struct OpenFile
   {
      std::fstream stream;
      std::string host_path;
      bool writable = false;
      bool append = false;
   };
   OpenFile* File(Handle handle);

   std::string root_;     // canonical, UTF-8
   bool valid_ = false;
   std::unique_ptr<OpenFile> files_[kMaxOpenFiles];
};

// A raw image file of the host (sd.img : the sectors one after the other), at the sector level. Opened, not read into
// memory.
class HostImageStorage : public IHostStorage
{
public:
   explicit HostImageStorage(const std::string& file, bool read_only = false);
   bool IsValid() const { return valid_; }

   std::string Describe() const override;
   bool HasSectors() const override { return true; }
   uint64_t SectorCount() override { return sectors_; }
   bool ReadSectors(uint64_t first, unsigned int count, unsigned char* data) override;
   bool WriteSectors(uint64_t first, unsigned int count, const unsigned char* data) override;

protected:
   std::string file_;
   std::fstream stream_;
   uint64_t sectors_ = 0;
   bool valid_ = false;
};
