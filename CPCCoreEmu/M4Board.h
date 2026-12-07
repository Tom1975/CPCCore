#pragma once

#include "IExpansionDevice.h"
#include "HostStorage.h"
#include "DskImage.h"

#include <memory>
#include <string>
#include <vector>

// M4 Board (Duke, www.spinpoint.org) : microSD card and WiFi for the CPC (docs/PERIPHERALS.md in SugarboxV2, "M4 Board").
//
// What the CPC sees (m4info.txt "Developer information", firmware v2.0.8 ; source of the Z80 ROM : github M4Duke/m4rom,
// M4ROM.s) :
// - A 16 KB upper ROM, the "M4 BOARD" ROM, that the card serves from its own RAM at the ROM number of its
//   configuration (setting "RomSlot") : the card compares the ROM select latch (OUT with A13 = 0, "only test IO bit
//   13 for rom selection", changelog) with that number and drives ROMDIS and the data bus on reads of #C000-#FFFF.
// - DATAPORT #FE00 : the bytes of a command, one OUT each : a size byte (the ROMs do not all fill it : the card
//   ignores it), the command low and high bytes (#43xx), the parameters.
// - ACKPORT #FC00 : any OUT ends the command : the microcontroller (an STM32F407, "Cortex M4") runs it and writes
//   its response into the ROM page, in the buffer whose address the ROM holds at #FF02 : size (2 + data), the
//   command, the data. The Z80 reads it with the next instruction.
// - The microcontroller also writes the configuration area (#FF04 -> #F400) with C_CONFIG and the ROM itself with
//   C_ROMWRITE / C_ROMCP : the ROM keeps its variables there, kept across a reset of the CPC (power cycle only).
//
// The microSD card is a host folder (setting "SdCard"), at the file level of FatFs : the commands take names relative
// to the current directory, long names or their 8.3 aliases. The ROM is a file (setting "Rom") ; a M4ROM.BIN at the
// root of the card replaces it at power on, as on the card.
//
// The ROM board of the card (firmware 1.0.3 and later, Extended User Manual "Structure for romslots.bin &
// romconfig.bin") : 32 slots of 16 KB in the flash of the microcontroller, described by /M4/romconfig.bin (a header
// of 8 little endian int32 : number of slots, M4 ROM number, M4 ROM enabled, first ROM number of the slots, lower ROM
// replacement enabled, its slot, 2 reserved ; then per slot an update flag and a 32-character name) and read from
// /M4/romslots.bin (slot n at n * #4000). The card reads them at power on and on C_ROMSUPDATE (|ROMUPD) : flag 1 or 2
// (a new ROM, |ROMUP) : the slot is filled, the flag written back to 1 ; 3 : the slot is emptied, the flag written
// back to 0. When the folder /M4 exists without these files, the card creates them, as at its first start. The same
// latch selects the upper ROMs ; the M4 ROM wins over a slot with its number. The lower ROM of a slot replaces the one
// of the CPC (ROMDIS on #0000-#3FFF while the lower ROM is enabled) ; C_ROMLOW switches it.
//
// A DSK image of the card is a directory (|CD,"GAME.DSK", |CD,".." to leave it) : its AMSDOS files are listed, read
// (not written, as on the card : "DSK files are read only"), and its sectors are read and written by C_READSECTOR /
// C_WRITESECTOR (the BIOS sector calls of the M4 ROM), written back to the image file. C_DSKEXT (|DSKX) copies its
// files to a folder, one per command.
//
// /RESET : the card resets the CPC after C_M4OFF (|M4ROMOFF) and C_ROMSOFF with its reset flag (|ROMSOFF) :
// ExpansionPort::PulseReset.
//
// PROVISIONAL (RealCpc README, P25) : the decoding of #FE00 / #FC00 (A15-A8 only), the response in place before the
// next instruction (no /WAIT), the numbers of the "real mode" file descriptors, the bytes 6-7 of the C_READ2 response,
// the size string of the directory entries and the error texts ; the slots answering at "first ROM number" + slot,
// the user 0 only and the system files hidden in a DSK, the result of C_READSECTOR out of a DSK, the C_DSKEXT
// protocol (result 0 while a file was copied, its name as message ; 255 at the end), C_ROMSOFF data[0] a ROM number
// (255 : none) that stays enabled.
// Not modelled : WiFi and network commands (answered "not available"), NMI / hack menu (C_ROMLOW 2 maps no ROM),
// cartridges (|CTR), the UART of the 1.x cards, DSK formats other than AMSDOS DATA / SYSTEM / IBM.
class M4Board : public IExpansionDevice
{
public:
   static constexpr unsigned int kRomSize = 0x4000;
   static constexpr unsigned short kDataPort = 0xFE00;
   static constexpr unsigned short kAckPort = 0xFC00;

