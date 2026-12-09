#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "HostStorage.h"
#include "UsbDevice.h"

// WCH CH376 : USB flash disk and SD card file management controller (the chip of the Albireo).
//
// Reference : WCH, "CH376 Datasheet (I)" version 1A and "CH376 Datasheet (II)" version 1 (cited DS1 / DS2 §).
// The CH376 is a microcontroller with its own firmware : what is modelled is its 8-bit parallel interface and what
// the firmware answers on it, the media being folders of the host (IHostStorage, file level).
//
// Parallel interface (DS1 §6.2) : PCS# from the address decoder of the card, A0 selects the port.
// - write, A0 = 1 : a command code ; it ends the exchange of the previous command ;
// - write, A0 = 0 : an input byte of the current command ;
// - read, A0 = 0 : the next output byte of the current command ;
// - read, A0 = 1 : the interface status : bit 7 the INT# latch (low : an interrupt is requested), bit 4 busy (as the
//   BZ pin of the SPI interface).
// A command that "generates an interrupt" (DS1 §5) runs for a while : busy is high, then the firmware stores its
// interrupt status and pulls INT# low. GET_STATUS (DS1 §5.10) reads the status and releases INT#.
//
// Sectors (DS1 §5.33-5.40, "does not support SD card" : USB host modes only) : DISK_READ / DISK_WRITE move 512-byte
// physical sectors in 64-byte blocks, one interrupt per block (USB_INT_DISK_READ / USB_INT_DISK_WRITE), DISK_RD_GO /
// DISK_WR_GO for the next one, USB_INT_SUCCESS at the end. On an image medium (IHostStorage sectors : a key image for
// SymbOS and its own FAT driver) the LBA is the sector of the image ; on a folder there is no FAT behind, the sectors
// are those of the open file, at the LBA that SEC_LOCATE / SEC_READ / SEC_WRITE (and BYTE_LOCATE) give for it.
//
// File system : on an image (FatImageStorage) the FAT of the image, its short names and its sectors. On a folder the
// FAT seen by the CPC is made from the host folder. Each entry gets an 8.3 short name : its own
// name in upper case when it is a valid one, else a "NAME~N.EXT" alias as a FAT driver makes it (docs/PERIPHERALS.md
// in SugarboxV2, "Albireo"). A subdirectory starts with its "." and ".." entries, as on a FAT disk.
//
// USB transactions (DS2 §1.4, §1.11, §1.15-1.20, §2 ; DS1 §5.10 for the failure statuses) : a device of the USB port
// that is not a mass storage (UsbDevice : the mouse of the Albireo) is driven by ISSUE_TKN_X, one transaction to the
// address set by SET_USB_ADDR, and by the control transfers the firmware runs itself (SET_ADDRESS, GET_DESCR,
// SET_CONFIG, CLR_STALL, AUTO_SETUP). WR_HOST_DATA fills the transmit buffer, RD_USB_DATA0 reads what an IN brought.
// The status : USB_INT_SUCCESS, else 2xH with in its low bits the answer of the device (NAK 1010, STALL 1110, timeout
// xx00) or the PID of an IN packet whose toggle is not the one expected (bit 4 low). A NAK is retried as SET_RETRY
// says (default 8FH : for ever, until the device answers or ABORT_NAK).
// PROVISIONAL (RealCpc README, 1 bis, P26) : the datasheets give no time for a transaction nor say how the firmware
// paces its NAK retries : one try at each frame (1 ms), a transaction 100 us. A command written during the retries ends
// them as ABORT_NAK does. Mode 07H resets the device when it is set and the bus then works (DS1 §5.9 says the reset
// lasts until the next mode, but the BASIC driver of the Albireo manual stays in mode 07H) ; AUTO_SETUP resets the bus
// first and gives address 1. A key (IHostStorage) answers the file and sector commands only : a transaction to it
// times out.
class Ch376
{
public:
   // Command codes (DS1 §5 table, DS2 §1 table)
   enum Command : unsigned char
   {
      CMD_GET_IC_VER = 0x01,
      CMD_SET_BAUDRATE = 0x02,
      CMD_ENTER_SLEEP = 0x03,
      CMD_SET_USB_SPEED = 0x04,
      CMD_RESET_ALL = 0x05,
      CMD_CHECK_EXIST = 0x06,
      CMD_READ_VAR8 = 0x0A,         // also GET_DEV_RATE (input 07H)
      CMD_WRITE_VAR8 = 0x0B,        // also SET_SDO_INT (16H), SET_RETRY (25H)
      CMD_READ_VAR32 = 0x0C,        // also GET_FILE_SIZE (input 68H)
      CMD_WRITE_VAR32 = 0x0D,       // also SET_FILE_SIZE (input 68H)
      CMD_DELAY_100US = 0x0F,
      CMD_SET_USB_ADDR = 0x13,
      CMD_SET_ENDP6 = 0x1C,
      CMD_SET_ENDP7 = 0x1D,
      CMD_SET_USB_MODE = 0x15,
      CMD_TEST_CONNECT = 0x16,
      CMD_ABORT_NAK = 0x17,
      CMD_GET_STATUS = 0x22,
      CMD_DIRTY_BUFFER = 0x25,
      CMD_RD_USB_DATA0 = 0x27,
      CMD_WR_HOST_DATA = 0x2C,
      CMD_WR_REQ_DATA = 0x2D,
      CMD_WR_OFS_DATA = 0x2E,
      CMD_SET_FILE_NAME = 0x2F,
      CMD_DISK_CONNECT = 0x30,
      CMD_DISK_MOUNT = 0x31,
      CMD_FILE_OPEN = 0x32,
      CMD_FILE_ENUM_GO = 0x33,
      CMD_FILE_CREATE = 0x34,
      CMD_FILE_ERASE = 0x35,
      CMD_FILE_CLOSE = 0x36,
      CMD_DIR_INFO_READ = 0x37,
      CMD_DIR_INFO_SAVE = 0x38,
      CMD_BYTE_LOCATE = 0x39,
      CMD_BYTE_READ = 0x3A,
      CMD_BYTE_RD_GO = 0x3B,
      CMD_BYTE_WRITE = 0x3C,
      CMD_BYTE_WR_GO = 0x3D,
      CMD_DISK_CAPACITY = 0x3E,
      CMD_DISK_QUERY = 0x3F,
      CMD_DIR_CREATE = 0x40,
      CMD_CLR_STALL = 0x41,
      CMD_SET_ADDRESS = 0x45,
      CMD_GET_DESCR = 0x46,
      CMD_SET_CONFIG = 0x49,
      CMD_SEC_LOCATE = 0x4A,
      CMD_SEC_READ = 0x4B,
      CMD_SEC_WRITE = 0x4C,
      CMD_AUTO_SETUP = 0x4D,
      CMD_ISSUE_TKN_X = 0x4E,
      CMD_DISK_READ = 0x54,
      CMD_DISK_RD_GO = 0x55,
      CMD_DISK_WRITE = 0x56,
      CMD_DISK_WR_GO = 0x57,
   };

