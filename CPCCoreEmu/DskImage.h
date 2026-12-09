#pragma once

#include <cstdint>
#include <string>
#include <vector>

// A disc image (.DSK, "MV - CPC" or "EXTENDED CPC DSK File") read as the microcontroller of a card reads it from its
// storage : sectors found by their track and ID, and the AMSDOS file system on them (the M4 Board shows a DSK as a
// directory, M4Board.h). Not the floppy disc controller : no MFM, no timing, side 0 only.
//
// File system : the formats of AMSDOS, told by the lowest sector ID of track 0 (DATA #C1, SYSTEM #41, IBM #01) :
// 512-byte sectors, 1 KB blocks, 64 directory entries in the blocks 0 and 1, block numbers of 8 bits. The other
// formats (ROMDOS, PARADOS 80...) are not read : the image is still seen at the sector level.
class DskImage
{
public:
   static constexpr unsigned int kSectorSize = 512;

   enum class Format
   {
      None,    // sectors only
      Data,    // #C1-#C9, directory on track 0
      System,  // #41-#49, 2 reserved tracks
      Ibm      // #01-#08, 1 reserved track
   };

   struct File
   {
      std::string name;       // "NAME.EXT", trailing spaces removed
      std::string short_name; // "NAME    EXT", 11 characters, attribute bits cleared
      int user = 0;
      bool read_only = false; // bit 7 of the first character of the type
      bool system = false;    // bit 7 of the second one
      uint32_t size = 0;      // records * 128
   };

   // False when 'data' is not a DSK image
   bool Load(const std::vector<unsigned char>& data);
   bool IsLoaded() const { return loaded_; }
   const std::vector<unsigned char>& Data() const { return data_; }
   Format GetFormat() const { return format_; }

   // Sectors : side 0, sector found by its ID on the track ; false when it is not there. A sector shorter than 512
   // bytes is padded with 0 when read, and only its own bytes are written.
   bool ReadSector(int track, int id, unsigned char* data) const;
   // 'changed_from' / 'changed_size' : the bytes of the image written (to write them back to the file)
   bool WriteSector(int track, int id, const unsigned char* data, size_t& changed_from, size_t& changed_size);

   // AMSDOS files of a user, in the order of the directory (deleted entries and extents beyond the first skipped)
   std::vector<File> Files(int user = 0) const;
   // Content of a file : its records, 128 bytes each (an AMSDOS header, when there is one, is part of it). False when
   // the file is not there.
   bool ReadFile(const std::string& short_name, int user, std::vector<unsigned char>& content) const;
   // Free space in KB (blocks not used by any directory entry)
   unsigned int FreeKb() const;

private:
   struct Sector
   {
      unsigned char id = 0;
      size_t offset = 0;   // in data_
      size_t size = 0;
   };
   struct Track
   {
      std::vector<Sector> sectors;
   };

   const Sector* FindSector(int track, int id) const;
   bool ReadRecordSector(unsigned int logical_sector, unsigned char* data) const;
   bool ReadDirectory(std::vector<unsigned char>& directory) const;

   std::vector<unsigned char> data_;
   std::vector<Track> tracks_;   // side 0
   bool loaded_ = false;
   Format format_ = Format::None;
   int first_id_ = 0;
   int reserved_tracks_ = 0;
   int sectors_per_track_ = 9;
   unsigned int nb_blocks_ = 0;
};