   // Commands (m4info.txt, m4cmds.i)
   enum Command : unsigned short
   {
      C_OPEN = 0x4301,
      C_READ = 0x4302,
      C_WRITE = 0x4303,
      C_CLOSE = 0x4304,
      C_SEEK = 0x4305,
      C_READDIR = 0x4306,
      C_EOF = 0x4307,
      C_CD = 0x4308,
      C_FREE = 0x4309,
      C_FTELL = 0x430A,
      C_READSECTOR = 0x430B,
      C_WRITESECTOR = 0x430C,
      C_ERASEFILE = 0x430E,
      C_RENAME = 0x430F,
      C_MAKEDIR = 0x4310,
      C_FSIZE = 0x4311,
      C_READ2 = 0x4312,
      C_GETPATH = 0x4313,
      C_SDREAD = 0x4314,
      C_SDWRITE = 0x4315,
      C_FSTAT = 0x4316,
      C_ROMSOFF = 0x4318,
      C_WRITE2 = 0x431B,
      C_NMI = 0x431D,
      C_HTTPGET = 0x4320,
      C_SETNETWORK = 0x4321,
      C_M4OFF = 0x4322,
      C_NETSTAT = 0x4323,
      C_TIME = 0x4324,
      C_DIRSETARGS = 0x4325,
      C_VERSION = 0x4326,
      C_UPGRADE = 0x4327,
      C_HTTPGETMEM = 0x4328,
      C_COPYBUF = 0x4329,
      C_COPYFILE = 0x432A,
      C_ROMSUPDATE = 0x432B,
      C_DSKEXT = 0x4330,
      C_WIFIPOW = 0x433C,
      C_ROMLOW = 0x433D,
      C_ROMCP = 0x43FC,
      C_ROMWRITE = 0x43FD,
      C_CONFIG = 0x43FE,
   };

   // Results : the FRESULT codes of FatFs (ff.i), and 20 (a file descriptor already open, end of file for C_READ2)
   enum Result : unsigned char
   {
      FR_OK = 0,
      FR_DISK_ERR = 1,
      FR_NOT_READY = 3,
      FR_NO_FILE = 4,
      FR_NO_PATH = 5,
      FR_INVALID_NAME = 6,
      FR_DENIED = 7,
      FR_EXIST = 8,
      FR_INVALID_OBJECT = 9,
      FR_WRITE_PROTECTED = 10,
      FR_TOO_MANY_OPEN_FILES = 18,
      kAlreadyOpen = 20,
      kEndOfFile = 20,
   };

   // C_OPEN modes (FatFs)
   static constexpr unsigned char FA_READ = 0x01;
   static constexpr unsigned char FA_WRITE = 0x02;
   static constexpr unsigned char FA_CREATE_NEW = 0x04;
   static constexpr unsigned char FA_CREATE_ALWAYS = 0x08;
   static constexpr unsigned char FA_OPEN_ALWAYS = 0x10;
   static constexpr unsigned char FA_REALMODE = 0x80;

   // File descriptors : 1 (read) and 2 (write) as AMSDOS, 3-12 in "real mode"
   static constexpr int kReadFd = 1;
   static constexpr int kWriteFd = 2;
   static constexpr int kFirstRealFd = 3;
   static constexpr int kNbFds = 13;
   // Largest data of one C_READ (the ROM asks 2 KB at most)
   static constexpr unsigned int kMaxRead = 0x800;
   // ROM board of the card
   static constexpr int kNbSlots = 32;
   static constexpr int kRomConfigHeader = 32;
   static constexpr int kRomConfigEntry = 33;