   // Direct answers (DS1 §5) and interrupt statuses (DS1 §5.10)
   static constexpr unsigned char CMD_RET_SUCCESS = 0x51;
   static constexpr unsigned char CMD_RET_ABORT = 0x5F;
   static constexpr unsigned char USB_INT_SUCCESS = 0x14;
   static constexpr unsigned char USB_INT_CONNECT = 0x15;
   static constexpr unsigned char USB_INT_DISCONNECT = 0x16;
   static constexpr unsigned char USB_INT_BUF_OVER = 0x17;
   static constexpr unsigned char USB_INT_USB_READY = 0x18;
   static constexpr unsigned char USB_INT_DISK_READ = 0x1D;
   static constexpr unsigned char USB_INT_DISK_WRITE = 0x1E;
   static constexpr unsigned char USB_INT_DISK_ERR = 0x1F;
   // Failure of a USB transaction (DS1 §5.10) : 2xH and the answer of the device
   static constexpr unsigned char USB_INT_FAIL_TIMEOUT = 0x20;
   static constexpr unsigned char USB_INT_FAIL_NAK = 0x2A;
   static constexpr unsigned char USB_INT_FAIL_STALL = 0x2E;
   static constexpr unsigned char ERR_OPEN_DIR = 0x41;
   static constexpr unsigned char ERR_MISS_FILE = 0x42;
   static constexpr unsigned char ERR_FOUND_NAME = 0x43;
   static constexpr unsigned char ERR_DISK_DISCON = 0x82;
   static constexpr unsigned char ERR_DISK_FULL = 0xB1;
   static constexpr unsigned char ERR_FILE_CLOSE = 0xB4;

   // Status port bits (DS1 §6.2)
   static constexpr unsigned char kStatusIntHigh = 0x80;   // INT# : 1 = no interrupt requested
   static constexpr unsigned char kStatusBusy = 0x10;

   // The two media of the Albireo : the microSD slot (SD card host mode 03H) and the USB host port (modes 04H-07H)
   enum Medium
   {
      kSdCard = 0,
      kUsb = 1,
      kNbMedia = 2
   };

   // The 32-byte FAT directory entry (FAT_DIR_INFO ; offsets of the FAT specification, DIR_WrtDate at 18H : DS1 §5.24)
   static constexpr int kDirEntrySize = 32;

   Ch376();

   // Power on and the RSTI pin (DS1 §6.5) : back to the state after reset (USB device mode disabled, files closed)
   void PowerOn() { HardReset(); }
   void HardReset();

   // A medium inserted (nullptr : removed). In an enabled USB host mode, the USB one raises USB_INT_CONNECT /
   // USB_INT_DISCONNECT (DS1 §5.9).
   void SetMedium(Medium medium, std::unique_ptr<IHostStorage> storage);
   IHostStorage* GetMedium(Medium medium) const { return media_[medium].get(); }
   // A device in the USB port in place of the key (nullptr : the key, if any) : not owned. Raises USB_INT_CONNECT /
   // USB_INT_DISCONNECT as SetMedium.
   void SetUsbDevice(UsbDevice* device);
   UsbDevice* GetUsbDevice() const { return usb_device_; }

   // Parallel port
   void WriteCommand(unsigned char command);
   void WriteData(unsigned char data);
   unsigned char ReadData();
   unsigned char ReadStatus() const;
   // INT# pin low
   bool IntActive() const { return int_active_; }
   bool Busy() const { return busy_us_ > 0; }

   // One microsecond of the firmware
   void Tick1us();

   // Saved state (the media are settings : a file open is opened again by its path)
   void SaveState(std::vector<unsigned char>& out) const;
   bool LoadState(const unsigned char* data, size_t size);

   // For tests and the debugger
   unsigned char Mode() const { return mode_; }
   unsigned char InterruptStatus() const { return int_status_; }
   bool RetryingNak() const { return nak_retry_; }
   unsigned char UsbAddress() const { return usb_address_; }

   // The 8.3 short name ("NAME    EXT", 11 characters) a FAT driver gives to 'host_name' in a directory where 'taken'
   // already holds the short names of the entries before it
   static std::string ShortName(const std::string& host_name, const std::vector<std::string>& taken);

private:
   // An entry of a directory, as the CPC sees it
   struct DirEntry
   {
      std::string short_name;          // 11 characters
      std::string host_name;           // "" for "." and ".."
      IHostStorage::Entry info;
      bool dot = false;                // "." or ".."
   };

   enum class Open
   {
      None,
      File,
      Directory
   };

   // Execution of a command once its input is complete
   void Execute();
   // Start of an operation that ends with an interrupt (DS1 §5) : busy now, 'status' with INT# low after 'us'
   void StartOperation(unsigned char status, unsigned int us);
   void Output(const unsigned char* data, size_t size);
   void OutputByte(unsigned char data) { Output(&data, 1); }
   // Number of input bytes the current command waits for (-1 : until a 0 byte, SET_FILE_NAME)
   int InputLength() const;

   IHostStorage* Active() const;
   bool HasFiles() const;
   bool UsbMode() const { return mode_ >= 4 && mode_ <= 7; }
   // Something in the USB port (a key or a device)
   bool UsbPresent() const { return usb_device_ != nullptr || media_[kUsb] != nullptr; }
   void CloseFile(bool update_length);
   void ResetFileSystem();

   // Directories
   std::string HostPath(const std::vector<std::string>& dirs, const std::string& name = std::string()) const;
   bool ListDirectory(const std::vector<std::string>& dirs, std::vector<DirEntry>& entries) const;
   // The 11-character FAT form of a name given by SET_FILE_NAME ("README.TXT" -> "README  TXT")
   static std::string FatName(const std::string& name);
   static std::string HostNameOf(const std::string& fat_name);
   void MakeDirEntry(const DirEntry& entry, size_t index, unsigned char out[kDirEntrySize]) const;
   // Directory of the name set by SET_FILE_NAME and its last name : false when a directory on the way is missing
   bool SplitFileName(std::vector<std::string>& dirs, std::string& last, bool& root) const;
   int FindEntry(const std::vector<DirEntry>& entries, const std::string& fat_name) const;

   // Commands with a file system
   unsigned char FileOpen();
   unsigned char EnumNext();
   unsigned char FileCreate();
   unsigned char FileErase();
   unsigned char DirCreate();
   unsigned char DirInfoRead(unsigned char index);
   unsigned char DirInfoSave();
   unsigned char ByteLocate(uint32_t offset);
   unsigned char ByteReadStep();
   unsigned char ByteWriteStep();
   void ByteWriteData();
   uint32_t Lba(uint64_t position) const;
   // The open file is on an image with its FAT (FatImageStorage) : its sectors are those of the medium
   bool OnImage() const;
   unsigned int Contiguous(uint64_t position) const;