   // The header of /M4/romconfig.bin
   struct RomConfig
   {
      int total_roms = kNbSlots;
      int m4_rom_number = 6;
      bool m4_rom_enabled = true;
      int range_start = 0;
      bool lower_enabled = false;
      int lower_slot = 31;
   };

   M4Board();

   const char* Id() const override { return "m4"; }
   const char* Name() const override { return "M4 Board"; }
   const char* Description() const override
   {
      return "microSD card (a host folder) and ROM of the M4 Board (#FE00 / #FC00) ; needs M4ROM.BIN";
   }
   Category GetCategory() const override { return Category::Storage; }

   int Settings(const Setting** settings) const override;
   std::string GetSetting(const std::string& key) const override;
   bool SetSetting(const std::string& key, const std::string& value) override;
   bool SetFileSetting(const std::string& key, const std::string& path, const unsigned char* data, size_t size) override;
   bool SetStorageSetting(const std::string& key, const std::string& path, std::unique_ptr<IHostStorage> storage) override;
   std::string SettingNote(const std::string& key) const override;

   int IoRanges(const IoRange** ranges) const override;
   void PowerOn() override;
   void Reset() override;
   void IoWrite(unsigned short address, unsigned char data) override;
   bool GetMemoryWindow(int page, MemoryWindow& window) const override;

   // State : the ROM page (variables of the M4 ROM, configuration area), the latch, the switches, the directory, the
   // open files (by their path and position), the flash of the slots
   bool HasState() const override { return true; }
   void SaveState(std::vector<unsigned char>& out) const override;
   bool LoadState(const unsigned char* data, size_t size) override;

   // For tests and the debugger
   const unsigned char* Rom() const { return image_.data(); }
   bool HasRom() const { return has_rom_; }
   bool RomEnabled() const { return rom_enabled_; }
   // ROM number of the M4 ROM : /M4/romconfig.bin when the card has one, else the setting
   int RomSlot() const { return config_.m4_rom_number; }
   const RomConfig& GetRomConfig() const { return config_; }
   bool HasRomConfig() const { return config_from_card_; }
   // Content of a slot of the flash, nullptr when empty
   const unsigned char* SlotRom(int slot) const
   {
      return (slot >= 0 && slot < kNbSlots && !slots_[slot].empty()) ? slots_[slot].data() : nullptr;
   }
   bool InDsk() const { return dsk_.IsLoaded(); }
   std::string CurrentPath() const;
   // Address of the response buffer (the word at #FF02 of the ROM)
   unsigned short ResponseAddress() const { return RomWord(0x3F02); }
   IHostStorage* Card() const { return card_.get(); }
   // A command sent as the ROM does (size byte, command, parameters, then the acknowledge) ; returns the response
   // data (after the size and the command), whole even when the size byte overflows (C_READ, C_FSTAT)
   std::vector<unsigned char> Send(unsigned short command, const std::vector<unsigned char>& parameters);

private:
   struct OpenFile
   {
      IHostStorage::Handle handle = IHostStorage::kNoHandle;
      bool writable = false;
      std::string path;                 // on the card (the DSK image for a file in it)
      // A file of a DSK image : its content, read when opened
      bool in_image = false;
      std::string image_name;           // "NAME    EXT"
      std::vector<unsigned char> data;
      uint64_t position = 0;
      bool IsOpen() const { return in_image || handle != IHostStorage::kNoHandle; }
   };
   struct DirItem
   {
      std::string host_name;
      std::string short_name;   // 11 characters
      IHostStorage::Entry info;
   };

   unsigned short RomWord(unsigned int offset) const { return image_[offset] | (image_[offset + 1] << 8); }
   void LoadImage();
   void SetLatch(unsigned char latch);
   // What the card drives on #C000-#FFFF and #0000-#3FFF now (nullptr : nothing, no ROMDIS)
   const unsigned char* UpperRom() const;
   const unsigned char* LowerRom() const;
   bool Enabled(int rom_number) const { return !roms_off_ || rom_number == roms_off_except_; }
   // Runs 'change', then rebuilds the memory map when what the card drives changed
   template <class F> void Remap(F change);