   // USB transactions
   static unsigned char FailStatus(UsbDevice::Handshake handshake);
   // One transaction of ISSUE_TKN_X : its status in 'status'
   UsbDevice::Handshake Transaction(unsigned char sync, unsigned char attribute, unsigned char& status);
   void IssueToken(unsigned char sync, unsigned char attribute);
   // A control transfer of the firmware : its status ; the data of its IN stage in 'in', the time it took added to 'us'
   unsigned char Control(const unsigned char setup[8], std::vector<unsigned char>& in, unsigned int& us);
   unsigned char GetDescriptor(unsigned char type, unsigned int& us);
   unsigned char AutoSetup(unsigned int& us);

   // Sectors
   unsigned char SecLocate(uint32_t offset);
   unsigned char SecRead(unsigned int count);
   unsigned char SecWrite(unsigned int count);
   unsigned char DiskStart(bool write);
   unsigned char DiskReadStep();
   unsigned char DiskWriteStep();
   bool ReadPhysical(uint32_t lba, unsigned char* data);
   bool WritePhysical(uint32_t lba, const unsigned char* data);

   std::unique_ptr<IHostStorage> media_[kNbMedia];
   UsbDevice* usb_device_ = nullptr;

   // Interface
   unsigned char command_ = 0;
   bool command_valid_ = false;
   std::vector<unsigned char> input_;
   std::vector<unsigned char> output_;
   size_t output_pos_ = 0;
   bool int_active_ = false;
   unsigned char int_status_ = 0;
   unsigned int busy_us_ = 0;
   bool pending_int_ = false;
   unsigned char pending_status_ = 0;
   unsigned int delay_us_ = 0;       // DELAY_100US

   // Firmware
   unsigned char mode_ = 0;
   bool mounted_ = false;
   std::string file_name_;                       // SET_FILE_NAME, without its ending 0
   // Internal buffer : what RD_USB_DATA0 reads (data of USB_INT_DISK_READ, results, FAT_DIR_INFO of DIR_INFO_READ,
   // which WR_OFS_DATA changes and DIR_INFO_SAVE writes back)
   unsigned char buffer_[255] = {};
   size_t buffer_length_ = 0;

   // Opened file or directory
   std::vector<std::string> current_dir_;        // host names from the root
   Open open_ = Open::None;
   std::string open_name_;                       // host name in current_dir_ (file), "" for a directory
   std::vector<std::string> open_dir_;           // directory opened (Open::Directory)
   IHostStorage::Handle handle_ = IHostStorage::kNoHandle;
   bool writable_ = false;                       // the host file could be opened for writing
   uint64_t pointer_ = 0;
   uint32_t file_size_ = 0;                      // file length variable (VAR_FILE_SIZE)
   uint32_t dir_size_ = 0;                       // length written in the directory entry
   size_t open_index_ = 0;                       // index of the entry in its directory
   int dir_info_index_ = -1;                     // entry read by DIR_INFO_READ (index in the directory)

   // Enumeration
   std::vector<DirEntry> enum_entries_;
   std::string enum_prefix_;
   size_t enum_next_ = 0;

   // Byte read / write
   uint32_t remaining_ = 0;
   size_t write_chunk_ = 0;
   uint64_t write_position_ = 0;

   // USB host
   unsigned char usb_address_ = 0;               // SET_USB_ADDR
   unsigned char retry_ = 0x8F;                  // SET_RETRY
   std::vector<unsigned char> host_data_;        // WR_HOST_DATA : the transmit buffer
   bool nak_retry_ = false;                      // an ISSUE_TKN_X retried after a NAK
   unsigned char token_sync_ = 0;
   unsigned char token_attribute_ = 0;
   unsigned int nak_ms_ = 0;                     // time of the retries
   unsigned int frame_us_ = 0;                   // position in the frame of 1 ms

   // Physical sector read / write in progress
   static constexpr unsigned int kBlockSize = 64;
   bool disk_active_ = false;
   bool disk_write_ = false;
   uint32_t disk_lba_ = 0;
   unsigned int disk_count_ = 0;     // sectors left, the current one included
   unsigned int disk_block_ = 0;     // 64-byte block of the current sector
   unsigned char sector_[IHostStorage::kSectorSize] = {};
};