   // ROM board : /M4/romconfig.bin and /M4/romslots.bin read into the flash
   void LoadRomBoard();

   // The microcontroller
   void Execute();
   void Respond(unsigned short command, const std::vector<unsigned char>& data);
   void CloseAll();

   // Paths : the host names from the root, of 'name' relative to the current directory ("/" : from the root). The
   // last name may be missing ('exists' false ; added to 'parts' when 'may_be_new') ; false when a directory on the
   // way is missing.
   bool Resolve(const std::string& name, bool may_be_new, std::vector<std::string>& parts, bool& exists) const;
   static std::string Join(const std::vector<std::string>& parts);
   bool ListDirectory(const std::vector<std::string>& dir, std::vector<DirItem>& items) const;
   // Directory and pattern of a name with wildcards ("games/*.bas") ; a directory alone gives its whole content
   bool SplitPattern(const std::string& name, std::vector<std::string>& dir, std::string& pattern) const;
   static bool Matches(const DirItem& item, const std::string& pattern);

   // Files : of the card or of the DSK image
   int FileRead(OpenFile& file, unsigned char* data, int size);
   uint64_t FileTell(OpenFile& file);
   uint64_t FileSize(OpenFile& file);
   bool FileSeek(OpenFile& file, uint64_t position);
   void FileClose(OpenFile& file);
   // DSK image : a name of the current directory when it is one (no path) ; its entry, with the AMSDOS types tried
   bool DskLocal(const std::string& name) const;
   bool FindDskFile(const std::string& name, bool try_types, DskImage::File& file) const;
   bool EnterDsk(const std::vector<std::string>& path);
   std::string DskPath() const;
   unsigned char WriteDskSector(int track, int sector, const unsigned char* data);
   void ExtractDsk(const std::string& destination, const std::string& image, std::vector<unsigned char>& out);

   // Commands
   void Open(const std::vector<unsigned char>& in, std::vector<unsigned char>& out);
   void Read(const std::vector<unsigned char>& in, std::vector<unsigned char>& out, bool read2);
   void DirSetArgs(const std::string& args);
   void ReadDir(const std::vector<unsigned char>& in, std::vector<unsigned char>& out);
   unsigned char Erase(const std::string& name, std::string& message);
   unsigned char Rename(const std::string& to, const std::string& from, std::string& message);
   unsigned char MakeDir(const std::string& name, std::string& message);
   unsigned char CopyFile(const std::string& from, const std::string& to, std::string& message);
   void Stat(const std::string& name, std::vector<unsigned char>& out);
   OpenFile* File(int fd);

   // Settings
   std::string card_path_;
   std::string rom_path_;
   std::vector<unsigned char> rom_file_;
   int slot_ = 6;

   // The card
   std::unique_ptr<IHostStorage> card_;
   std::vector<unsigned char> image_;   // the ROM page, in the RAM of the microcontroller
   bool has_rom_ = false;
   bool rom_enabled_ = true;
   unsigned char latch_ = 0;
   std::vector<unsigned char> command_;
   size_t response_length_ = 0;   // data of the last response
   std::vector<std::string> cwd_;
   OpenFile files_[kNbFds];
   std::vector<DirItem> listing_;
   std::string listing_args_;
   size_t listing_index_ = 0;
   bool listing_set_ = false;
   // The DSK image the current directory is (cwd_ : the folder holding it)
   DskImage dsk_;
   std::string dsk_name_;
   // |DSKX in progress : its arguments and the next file
   std::string dskx_args_;
   size_t dskx_index_ = 0;

   // ROM board
   RomConfig config_;
   bool config_from_card_ = false;
   std::vector<unsigned char> slots_[kNbSlots];
   unsigned char lower_map_ = 1;   // C_ROMLOW : 0 the lower ROM of the CPC, 1 the slot (when enabled), 2 hack menu
   bool roms_off_ = false;         // C_ROMSOFF : until the power is cut
   int roms_off_except_ = -1;
};
