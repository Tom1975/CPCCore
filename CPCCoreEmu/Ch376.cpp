#include "stdafx.h"
#include "Ch376.h"
#include "StateStream.h"

#include <algorithm>
#include <cstring>
#include <ctime>

// PROVISIONAL (RealCpc/README.md "1 bis", P24) : values the datasheets do not give.
// - kIcVersion : GET_IC_VER returns 40H + the firmware version (DS1 §5.1) ; the version of the chips of the Albireo is
//   not known, 43H taken.
// - kOperationUs : time of the commands that end with an interrupt. DS1 gives none (a real SD card takes
//   milliseconds) ; long enough to be seen busy, short enough for the drivers that poll.
// - kChunkMax : bytes a BYTE_READ / BYTE_WRITE round gives at most ("according to the internal buffer status",
//   DS1 §5.27) : the length byte of RD_USB_DATA0 / WR_REQ_DATA allows 255.
// - kFatType : file system type byte of DISK_QUERY (DS1 §5.31 refers to CH376INC.H, not available) : FAT32 = 3.
// - the bits of the status port other than 7 and 4 read 0 ; a data read past the output of a command reads 0 (as
//   before the first command, DS1 §5.5).
// - a command that ends with an interrupt releases INT# when it is written (its own interrupt replaces the one
//   pending) ; no USB_INT_CONNECT when a USB host mode is selected with a key already in.
// - DISK_MOUNT without a medium : USB_INT_DISK_ERR on the SD card, USB_INT_DISCONNECT on the USB port.
// - "." and ".." are enumerated in a subdirectory, as they are entries of a FAT directory.
// - the sector commands in the SD card mode (not supported, DS1 §5.33-5.40) : USB_INT_DISK_ERR ; bytes 1-3 of the
//   SEC_READ / SEC_WRITE result : 0 ; SEC_WRITE does not give more sectors than the free space and the 2048 sectors of
//   the LBA range of a file on a folder ; a physical sector of a folder out of the open file : USB_INT_DISK_ERR ; an
//   image medium without a FAT mounts (the file commands answer ERR_DISK_DISCON on it) ; SEC_WRITE on an image
//   allocates the clusters of the sectors asked (the file length is set by SEC_WRITE 0, DS1 §5.35).
namespace
{
   constexpr unsigned char kIcVersion = 0x43;
   constexpr unsigned int kOperationUs = 100;
   constexpr unsigned int kResetUs = 1000;         // DS1 §5.4 : within 1 ms in the parallel mode
   constexpr unsigned int kDelayUs = 100;          // DS2 §1.8
   constexpr size_t kChunkMax = 255;
   constexpr unsigned char kFatType = 3;
   constexpr size_t kNameMax = 13;                 // DS1 §5.15 : 14 characters with the ending 0
   constexpr unsigned char kVarFileSize = 0x68;    // DS1 §5.7
   constexpr unsigned char kVarDevRate = 0x07;     // GET_DEV_RATE (DS2 §1.2)
   constexpr unsigned char kVarRetry = 0x25;       // SET_RETRY (DS2 §1.4)
   constexpr unsigned char kDevRateLowSpeed = 0x10;
   // USB (P26, see Ch376.h)
   constexpr unsigned int kTransactionUs = 100;
   constexpr unsigned int kFrameUs = 1000;
   constexpr unsigned int kNakLimitMs = 3000;      // SET_RETRY 11xxxxxxb : "for 3 seconds around"
   constexpr size_t kHostBuffer = 64;              // DS2 §1.17 : the control transfer buffer
   constexpr unsigned char kUsbPidSetup = 0x0D;
   constexpr unsigned char kUsbPidOut = 0x01;
   constexpr unsigned char kUsbPidIn = 0x09;
   constexpr unsigned char kUsbPidData0 = 0x03;
   constexpr unsigned char kUsbPidData1 = 0x0B;

   constexpr unsigned char ATTR_READ_ONLY = 0x01;
   constexpr unsigned char ATTR_DIRECTORY = 0x10;
   constexpr unsigned char ATTR_ARCHIVE = 0x20;

   uint32_t Le32(const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24); }
   void PutLe16(unsigned char* p, unsigned int v) { p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; }
   void PutLe32(unsigned char* p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (v >> (8 * i)) & 0xFF; }
   uint32_t Clamp32(uint64_t v) { return v > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<uint32_t>(v); }

   // Characters of a short name (besides A-Z 0-9)
   bool ShortNameChar(unsigned char c)
   {
      if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return true;
      return strchr("!#$%&'()-@^_`{}~", c) != nullptr && c != 0;
   }

   std::string Upper(const std::string& s)
   {
      std::string u = s;
      for (char& c : u) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
      return u;
   }

   // FAT date and time (local time, as a FAT driver writes them)
   void FatDateTime(int64_t seconds, unsigned int& date, unsigned int& time)
   {
      std::time_t t = static_cast<std::time_t>(seconds);
      std::tm local = {};
#ifdef _WIN32
      localtime_s(&local, &t);
#else
      localtime_r(&t, &local);
#endif
      if (local.tm_year < 80)
      {
         date = (1 << 5) | 1;
         time = 0;
         return;
      }
      date = ((local.tm_year - 80) << 9) | ((local.tm_mon + 1) << 5) | local.tm_mday;
      time = (local.tm_hour << 11) | (local.tm_min << 5) | (local.tm_sec / 2);
   }

   int64_t SecondsOf(unsigned int date, unsigned int time)
   {
      std::tm local = {};
      local.tm_year = 80 + ((date >> 9) & 0x7F);
      local.tm_mon = ((date >> 5) & 0x0F) - 1;
      local.tm_mday = date & 0x1F;
      local.tm_hour = (time >> 11) & 0x1F;
      local.tm_min = (time >> 5) & 0x3F;
      local.tm_sec = (time & 0x1F) * 2;
      local.tm_isdst = -1;
      return static_cast<int64_t>(std::mktime(&local));
   }

   // "NAME    EXT" -> "NAME.EXT", as the wildcard of SET_FILE_NAME compares it
   std::string Dotted(const std::string& fat)
   {
      std::string base = fat.substr(0, 8), ext = fat.substr(8, 3);
      while (!base.empty() && base.back() == ' ') base.pop_back();
      while (!ext.empty() && ext.back() == ' ') ext.pop_back();
      return ext.empty() ? base : base + "." + ext;
   }
}

Ch376::Ch376()
{
   HardReset();
}

void Ch376::HardReset()
{
   CloseFile(false);
   ResetFileSystem();
   mode_ = 0;
   command_ = 0;
   command_valid_ = false;
   input_.clear();
   output_.clear();
   output_pos_ = 0;
   int_active_ = false;
   int_status_ = 0;
   busy_us_ = 0;
   pending_int_ = false;
   delay_us_ = 0;
   file_name_.clear();
   buffer_length_ = 0;
   disk_active_ = false;
   usb_address_ = 0;
   retry_ = 0x8F;
   host_data_.clear();
   nak_retry_ = false;
   nak_ms_ = 0;
   frame_us_ = 0;
}

void Ch376::ResetFileSystem()
{
   CloseFile(false);
   mounted_ = false;
   current_dir_.clear();
   enum_entries_.clear();
   enum_next_ = 0;
   dir_info_index_ = -1;
   disk_active_ = false;
}

void Ch376::SetMedium(Medium medium, std::unique_ptr<IHostStorage> storage)
{
   const bool in_use = (Active() == media_[medium].get()) && Active() != nullptr;
   if (in_use)
      ResetFileSystem();
   media_[medium] = std::move(storage);
   // Enabled USB host modes detect a key plugged or unplugged (DS1 §5.9)
   if (medium == kUsb && usb_device_ == nullptr && mode_ >= 5 && mode_ <= 7)
   {
      int_status_ = media_[kUsb] != nullptr ? USB_INT_CONNECT : USB_INT_DISCONNECT;
      int_active_ = true;
   }
}

void Ch376::SetUsbDevice(UsbDevice* device)
{
   if (device == usb_device_)
      return;
   if (UsbMode() && Active() != nullptr)
      ResetFileSystem();
   usb_device_ = device;
   nak_retry_ = false;
   // A device plugged is powered : its default state, as after a reset
   if (device != nullptr)
      device->BusReset();
   if (mode_ >= 5 && mode_ <= 7)
   {
      int_status_ = UsbPresent() ? USB_INT_CONNECT : USB_INT_DISCONNECT;
      int_active_ = true;
   }
}

///////////////////////////////////////////////////
// Parallel port

unsigned char Ch376::ReadStatus() const
{
   return (int_active_ ? 0 : kStatusIntHigh) | (busy_us_ > 0 ? kStatusBusy : 0);
}

void Ch376::WriteCommand(unsigned char command)
{
   // The firmware leaves the NAK retries of an ISSUE_TKN_X for the new command (ABORT_NAK, DS2 §1.11)
   nak_retry_ = false;
   command_ = command;
   command_valid_ = true;
   input_.clear();
   output_.clear();
   output_pos_ = 0;
   if (command == CMD_WR_REQ_DATA)
   {
      // First the length the chip asks for, then that many bytes (DS1 §5.13)
      OutputByte(static_cast<unsigned char>(write_chunk_));
      command_valid_ = write_chunk_ > 0;
      return;
   }
   if (InputLength() == 0)
      Execute();
}

int Ch376::InputLength() const
{
   switch (command_)
   {
   case CMD_SET_BAUDRATE: case CMD_WRITE_VAR8: case CMD_ISSUE_TKN_X: return 2;
   case CMD_SET_ENDP6: case CMD_SET_ENDP7: case CMD_CLR_STALL: case CMD_SET_ADDRESS: case CMD_GET_DESCR:
   case CMD_SET_CONFIG:
      return 1;
   case CMD_SET_USB_SPEED: case CMD_CHECK_EXIST: case CMD_READ_VAR8: case CMD_READ_VAR32: case CMD_SET_USB_ADDR:
   case CMD_SET_USB_MODE: case CMD_FILE_CLOSE: case CMD_DIR_INFO_READ:
      return 1;
   case CMD_WRITE_VAR32: case CMD_DISK_READ: case CMD_DISK_WRITE: return 5;
   case CMD_BYTE_LOCATE: case CMD_SEC_LOCATE: return 4;
   case CMD_SEC_READ: case CMD_SEC_WRITE: return 1;
   case CMD_BYTE_READ: case CMD_BYTE_WRITE: return 2;
   case CMD_SET_FILE_NAME: return -1;
   case CMD_WR_HOST_DATA: return input_.empty() ? 1 : 1 + input_[0];
   case CMD_WR_OFS_DATA: return input_.size() < 2 ? 2 : 2 + input_[1];
   case CMD_WR_REQ_DATA: return static_cast<int>(write_chunk_);
   default: return 0;
   }
}

void Ch376::WriteData(unsigned char data)
{
   if (!command_valid_)
      return;
   if (command_ == CMD_SET_FILE_NAME)
   {
      if (data == 0)
      {
         file_name_.assign(input_.begin(), input_.end());
         if (file_name_.size() > kNameMax) file_name_.resize(kNameMax);
         command_valid_ = false;
      }
      else
      {
         input_.push_back(data);
      }
      return;
   }
   input_.push_back(data);
   if (command_ == CMD_WR_OFS_DATA && input_.size() > 2)
   {
      // Offset and length first, then the bytes into the buffer (DS1 §5.14 : at most 32 bytes)
      const size_t at = input_[0] + input_.size() - 3;
      if (at < kDirEntrySize) buffer_[at] = data;
   }
   if (static_cast<int>(input_.size()) >= InputLength())
      Execute();
}

unsigned char Ch376::ReadData()
{
   if (command_ == CMD_DELAY_100US)
      return delay_us_ > 0 ? 0 : kIcVersion;
   if (output_pos_ < output_.size())
      return output_[output_pos_++];
   return 0;
}

void Ch376::Output(const unsigned char* data, size_t size)
{
   output_.insert(output_.end(), data, data + size);
}

void Ch376::StartOperation(unsigned char status, unsigned int us)
{
   int_active_ = false;
   pending_int_ = true;
   pending_status_ = status;
   busy_us_ = us;
   if (us == 0)
      Tick1us();
}

void Ch376::Tick1us()
{
   if (delay_us_ > 0)
      --delay_us_;
   // Frames of the USB bus : the device counts them, a transaction retried after a NAK is tried again
   if (++frame_us_ >= kFrameUs)
   {
      frame_us_ = 0;
      if (usb_device_ != nullptr && UsbMode())
         usb_device_->Frame();
      if (nak_retry_)
      {
         ++nak_ms_;
         unsigned char status;
         if (Transaction(token_sync_, token_attribute_, status) != UsbDevice::Handshake::Nak)
         {
            nak_retry_ = false;
            StartOperation(status, kTransactionUs);
         }
         else if ((retry_ & 0x40) != 0 && nak_ms_ >= kNakLimitMs)
         {
            nak_retry_ = false;
            StartOperation(USB_INT_FAIL_NAK, 0);
         }
      }
   }
   if (busy_us_ > 0)
      --busy_us_;
   if (busy_us_ == 0 && pending_int_)
   {
      pending_int_ = false;
      int_status_ = pending_status_;
      int_active_ = true;
   }
}

///////////////////////////////////////////////////
// Commands

void Ch376::Execute()
{
   // The input is complete : later data writes are not for this command (but WR_REQ_DATA, WR_HOST_DATA...)
   command_valid_ = false;
   switch (command_)
   {
   case CMD_GET_IC_VER:
      OutputByte(kIcVersion);
      break;
   case CMD_SET_BAUDRATE:
      OutputByte(CMD_RET_SUCCESS);
      break;
   case CMD_RESET_ALL:
      HardReset();
      busy_us_ = kResetUs;
      break;
   case CMD_CHECK_EXIST:
      OutputByte(static_cast<unsigned char>(~input_[0]));
      break;
   case CMD_READ_VAR8:
      if (input_[0] == kVarDevRate)
         OutputByte(usb_device_ != nullptr && usb_device_->LowSpeed() ? kDevRateLowSpeed : 0);
      else if (input_[0] == kVarRetry)
         OutputByte(retry_);
      else
         OutputByte(0);
      break;
   case CMD_WRITE_VAR8:
      if (input_[0] == kVarRetry)
         retry_ = input_[1];
      break;
   case CMD_SET_USB_ADDR:
      usb_address_ = input_[0] & 0x7F;
      break;
   case CMD_ABORT_NAK:
      break;   // WriteCommand ended the retries
   case CMD_ISSUE_TKN_X:
      IssueToken(input_[0], input_[1]);
      break;
   case CMD_SET_ADDRESS:
   case CMD_SET_CONFIG:
   case CMD_CLR_STALL:
   {
      // The standard requests SET_ADDRESS, SET_CONFIGURATION, CLEAR_FEATURE (ENDPOINT_HALT) (USB §9.4)
      unsigned char setup[8] = { 0x00, 0x05, input_[0], 0, 0, 0, 0, 0 };
      if (command_ == CMD_SET_CONFIG) setup[1] = 0x09;
      if (command_ == CMD_CLR_STALL)
      {
         setup[0] = 0x02;
         setup[1] = 0x01;
         setup[2] = 0;
         setup[4] = input_[0];
      }
      std::vector<unsigned char> in;
      unsigned int us = 0;
      const unsigned char status = Control(setup, in, us);
      StartOperation(status, us);
      break;
   }
   case CMD_GET_DESCR:
   {
      unsigned int us = 0;
      const unsigned char status = GetDescriptor(input_[0], us);
      StartOperation(status, us);
      break;
   }
   case CMD_AUTO_SETUP:
   {
      unsigned int us = 0;
      const unsigned char status = AutoSetup(us);
      StartOperation(status, us);
      break;
   }
   case CMD_READ_VAR32:
   {
      unsigned char value[4] = {};
      if (input_[0] == kVarFileSize) PutLe32(value, file_size_);
      Output(value, 4);
      break;
   }
   case CMD_WRITE_VAR32:
      if (input_[0] == kVarFileSize) file_size_ = Le32(&input_[1]);
      break;
   case CMD_DELAY_100US:
      delay_us_ = kDelayUs;
      break;
   case CMD_SET_USB_MODE:
      if (input_[0] <= 7)
      {
         ResetFileSystem();
         mode_ = input_[0];
         // 07H : a reset on the USB bus (DS1 §5.9)
         if (mode_ == 7 && usb_device_ != nullptr)
            usb_device_->BusReset();
         OutputByte(CMD_RET_SUCCESS);
      }
      else
      {
         OutputByte(CMD_RET_ABORT);
      }
      break;
   case CMD_TEST_CONNECT:
      if (usb_device_ != nullptr && UsbMode())
         OutputByte(usb_device_->Address() != 0 ? USB_INT_USB_READY : USB_INT_CONNECT);
      else if (UsbMode() && media_[kUsb] != nullptr)
         OutputByte(mounted_ ? USB_INT_USB_READY : USB_INT_CONNECT);
      else
         OutputByte(USB_INT_DISCONNECT);
      break;
   case CMD_GET_STATUS:
      OutputByte(int_status_);
      int_active_ = false;
      break;
   case CMD_RD_USB_DATA0:
      OutputByte(static_cast<unsigned char>(buffer_length_));
      Output(buffer_, buffer_length_);
      break;
   case CMD_WR_REQ_DATA:
      ByteWriteData();
      break;
   case CMD_WR_HOST_DATA:
      // A block of a physical sector write ; else the transmit buffer of the next SETUP / OUT transaction
      if (disk_active_ && disk_write_)
      {
         const size_t size = std::min<size_t>(input_[0], kBlockSize);
         memcpy(sector_ + disk_block_ * kBlockSize, input_.data() + 1, std::min(size, input_.size() - 1));
      }
      else
      {
         host_data_.assign(input_.begin() + 1, input_.begin() + 1 + std::min<size_t>(input_[0], kHostBuffer));
      }
      break;
   case CMD_WR_OFS_DATA:
      break;
   case CMD_DISK_CONNECT:
      if (mode_ >= 4 && mode_ <= 7)
         StartOperation(UsbPresent() ? USB_INT_SUCCESS : USB_INT_DISCONNECT, kOperationUs);
      else
         StartOperation(USB_INT_DISK_ERR, kOperationUs);
      break;
   case CMD_DISK_MOUNT:
      if (HasFiles() || (Active() != nullptr && Active()->HasSectors()))
      {
         // SCSI INQUIRY data (36 bytes, DS1 §5.17) : direct access, removable
         static const unsigned char kInquiry[36] = { 0x00, 0x80, 0x02, 0x02, 0x1F, 0, 0, 0,
            'S', 'U', 'G', 'A', 'R', 'B', 'O', 'X',
            'H', 'O', 'S', 'T', ' ', 'F', 'O', 'L', 'D', 'E', 'R', ' ', ' ', ' ', ' ', ' ',
            '1', '.', '0', '0' };
         memcpy(buffer_, kInquiry, sizeof kInquiry);
         buffer_length_ = sizeof kInquiry;
         mounted_ = true;
         StartOperation(USB_INT_SUCCESS, kOperationUs);
      }
      else
      {
         buffer_length_ = 0;
         // A device that is not a mass storage is not mounted
         StartOperation(mode_ == 3 || (UsbMode() && usb_device_ != nullptr) ? USB_INT_DISK_ERR : USB_INT_DISCONNECT,
                        kOperationUs);
      }
      break;
   case CMD_FILE_OPEN:
      StartOperation(FileOpen(), kOperationUs);
      break;
   case CMD_FILE_ENUM_GO:
      StartOperation(EnumNext(), kOperationUs);
      break;
   case CMD_FILE_CREATE:
      StartOperation(FileCreate(), kOperationUs);
      break;
   case CMD_FILE_ERASE:
      StartOperation(FileErase(), kOperationUs);
      break;
   case CMD_FILE_CLOSE:
      CloseFile(input_[0] != 0);
      StartOperation(HasFiles() ? USB_INT_SUCCESS : ERR_DISK_DISCON, kOperationUs);
      break;
   case CMD_DIR_INFO_READ:
      StartOperation(DirInfoRead(input_[0]), kOperationUs);
      break;
   case CMD_DIR_INFO_SAVE:
      StartOperation(DirInfoSave(), kOperationUs);
      break;
   case CMD_BYTE_LOCATE:
      StartOperation(ByteLocate(Le32(input_.data())), kOperationUs);
      break;
   case CMD_BYTE_READ:
      remaining_ = input_[0] | (input_[1] << 8);
      StartOperation(ByteReadStep(), kOperationUs);
      break;
   case CMD_BYTE_RD_GO:
      StartOperation(ByteReadStep(), kOperationUs);
      break;
   case CMD_BYTE_WRITE:
      remaining_ = input_[0] | (input_[1] << 8);
      if (remaining_ == 0)
      {
         // Length refresh (DS1 §5.29 step 3)
         unsigned char status = ERR_FILE_CLOSE;
         if (open_ == Open::File)
         {
            dir_size_ = file_size_;
            Active()->Resize(handle_, dir_size_);
            status = USB_INT_SUCCESS;
         }
         StartOperation(status, kOperationUs);
      }
      else
      {
         StartOperation(ByteWriteStep(), kOperationUs);
      }
      break;
   case CMD_BYTE_WR_GO:
      StartOperation(ByteWriteStep(), kOperationUs);
      break;
   case CMD_DISK_CAPACITY:
      if (Active() != nullptr && Active()->HasSectors())
      {
         PutLe32(buffer_, Clamp32(Active()->SectorCount()));
         buffer_length_ = 4;
         StartOperation(USB_INT_SUCCESS, kOperationUs);
      }
      else if (HasFiles())
      {
         PutLe32(buffer_, Clamp32(Active()->TotalSpace() / IHostStorage::kSectorSize));
         buffer_length_ = 4;
         StartOperation(USB_INT_SUCCESS, kOperationUs);
      }
      else
      {
         StartOperation(ERR_DISK_DISCON, kOperationUs);
      }
      break;
   case CMD_DISK_QUERY:
      if (HasFiles())
      {
         PutLe32(buffer_, Clamp32(Active()->TotalSpace() / IHostStorage::kSectorSize));
         PutLe32(buffer_ + 4, Clamp32(Active()->FreeSpace() / IHostStorage::kSectorSize));
         buffer_[8] = kFatType;
         buffer_length_ = 9;
         StartOperation(USB_INT_SUCCESS, kOperationUs);
      }
      else
      {
         StartOperation(ERR_DISK_DISCON, kOperationUs);
      }
      break;
   case CMD_DIR_CREATE:
      StartOperation(DirCreate(), kOperationUs);
      break;
   case CMD_SEC_LOCATE:
      StartOperation(SecLocate(Le32(input_.data())), kOperationUs);
      break;
   case CMD_SEC_READ:
      StartOperation(SecRead(input_[0]), kOperationUs);
      break;
   case CMD_SEC_WRITE:
      StartOperation(SecWrite(input_[0]), kOperationUs);
      break;
   case CMD_DISK_READ:
   case CMD_DISK_WRITE:
      disk_lba_ = Le32(input_.data());
      disk_count_ = input_[4];
      disk_block_ = 0;
      StartOperation(DiskStart(command_ == CMD_DISK_WRITE), kOperationUs);
      break;
   case CMD_DISK_RD_GO:
      StartOperation(disk_active_ && !disk_write_ ? DiskReadStep() : USB_INT_DISK_ERR, kOperationUs);
      break;
   case CMD_DISK_WR_GO:
      StartOperation(disk_active_ && disk_write_ ? DiskWriteStep() : USB_INT_DISK_ERR, kOperationUs);
      break;
   default:
      // ENTER_SLEEP, SET_USB_SPEED, SET_ENDP6 / SET_ENDP7 (the toggles ISSUE_TKN_X gives itself), DIRTY_BUFFER
      // and the commands that are not modelled : no answer
      break;
   }
}

///////////////////////////////////////////////////
// USB transactions

unsigned char Ch376::FailStatus(UsbDevice::Handshake handshake)
{
   switch (handshake)
   {
   case UsbDevice::Handshake::Ack: return USB_INT_SUCCESS;
   case UsbDevice::Handshake::Nak: return USB_INT_FAIL_NAK;
   case UsbDevice::Handshake::Stall: return USB_INT_FAIL_STALL;
   default: return USB_INT_FAIL_TIMEOUT;
   }
}

UsbDevice::Handshake Ch376::Transaction(unsigned char sync, unsigned char attribute, unsigned char& status)
{
   if (!UsbMode() || usb_device_ == nullptr)
   {
      // Nothing answers : no device, or a key whose bus protocol is not modelled
      status = UsbPresent() && UsbMode() ? USB_INT_FAIL_TIMEOUT : USB_INT_DISCONNECT;
      return UsbDevice::Handshake::Timeout;
   }
   // Transaction attribute : the PID in the low 4 bits, the endpoint in the high ones ; synchronisation flag : bit 7
   // the toggle expected from an IN, bit 6 the toggle of the packet sent (DS2 §1.20)
   const unsigned char pid = attribute & 0x0F;
   const int endpoint = attribute >> 4;
   UsbDevice::Handshake handshake;
   switch (pid)
   {
   case kUsbPidSetup:
      handshake = usb_device_->Setup(usb_address_, host_data_.data(), host_data_.size());
      break;
   case kUsbPidOut:
      handshake = usb_device_->Out(usb_address_, endpoint, host_data_.data(), host_data_.size(), (sync & 0x40) != 0);
      break;
   case kUsbPidIn:
   {
      std::vector<unsigned char> data;
      bool data1 = false;
      handshake = usb_device_->In(usb_address_, endpoint, data, data1);
      if (handshake == UsbDevice::Handshake::Ack)
      {
         buffer_length_ = std::min(data.size(), kHostBuffer);
         if (buffer_length_ > 0) memcpy(buffer_, data.data(), buffer_length_);
         // A packet with the other toggle is a repeat the host acknowledges : bit 4 low and its PID (DS1 §5.10)
         const bool expected = (sync & 0x80) != 0;
         status = data1 == expected ? USB_INT_SUCCESS
                                    : static_cast<unsigned char>(0x20 | (data1 ? kUsbPidData1 : kUsbPidData0));
         return handshake;
      }
      break;
   }
   default:
      handshake = UsbDevice::Handshake::Timeout;
      break;
   }
   status = FailStatus(handshake);
   return handshake;
}

void Ch376::IssueToken(unsigned char sync, unsigned char attribute)
{
   unsigned char status;
   const UsbDevice::Handshake handshake = Transaction(sync, attribute, status);
   if (handshake == UsbDevice::Handshake::Nak && (retry_ & 0x80) != 0)
   {
      // Retried at each frame (SET_RETRY bit 7) : no interrupt until the device answers
      token_sync_ = sync;
      token_attribute_ = attribute;
      nak_ms_ = 0;
      int_active_ = false;
      nak_retry_ = true;
      return;
   }
   // A timeout is tried again as many times as SET_RETRY bits 5-0 say
   unsigned int us = kTransactionUs;
   if (handshake == UsbDevice::Handshake::Timeout && usb_device_ != nullptr)
      us += kTransactionUs * (retry_ & 0x3F);
   StartOperation(status, us);
}

unsigned char Ch376::Control(const unsigned char setup[8], std::vector<unsigned char>& in, unsigned int& us)
{
   in.clear();
   if (!UsbMode() || usb_device_ == nullptr)
   {
      us += kTransactionUs;
      return UsbPresent() && UsbMode() ? USB_INT_FAIL_TIMEOUT : USB_INT_DISCONNECT;
   }
   // Setup stage, then the IN data stage, then the status stage (DS2 §2.2)
   us += kTransactionUs;
   UsbDevice::Handshake handshake = usb_device_->Setup(usb_address_, setup, 8);
   if (handshake != UsbDevice::Handshake::Ack)
      return FailStatus(handshake);
   const unsigned int length = setup[6] | (setup[7] << 8);
   std::vector<unsigned char> packet;
   bool data1 = false;
   if ((setup[0] & 0x80) != 0 && length > 0)
   {
      while (true)
      {
         us += kTransactionUs;
         handshake = usb_device_->In(usb_address_, 0, packet, data1);
         if (handshake != UsbDevice::Handshake::Ack)
            return FailStatus(handshake);
         in.insert(in.end(), packet.begin(), packet.end());
         // A short packet or all that was asked ends the data stage (USB §5.5.3)
         if (packet.size() < 8 || in.size() >= length)
            break;
      }
      us += kTransactionUs;
      handshake = usb_device_->Out(usb_address_, 0, nullptr, 0, true);
   }
   else
   {
      us += kTransactionUs;
      handshake = usb_device_->In(usb_address_, 0, packet, data1);
   }
   return FailStatus(handshake);
}

unsigned char Ch376::GetDescriptor(unsigned char type, unsigned int& us)
{
   // DEVICE (1) or CONFIGURATION (2) with its interfaces and endpoints (DS2 §1.17) ; more than the 64 bytes of the
   // buffer : USB_INT_BUF_OVER
   if (type != 1 && type != 2)
      return USB_INT_FAIL_STALL;
   const unsigned char setup[8] = { 0x80, 0x06, 0x00, type, 0x00, 0x00, 0xFF, 0x00 };
   std::vector<unsigned char> in;
   const unsigned char status = Control(setup, in, us);
   buffer_length_ = std::min(in.size(), kHostBuffer);
   if (buffer_length_ > 0) memcpy(buffer_, in.data(), buffer_length_);
   if (status == USB_INT_SUCCESS && in.size() > kHostBuffer)
      return USB_INT_BUF_OVER;
   return status;
}

unsigned char Ch376::AutoSetup(unsigned int& us)
{
   // GET_DESCR, SET_ADDRESS, SET_CONFIGURATION (DS2 §1.19), after a bus reset (P26)
   if (usb_device_ != nullptr && UsbMode())
      usb_device_->BusReset();
   usb_address_ = 0;
   unsigned char status = GetDescriptor(1, us);
   if (status != USB_INT_SUCCESS)
      return status;
   std::vector<unsigned char> in;
   const unsigned char set_address[8] = { 0x00, 0x05, 0x01, 0, 0, 0, 0, 0 };
   status = Control(set_address, in, us);
   if (status != USB_INT_SUCCESS)
      return status;
   usb_address_ = 1;
   status = GetDescriptor(2, us);
   if (status != USB_INT_SUCCESS)
      return status;
   const unsigned char set_config[8] = { 0x00, 0x09, buffer_length_ > 5 ? buffer_[5] : static_cast<unsigned char>(1),
                                         0, 0, 0, 0, 0 };
   return Control(set_config, in, us);
}

///////////////////////////////////////////////////
// File system

IHostStorage* Ch376::Active() const
{
   if (mode_ == 3) return media_[kSdCard].get();
   if (mode_ >= 4 && mode_ <= 7) return usb_device_ != nullptr ? nullptr : media_[kUsb].get();
   return nullptr;
}

bool Ch376::HasFiles() const
{
   const IHostStorage* storage = Active();
   return storage != nullptr && storage->HasFiles();
}

std::string Ch376::HostPath(const std::vector<std::string>& dirs, const std::string& name) const
{
   std::string path;
   for (const std::string& dir : dirs) path += "/" + dir;
   if (!name.empty()) path += "/" + name;
   return path.empty() ? "/" : path;
}

std::string Ch376::ShortName(const std::string& host_name, const std::vector<std::string>& taken)
{
   auto is_taken = [&taken](const std::string& name) {
      return std::find(taken.begin(), taken.end(), name) != taken.end();
   };
   const std::string upper = Upper(host_name);
   const size_t dot = upper.find_last_of('.');
   const std::string base = (dot == std::string::npos) ? upper : upper.substr(0, dot);
   const std::string ext = (dot == std::string::npos) ? std::string() : upper.substr(dot + 1);

   // A valid 8.3 name is its own short name
   bool valid = !base.empty() && base.size() <= 8 && ext.size() <= 3 && (dot == std::string::npos || !ext.empty());
   for (unsigned char c : base) valid = valid && ShortNameChar(c);
   for (unsigned char c : ext) valid = valid && ShortNameChar(c);
   if (valid)
   {
      std::string fat = base + std::string(8 - base.size(), ' ') + ext + std::string(3 - ext.size(), ' ');
      if (!is_taken(fat)) return fat;
   }

   // Else "BASIS~N.EXT" : the valid characters, the others as '_', spaces and dots dropped
   auto clean = [](const std::string& part, size_t max) {
      std::string out;
      for (unsigned char c : part)
      {
         if (c == ' ' || c == '.') continue;
         out += ShortNameChar(c) ? static_cast<char>(c) : '_';
         if (out.size() == max) break;
      }
      return out;
   };
   // A name that starts with a dot keeps the whole name as its base
   const bool leading_dot = (dot == 0);
   std::string basis = clean(leading_dot ? upper : base, 8);
   const std::string short_ext = leading_dot ? std::string() : clean(ext, 3);
   if (basis.empty()) basis = "_";
   for (int n = 1; n < 1000000; n++)
   {
      const std::string tail = "~" + std::to_string(n);
      const std::string head = basis.substr(0, std::min(basis.size(), 8 - tail.size()));
      const std::string name = head + tail;
      std::string fat = name + std::string(8 - name.size(), ' ') + short_ext + std::string(3 - short_ext.size(), ' ');
      if (!is_taken(fat)) return fat;
   }
   return std::string(11, '_');
}

bool Ch376::ListDirectory(const std::vector<std::string>& dirs, std::vector<DirEntry>& entries) const
{
   entries.clear();
   IHostStorage* storage = Active();
   std::vector<IHostStorage::Entry> host;
   if (storage == nullptr || !storage->List(HostPath(dirs), host))
      return false;
   std::vector<std::string> taken;
   if (!dirs.empty())
   {
      for (const char* dot : { ".", ".." })
      {
         DirEntry entry;
         entry.short_name = std::string(dot) + std::string(11 - strlen(dot), ' ');
         entry.info.directory = true;
         entry.dot = true;
         storage->Stat(HostPath(dirs), entry.info);
         entry.info.directory = true;
         entries.push_back(entry);
         taken.push_back(entry.short_name);
      }
   }
   for (const IHostStorage::Entry& info : host)
   {
      DirEntry entry;
      // A medium with a FAT gives the short name it holds ; a folder gets one made as a FAT driver does
      entry.short_name = info.short_name.size() == 11 ? info.short_name : ShortName(info.name, taken);
      entry.host_name = info.name;
      entry.info = info;
      taken.push_back(entry.short_name);
      entries.push_back(entry);
   }
   return true;
}

std::string Ch376::FatName(const std::string& name)
{
   if (name == "." || name == "..")
      return name + std::string(11 - name.size(), ' ');
   const size_t dot = name.find_last_of('.');
   std::string base = (dot == std::string::npos) ? name : name.substr(0, dot);
   std::string ext = (dot == std::string::npos) ? std::string() : name.substr(dot + 1);
   base.resize(8, ' ');
   ext.resize(3, ' ');
   return base + ext;
}

std::string Ch376::HostNameOf(const std::string& fat_name)
{
   return Dotted(fat_name);
}

int Ch376::FindEntry(const std::vector<DirEntry>& entries, const std::string& fat_name) const
{
   for (size_t i = 0; i < entries.size(); i++)
      if (entries[i].short_name == fat_name) return static_cast<int>(i);
   return -1;
}

bool Ch376::SplitFileName(std::vector<std::string>& dirs, std::string& last, bool& root) const
{
   std::string name = file_name_;
   std::replace(name.begin(), name.end(), '\\', '/');
   root = !name.empty() && name[0] == '/';
   dirs = root ? std::vector<std::string>() : current_dir_;
   std::vector<std::string> parts;
   std::string part;
   for (size_t i = 0; i <= name.size(); i++)
   {
      if (i == name.size() || name[i] == '/')
      {
         if (!part.empty()) parts.push_back(part);
         part.clear();
      }
      else
      {
         part += name[i];
      }
   }
   last = parts.empty() ? std::string() : parts.back();
   for (size_t i = 0; i + 1 < parts.size(); i++)
   {
      std::vector<DirEntry> entries;
      if (!ListDirectory(dirs, entries)) return false;
      const int found = FindEntry(entries, FatName(parts[i]));
      if (found < 0 || !entries[found].info.directory) return false;
      if (entries[found].dot)
      {
         if (parts[i] == ".." && !dirs.empty()) dirs.pop_back();
      }
      else
      {
         dirs.push_back(entries[found].host_name);
      }
   }
   return true;
}

void Ch376::CloseFile(bool update_length)
{
   if (open_ == Open::File && handle_ != IHostStorage::kNoHandle && Active() != nullptr)
   {
      IHostStorage* storage = Active();
      if (update_length)
         dir_size_ = file_size_;
      // The directory keeps the length it was given : what was written past it is lost, as on the FAT
      if (storage->Size(handle_) != dir_size_)
         storage->Resize(handle_, dir_size_);
      storage->Close(handle_);
   }
   handle_ = IHostStorage::kNoHandle;
   open_ = Open::None;
   open_name_.clear();
   remaining_ = 0;
   write_chunk_ = 0;
}

unsigned char Ch376::FileOpen()
{
   if (!HasFiles()) return ERR_DISK_DISCON;
   CloseFile(false);
   if (file_name_.empty())
      return USB_INT_SUCCESS;    // file system initialised, nothing opened (DS1 §5.18)
   std::vector<std::string> dirs;
   std::string last;
   bool root = false;
   if (!SplitFileName(dirs, last, root)) return ERR_MISS_FILE;
   if (last.empty())
   {
      // "/" : the root directory
      current_dir_.clear();
      open_ = Open::Directory;
      open_dir_.clear();
      file_size_ = 0xFFFFFFFF;
      return ERR_OPEN_DIR;
   }
   std::vector<DirEntry> entries;
   if (!ListDirectory(dirs, entries)) return ERR_MISS_FILE;

   const size_t star = last.find('*');
   if (star != std::string::npos)
   {
      // Enumeration : each entry whose name starts with what is before '*' (DS1 §5.19)
      enum_entries_ = entries;
      enum_prefix_ = last.substr(0, star);
      enum_next_ = 0;
      current_dir_ = dirs;
      return EnumNext();
   }

   const int found = FindEntry(entries, FatName(last));
   if (found < 0) return ERR_MISS_FILE;
   const DirEntry& entry = entries[found];
   if (entry.info.directory)
   {
      if (entry.dot)
      {
         if (last == ".." && !dirs.empty()) dirs.pop_back();
      }
      else
      {
         dirs.push_back(entry.host_name);
      }
      current_dir_ = dirs;
      open_ = Open::Directory;
      open_dir_ = dirs;
      open_index_ = found;
      file_size_ = 0xFFFFFFFF;
      return ERR_OPEN_DIR;
   }

   IHostStorage* storage = Active();
   const std::string path = HostPath(dirs, entry.host_name);
   handle_ = storage->Open(path, IHostStorage::OpenMode::ReadWrite);
   writable_ = handle_ != IHostStorage::kNoHandle;
   if (handle_ == IHostStorage::kNoHandle)
      handle_ = storage->Open(path, IHostStorage::OpenMode::Read);
   if (handle_ == IHostStorage::kNoHandle) return USB_INT_DISK_ERR;
   current_dir_ = dirs;
   open_ = Open::File;
   open_name_ = entry.host_name;
   open_index_ = found;
   pointer_ = 0;
   file_size_ = dir_size_ = Clamp32(storage->Size(handle_));
   return USB_INT_SUCCESS;
}

unsigned char Ch376::EnumNext()
{
   while (enum_next_ < enum_entries_.size())
   {
      const size_t index = enum_next_++;
      const DirEntry& entry = enum_entries_[index];
      if (Dotted(entry.short_name).compare(0, enum_prefix_.size(), enum_prefix_) == 0)
      {
         MakeDirEntry(entry, index, buffer_);
         buffer_length_ = kDirEntrySize;
         return USB_INT_DISK_READ;
      }
   }
   enum_entries_.clear();
   return ERR_MISS_FILE;
}

void Ch376::MakeDirEntry(const DirEntry& entry, size_t index, unsigned char out[kDirEntrySize]) const
{
   memset(out, 0, kDirEntrySize);
   memcpy(out, entry.short_name.data(), 11);
   unsigned char attr = entry.info.directory ? ATTR_DIRECTORY : ATTR_ARCHIVE;
   if (entry.info.read_only && !entry.info.directory) attr |= ATTR_READ_ONLY;
   out[0x0B] = attr;
   unsigned int date = 0, time = 0;
   FatDateTime(entry.info.modified, date, time);
   PutLe16(out + 0x0E, time);       // DIR_CrtTime
   PutLe16(out + 0x10, date);       // DIR_CrtDate
   PutLe16(out + 0x12, date);       // DIR_LstAccDate
   PutLe16(out + 0x16, time);       // DIR_WrtTime
   PutLe16(out + 0x18, date);       // DIR_WrtDate
   // A cluster number of its own for each entry that has data (not a real cluster : there is no FAT behind)
   uint32_t size = entry.info.directory ? 0 : Clamp32(entry.info.size);
   if (open_ == Open::File && !entry.dot && entry.host_name == open_name_ && index == open_index_)
      size = dir_size_;
   const uint32_t cluster = (entry.dot || (size == 0 && !entry.info.directory)) ? 0 : static_cast<uint32_t>(3 + index);
   PutLe16(out + 0x14, cluster >> 16);
   PutLe16(out + 0x1A, cluster & 0xFFFF);
   PutLe32(out + 0x1C, size);
}

unsigned char Ch376::FileCreate()
{
   if (!HasFiles()) return ERR_DISK_DISCON;
   CloseFile(false);
   std::vector<std::string> dirs;
   std::string last;
   bool root = false;
   if (!SplitFileName(dirs, last, root) || last.empty() || last.find('*') != std::string::npos) return ERR_MISS_FILE;
   std::vector<DirEntry> entries;
   if (!ListDirectory(dirs, entries)) return ERR_MISS_FILE;
   IHostStorage* storage = Active();
   if (storage->IsReadOnly()) return USB_INT_DISK_ERR;
   const int found = FindEntry(entries, FatName(last));
   if (found >= 0 && entries[found].info.directory) return ERR_FOUND_NAME;
   // An existing file is deleted first (DS1 §5.20) : the new one takes its host name
   const std::string host_name = (found >= 0) ? entries[found].host_name : HostNameOf(FatName(last));
   const std::string path = HostPath(dirs, host_name);
   if (found >= 0 && !storage->Remove(path)) return USB_INT_DISK_ERR;
   handle_ = storage->Open(path, IHostStorage::OpenMode::Create);
   if (handle_ == IHostStorage::kNoHandle) return USB_INT_DISK_ERR;
   writable_ = true;
   ListDirectory(dirs, entries);
   for (size_t i = 0; i < entries.size(); i++)
      if (!entries[i].dot && entries[i].host_name == host_name) open_index_ = i;
   current_dir_ = dirs;
   open_ = Open::File;
   open_name_ = host_name;
   pointer_ = 0;
   file_size_ = dir_size_ = 0;
   return USB_INT_SUCCESS;
}

unsigned char Ch376::FileErase()
{
   if (!HasFiles()) return ERR_DISK_DISCON;
   IHostStorage* storage = Active();
   if (storage->IsReadOnly()) return USB_INT_DISK_ERR;
   if (open_ == Open::File)
   {
      // The opened file is deleted (DS1 §5.21)
      const std::string path = HostPath(current_dir_, open_name_);
      storage->Close(handle_);
      handle_ = IHostStorage::kNoHandle;
      open_ = Open::None;
      open_name_.clear();
      return storage->Remove(path) ? USB_INT_SUCCESS : USB_INT_DISK_ERR;
   }
   if (open_ == Open::Directory)
   {
      open_ = Open::None;
      if (open_dir_.empty()) return USB_INT_DISK_ERR;     // not the root
      const std::string path = HostPath(open_dir_);
      current_dir_ = open_dir_;
      current_dir_.pop_back();
      return storage->Remove(path) ? USB_INT_SUCCESS : USB_INT_DISK_ERR;
   }
   std::vector<std::string> dirs;
   std::string last;
   bool root = false;
   if (!SplitFileName(dirs, last, root) || last.empty()) return ERR_MISS_FILE;
   std::vector<DirEntry> entries;
   if (!ListDirectory(dirs, entries)) return ERR_MISS_FILE;
   const int found = FindEntry(entries, FatName(last));
   if (found < 0 || entries[found].dot) return ERR_MISS_FILE;
   return storage->Remove(HostPath(dirs, entries[found].host_name)) ? USB_INT_SUCCESS : USB_INT_DISK_ERR;
}

unsigned char Ch376::DirCreate()
{
   if (!HasFiles()) return ERR_DISK_DISCON;
   CloseFile(false);
   std::vector<std::string> dirs;
   std::string last;
   bool root = false;
   if (!SplitFileName(dirs, last, root) || last.empty() || last.find('*') != std::string::npos) return ERR_MISS_FILE;
   std::vector<DirEntry> entries;
   if (!ListDirectory(dirs, entries)) return ERR_MISS_FILE;
   IHostStorage* storage = Active();
   int found = FindEntry(entries, FatName(last));
   if (found >= 0 && !entries[found].info.directory) return ERR_FOUND_NAME;
   std::string host_name;
   if (found >= 0)
   {
      host_name = entries[found].host_name;
   }
   else
   {
      host_name = HostNameOf(FatName(last));
      if (storage->IsReadOnly() || !storage->MakeDirectory(HostPath(dirs, host_name))) return USB_INT_DISK_ERR;
      ListDirectory(dirs, entries);
      for (size_t i = 0; i < entries.size(); i++)
         if (!entries[i].dot && entries[i].host_name == host_name) found = static_cast<int>(i);
   }
   // Created or existing : opened (DS1 §5.32)
   dirs.push_back(host_name);
   current_dir_ = dirs;
   open_ = Open::Directory;
   open_dir_ = dirs;
   open_index_ = found < 0 ? 0 : found;
   file_size_ = 0xFFFFFFFF;
   return USB_INT_SUCCESS;
}

unsigned char Ch376::DirInfoRead(unsigned char index)
{
   if (!HasFiles()) return ERR_DISK_DISCON;
   if (open_ == Open::None) return ERR_FILE_CLOSE;
   // The directory that holds the opened entry, and its sector of 16 entries (DS1 §5.23)
   std::vector<std::string> dirs = (open_ == Open::File) ? current_dir_ : open_dir_;
   if (open_ == Open::Directory)
   {
      if (dirs.empty())
      {
         // The root has no entry
         memset(buffer_, 0, kDirEntrySize);
         buffer_length_ = kDirEntrySize;
         dir_info_index_ = -1;
         return USB_INT_SUCCESS;
      }
      dirs.pop_back();
   }
   std::vector<DirEntry> entries;
   if (!ListDirectory(dirs, entries)) return USB_INT_DISK_ERR;
   const size_t entry = (index == 0xFF) ? open_index_ : (open_index_ / 16) * 16 + (index & 0x0F);
   if (entry < entries.size())
      MakeDirEntry(entries[entry], entry, buffer_);
   else
      memset(buffer_, 0, kDirEntrySize);     // free entry
   buffer_length_ = kDirEntrySize;
   dir_info_index_ = entry < entries.size() ? static_cast<int>(entry) : -1;
   return USB_INT_SUCCESS;
}

unsigned char Ch376::DirInfoSave()
{
   if (!HasFiles()) return ERR_DISK_DISCON;
   if (dir_info_index_ < 0 || open_ == Open::None) return USB_INT_SUCCESS;
   IHostStorage* storage = Active();
   std::vector<std::string> dirs = (open_ == Open::File) ? current_dir_ : open_dir_;
   if (open_ == Open::Directory) dirs.pop_back();
   std::vector<DirEntry> entries;
   if (!ListDirectory(dirs, entries) || static_cast<size_t>(dir_info_index_) >= entries.size()) return USB_INT_DISK_ERR;
   const DirEntry entry = entries[dir_info_index_];
   if (entry.dot) return USB_INT_SUCCESS;
   unsigned char before[kDirEntrySize];
   MakeDirEntry(entry, dir_info_index_, before);
   if (storage->IsReadOnly())
      return memcmp(before, buffer_, kDirEntrySize) == 0 ? USB_INT_SUCCESS : USB_INT_DISK_ERR;

   const bool is_open_file = (open_ == Open::File && entry.host_name == open_name_);
   std::string host_name = entry.host_name;

   // DIR_Name : the file is renamed
   const std::string new_fat(reinterpret_cast<const char*>(buffer_), 11);
   if (new_fat != entry.short_name)
   {
      const std::string new_name = HostNameOf(new_fat);
      for (const DirEntry& other : entries)
         if (other.short_name == new_fat) return USB_INT_DISK_ERR;     // two entries cannot have the same host name
      if (is_open_file)
      {
         storage->Close(handle_);
         handle_ = IHostStorage::kNoHandle;
      }
      const bool renamed = storage->Rename(HostPath(dirs, host_name), HostPath(dirs, new_name));
      if (renamed) host_name = new_name;
      if (is_open_file)
      {
         open_name_ = host_name;
         handle_ = storage->Open(HostPath(dirs, host_name), IHostStorage::OpenMode::ReadWrite);
         writable_ = handle_ != IHostStorage::kNoHandle;
         if (handle_ == IHostStorage::kNoHandle)
            handle_ = storage->Open(HostPath(dirs, host_name), IHostStorage::OpenMode::Read);
      }
      if (!renamed) return USB_INT_DISK_ERR;
      if (open_ == Open::Directory)
      {
         open_dir_.back() = host_name;
         current_dir_ = open_dir_;
      }
   }
   const std::string path = HostPath(dirs, host_name);
   // DIR_Attr : the write protection (the other attributes have no place on the host)
   if ((buffer_[0x0B] ^ before[0x0B]) & ATTR_READ_ONLY)
      storage->SetFileReadOnly(path, (buffer_[0x0B] & ATTR_READ_ONLY) != 0);
   // DIR_WrtTime / DIR_WrtDate
   if (memcmp(buffer_ + 0x16, before + 0x16, 4) != 0)
      storage->SetModified(path, SecondsOf(buffer_[0x18] | (buffer_[0x19] << 8), buffer_[0x16] | (buffer_[0x17] << 8)));
   // DIR_FileSize of the opened file
   if (is_open_file && memcmp(buffer_ + 0x1C, before + 0x1C, 4) != 0)
   {
      dir_size_ = Le32(buffer_ + 0x1C);
      storage->Resize(handle_, dir_size_);
   }
   return USB_INT_SUCCESS;
}

uint32_t Ch376::Lba(uint64_t position) const
{
   // An image with its FAT : the sector of the medium that holds the position
   IHostStorage* storage = Active();
   uint64_t lba = 0;
   unsigned int contiguous = 0;
   if (OnImage() && storage->FileExtent(handle_, position / IHostStorage::kSectorSize, lba, contiguous))
      return static_cast<uint32_t>(lba);
   // A folder : a sector number of its own for each entry (there is no FAT behind) : 2048 sectors per entry from
   // sector 4096
   return static_cast<uint32_t>(0x1000 + open_index_ * 0x800 + position / IHostStorage::kSectorSize);
}

bool Ch376::OnImage() const
{
   IHostStorage* storage = Active();
   return storage != nullptr && storage->HasSectors() && storage->HasFiles() && open_ == Open::File;
}

unsigned int Ch376::Contiguous(uint64_t position) const
{
   // Sectors of the file that follow 'position' without a break on the medium (a folder : no limit)
   uint64_t lba = 0;
   unsigned int contiguous = 0;
   if (OnImage() && Active()->FileExtent(handle_, position / IHostStorage::kSectorSize, lba, contiguous))
      return contiguous;
   return OnImage() ? 0 : 0xFFFF;
}

unsigned char Ch376::ByteLocate(uint32_t offset)
{
   if (!HasFiles()) return ERR_DISK_DISCON;
   if (open_ != Open::File) return ERR_FILE_CLOSE;
   pointer_ = std::min<uint64_t>(offset, file_size_);
   // LBA of the pointer, 0FFFFFFFFH at the end of the file (DS1 §5.25)
   PutLe32(buffer_, pointer_ >= file_size_ ? 0xFFFFFFFFu : Lba(pointer_));
   buffer_length_ = 4;
   return USB_INT_SUCCESS;
}

unsigned char Ch376::ByteReadStep()
{
   if (!HasFiles()) return ERR_DISK_DISCON;
   if (open_ != Open::File) return ERR_FILE_CLOSE;
   buffer_length_ = 0;
   if (remaining_ == 0 || pointer_ >= file_size_)
      return USB_INT_SUCCESS;
   const size_t chunk = static_cast<size_t>(std::min<uint64_t>({ remaining_, file_size_ - pointer_, kChunkMax }));
   IHostStorage* storage = Active();
   memset(buffer_, 0, chunk);
   if (storage->Seek(handle_, pointer_))
      storage->Read(handle_, buffer_, static_cast<int>(chunk));   // past the end of the host file : zeros
   pointer_ += chunk;
   remaining_ -= static_cast<uint32_t>(chunk);
   buffer_length_ = chunk;
   return USB_INT_DISK_READ;
}

unsigned char Ch376::ByteWriteStep()
{
   if (!HasFiles()) return ERR_DISK_DISCON;
   if (open_ != Open::File) return ERR_FILE_CLOSE;
   write_chunk_ = 0;
   if (remaining_ == 0)
      return USB_INT_SUCCESS;
   IHostStorage* storage = Active();
   // A FAT driver would write a protected file ; the host does not let it (docs/PERIPHERALS.md, "Albireo")
   if (storage->IsReadOnly() || !writable_) return USB_INT_DISK_ERR;
   const size_t chunk = std::min<size_t>(remaining_, kChunkMax);
   if (storage->FreeSpace() < chunk) return ERR_DISK_FULL;
   write_position_ = pointer_;
   write_chunk_ = chunk;
   pointer_ += chunk;
   remaining_ -= static_cast<uint32_t>(chunk);
   if (pointer_ > file_size_) file_size_ = Clamp32(pointer_);
   return USB_INT_DISK_WRITE;
}

void Ch376::ByteWriteData()
{
   IHostStorage* storage = Active();
   if (storage == nullptr || open_ != Open::File) return;
   // Past the end of the host file (a length cut by FILE_CLOSE 0) : the gap is filled with zeros first
   if (storage->Size(handle_) < write_position_)
      storage->Resize(handle_, write_position_);
   storage->Seek(handle_, write_position_);
   storage->Write(handle_, input_.data(), static_cast<int>(input_.size()));
   write_chunk_ = 0;
}

///////////////////////////////////////////////////
// Sectors

unsigned char Ch376::SecLocate(uint32_t offset)
{
   if (!UsbMode()) return USB_INT_DISK_ERR;
   if (!HasFiles()) return ERR_DISK_DISCON;
   if (open_ != Open::File) return ERR_FILE_CLOSE;
   // 0FFFFFFFFH (or any offset past the end) : the end of the file, to append (DS1 §5.33)
   pointer_ = std::min<uint64_t>(static_cast<uint64_t>(offset) * IHostStorage::kSectorSize, file_size_);
   PutLe32(buffer_, pointer_ >= file_size_ ? 0xFFFFFFFFu : Lba(pointer_));
   buffer_length_ = 4;
   return USB_INT_SUCCESS;
}

unsigned char Ch376::SecRead(unsigned int count)
{
   if (!UsbMode()) return USB_INT_DISK_ERR;
   if (!HasFiles()) return ERR_DISK_DISCON;
   if (open_ != Open::File) return ERR_FILE_CLOSE;
   // Sectors allowed : up to the end of the file (0 : the pointer is at its end) ; the pointer moves past them
   const uint64_t left = pointer_ < file_size_ ? file_size_ - pointer_ : 0;
   // On an image, the sectors that follow on the medium (DS1 §5.36 : the count read continuously from the LBA)
   const unsigned int allowed = static_cast<unsigned int>(std::min<uint64_t>(
      { count, (left + IHostStorage::kSectorSize - 1) / IHostStorage::kSectorSize, Contiguous(pointer_) }));
   memset(buffer_, 0, 8);
   buffer_[0] = static_cast<unsigned char>(allowed);
   PutLe32(buffer_ + 4, Lba(pointer_));
   buffer_length_ = 8;
   pointer_ = std::min<uint64_t>(pointer_ + static_cast<uint64_t>(allowed) * IHostStorage::kSectorSize, file_size_);
   return USB_INT_SUCCESS;
}

unsigned char Ch376::SecWrite(unsigned int count)
{
   if (!UsbMode()) return USB_INT_DISK_ERR;
   if (!HasFiles()) return ERR_DISK_DISCON;
   if (open_ != Open::File) return ERR_FILE_CLOSE;
   IHostStorage* storage = Active();
   memset(buffer_, 0, 8);
   buffer_length_ = 8;
   if (count == 0)
   {
      // Length refresh (DS1 §5.35 step 3)
      dir_size_ = file_size_;
      storage->Resize(handle_, dir_size_);
      return USB_INT_SUCCESS;
   }
   if (storage->IsReadOnly() || !writable_) return USB_INT_DISK_ERR;
   // Sectors allowed : the free space, and the LBA range of the file (a folder : 2048 sectors, Lba). On an image the
   // clusters are allocated now and the sectors that follow on the medium are given.
   const uint64_t first = pointer_ / IHostStorage::kSectorSize;
   unsigned int allowed = 0;
   if (OnImage())
   {
      const uint64_t end = (first + count) * IHostStorage::kSectorSize;
      if (storage->Size(handle_) < end) storage->Resize(handle_, end);
      allowed = static_cast<unsigned int>(std::min<uint64_t>(count, Contiguous(pointer_)));
      const uint64_t held = storage->Size(handle_);
      const uint64_t have = held > pointer_ ? (held - pointer_) / IHostStorage::kSectorSize : 0;
      allowed = static_cast<unsigned int>(std::min<uint64_t>(allowed, have));
   }
   else
   {
      const uint64_t room = first < 0x800 ? 0x800 - first : 0;
      allowed = static_cast<unsigned int>(std::min<uint64_t>({ count, storage->FreeSpace() / IHostStorage::kSectorSize, room }));
   }
   buffer_[0] = static_cast<unsigned char>(allowed);
   PutLe32(buffer_ + 4, Lba(pointer_));
   pointer_ = (first + allowed) * IHostStorage::kSectorSize;
   if (pointer_ > file_size_) file_size_ = Clamp32(pointer_);
   return allowed == 0 ? ERR_DISK_FULL : USB_INT_SUCCESS;
}

unsigned char Ch376::DiskStart(bool write)
{
   disk_active_ = false;
   if (!UsbMode()) return USB_INT_DISK_ERR;
   if (Active() == nullptr) return USB_INT_DISCONNECT;
   disk_write_ = write;
   disk_active_ = disk_count_ > 0;
   if (!disk_active_) return USB_INT_SUCCESS;
   if (write)
   {
      // The first block is asked for (DS1 §5.40 step 2)
      if (Active()->IsReadOnly()) { disk_active_ = false; return USB_INT_DISK_ERR; }
      memset(sector_, 0, sizeof sector_);
      return USB_INT_DISK_WRITE;
   }
   return DiskReadStep();
}

unsigned char Ch376::DiskReadStep()
{
   // A sector read whole at its first block, then given 64 bytes per interrupt
   if (disk_count_ == 0)
   {
      disk_active_ = false;
      buffer_length_ = 0;
      return USB_INT_SUCCESS;
   }
   if (disk_block_ == 0 && !ReadPhysical(disk_lba_, sector_))
   {
      disk_active_ = false;
      return USB_INT_DISK_ERR;
   }
   memcpy(buffer_, sector_ + disk_block_ * kBlockSize, kBlockSize);
   buffer_length_ = kBlockSize;
   if (++disk_block_ == IHostStorage::kSectorSize / kBlockSize)
   {
      disk_block_ = 0;
      ++disk_lba_;
      --disk_count_;
   }
   return USB_INT_DISK_READ;
}

unsigned char Ch376::DiskWriteStep()
{
   // The block given by WR_HOST_DATA is in sector_ : the sector is written once its 8 blocks are there
   if (++disk_block_ == IHostStorage::kSectorSize / kBlockSize)
   {
      if (!WritePhysical(disk_lba_, sector_))
      {
         disk_active_ = false;
         return USB_INT_DISK_ERR;
      }
      disk_block_ = 0;
      ++disk_lba_;
      memset(sector_, 0, sizeof sector_);
      if (--disk_count_ == 0)
      {
         disk_active_ = false;
         return USB_INT_SUCCESS;
      }
   }
   return USB_INT_DISK_WRITE;
}

bool Ch376::ReadPhysical(uint32_t lba, unsigned char* data)
{
   IHostStorage* storage = Active();
   if (storage == nullptr)
      return false;
   if (storage->HasSectors())
      return lba < storage->SectorCount() && storage->ReadSectors(lba, 1, data);
   // A folder : the sectors of the open file (zeros past the end of the host file)
   if (open_ != Open::File || lba < Lba(0) || lba >= Lba(0) + 0x800u)
      return false;
   memset(data, 0, IHostStorage::kSectorSize);
   if (storage->Seek(handle_, static_cast<uint64_t>(lba - Lba(0)) * IHostStorage::kSectorSize))
      storage->Read(handle_, data, IHostStorage::kSectorSize);
   return true;
}

bool Ch376::WritePhysical(uint32_t lba, const unsigned char* data)
{
   IHostStorage* storage = Active();
   if (storage == nullptr || storage->IsReadOnly())
      return false;
   if (storage->HasSectors())
      return lba < storage->SectorCount() && storage->WriteSectors(lba, 1, data);
   if (open_ != Open::File || !writable_ || lba < Lba(0) || lba >= Lba(0) + 0x800u)
      return false;
   const uint64_t position = static_cast<uint64_t>(lba - Lba(0)) * IHostStorage::kSectorSize;
   if (storage->Size(handle_) < position)
      storage->Resize(handle_, position);
   return storage->Seek(handle_, position) && storage->Write(handle_, data, IHostStorage::kSectorSize) == static_cast<int>(IHostStorage::kSectorSize);
}

///////////////////////////////////////////////////
// Saved state

namespace
{
   // 2 : the USB host and the state of the device in the USB port
   constexpr unsigned int kCh376StateVersion = 2;
}

void Ch376::SaveState(std::vector<unsigned char>& out) const
{
   StateWriter state(out);
   state.U8(kCh376StateVersion);
   // Interface
   state.U8(command_);
   state.Bool(command_valid_);
   state.Bytes(input_);
   state.Bytes(output_);
   state.U32(output_pos_);
   state.Bool(int_active_);
   state.U8(int_status_);
   state.U32(busy_us_);
   state.Bool(pending_int_);
   state.U8(pending_status_);
   state.U32(delay_us_);
   // Firmware
   state.U8(mode_);
   state.Bool(mounted_);
   state.Text(file_name_);
   state.Bytes(buffer_, sizeof buffer_);
   state.U32(buffer_length_);
   state.U32(current_dir_.size());
   for (const std::string& dir : current_dir_) state.Text(dir);
   state.U8(static_cast<unsigned int>(open_));
   state.Text(open_name_);
   state.U32(open_dir_.size());
   for (const std::string& dir : open_dir_) state.Text(dir);
   state.Bool(writable_);
   state.U64(pointer_);
   state.U32(file_size_);
   state.U32(dir_size_);
   state.U32(open_index_);
   state.U32(static_cast<uint32_t>(dir_info_index_));
   state.U32(enum_entries_.size());
   for (const DirEntry& entry : enum_entries_)
   {
      state.Text(entry.short_name);
      state.Text(entry.host_name);
      state.Text(entry.info.name);
      state.Bool(entry.info.directory);
      state.U64(entry.info.size);
      state.Bool(entry.info.read_only);
      state.U64(static_cast<uint64_t>(entry.info.modified));
      state.Bool(entry.dot);
   }
   state.Text(enum_prefix_);
   state.U32(enum_next_);
   state.U32(remaining_);
   state.U32(write_chunk_);
   state.U64(write_position_);
   state.Bool(disk_active_);
   state.Bool(disk_write_);
   state.U32(disk_lba_);
   state.U32(disk_count_);
   state.U32(disk_block_);
   state.Bytes(sector_, sizeof sector_);
   // USB host
   state.U8(usb_address_);
   state.U8(retry_);
   state.Bytes(host_data_);
   state.Bool(nak_retry_);
   state.U8(token_sync_);
   state.U8(token_attribute_);
   state.U32(nak_ms_);
   state.U32(frame_us_);
   std::vector<unsigned char> device;
   if (usb_device_ != nullptr)
   {
      StateWriter device_state(device);
      usb_device_->SaveState(device_state);
   }
   state.Bytes(device);
}

bool Ch376::LoadState(const unsigned char* data, size_t size)
{
   StateReader state(data, size);
   const unsigned int version = state.U8();
   if (version != 1 && version != kCh376StateVersion)
      return false;
   Ch376 loaded;
   loaded.command_ = static_cast<unsigned char>(state.U8());
   loaded.command_valid_ = state.Bool();
   loaded.input_ = state.Bytes();
   loaded.output_ = state.Bytes();
   loaded.output_pos_ = static_cast<size_t>(state.U32());
   loaded.int_active_ = state.Bool();
   loaded.int_status_ = static_cast<unsigned char>(state.U8());
   loaded.busy_us_ = static_cast<unsigned int>(state.U32());
   loaded.pending_int_ = state.Bool();
   loaded.pending_status_ = static_cast<unsigned char>(state.U8());
   loaded.delay_us_ = static_cast<unsigned int>(state.U32());
   loaded.mode_ = static_cast<unsigned char>(state.U8());
   loaded.mounted_ = state.Bool();
   loaded.file_name_ = state.Text();
   const std::vector<unsigned char> buffer = state.Bytes();
   loaded.buffer_length_ = static_cast<size_t>(state.U32());
   loaded.current_dir_.resize(static_cast<size_t>(std::min<uint64_t>(state.U32(), 256)));
   for (std::string& dir : loaded.current_dir_) dir = state.Text();
   const unsigned int open = state.U8();
   loaded.open_name_ = state.Text();
   loaded.open_dir_.resize(static_cast<size_t>(std::min<uint64_t>(state.U32(), 256)));
   for (std::string& dir : loaded.open_dir_) dir = state.Text();
   loaded.writable_ = state.Bool();
   loaded.pointer_ = state.U64();
   loaded.file_size_ = static_cast<uint32_t>(state.U32());
   loaded.dir_size_ = static_cast<uint32_t>(state.U32());
   loaded.open_index_ = static_cast<size_t>(state.U32());
   loaded.dir_info_index_ = static_cast<int>(static_cast<int32_t>(state.U32()));
   loaded.enum_entries_.resize(static_cast<size_t>(std::min<uint64_t>(state.U32(), 65536)));
   for (DirEntry& entry : loaded.enum_entries_)
   {
      entry.short_name = state.Text();
      entry.host_name = state.Text();
      entry.info.name = state.Text();
      entry.info.directory = state.Bool();
      entry.info.size = state.U64();
      entry.info.read_only = state.Bool();
      entry.info.modified = static_cast<int64_t>(state.U64());
      entry.dot = state.Bool();
   }
   loaded.enum_prefix_ = state.Text();
   loaded.enum_next_ = static_cast<size_t>(state.U32());
   loaded.remaining_ = static_cast<uint32_t>(state.U32());
   loaded.write_chunk_ = static_cast<size_t>(state.U32());
   loaded.write_position_ = state.U64();
   loaded.disk_active_ = state.Bool();
   loaded.disk_write_ = state.Bool();
   loaded.disk_lba_ = static_cast<uint32_t>(state.U32());
   loaded.disk_count_ = static_cast<unsigned int>(state.U32());
   loaded.disk_block_ = static_cast<unsigned int>(state.U32());
   const std::vector<unsigned char> sector = state.Bytes();
   std::vector<unsigned char> device;
   if (version >= 2)
   {
      loaded.usb_address_ = static_cast<unsigned char>(state.U8() & 0x7F);
      loaded.retry_ = static_cast<unsigned char>(state.U8());
      loaded.host_data_ = state.Bytes();
      loaded.nak_retry_ = state.Bool();
      loaded.token_sync_ = static_cast<unsigned char>(state.U8());
      loaded.token_attribute_ = static_cast<unsigned char>(state.U8());
      loaded.nak_ms_ = static_cast<unsigned int>(state.U32());
      loaded.frame_us_ = static_cast<unsigned int>(state.U32() % kFrameUs);
      device = state.Bytes();
   }
   if (!state.Ok() || loaded.host_data_.size() > kHostBuffer || buffer.size() != sizeof buffer_ || sector.size() != sizeof sector_ || open > 2
       || loaded.buffer_length_ > sizeof buffer_ || loaded.disk_block_ >= IHostStorage::kSectorSize / kBlockSize)
      return false;

   // The file of the current state is closed as at a power cut ; the media stay
   CloseFile(false);
   command_ = loaded.command_;
   command_valid_ = loaded.command_valid_;
   input_ = loaded.input_;
   output_ = loaded.output_;
   output_pos_ = loaded.output_pos_;
   int_active_ = loaded.int_active_;
   int_status_ = loaded.int_status_;
   busy_us_ = loaded.busy_us_;
   pending_int_ = loaded.pending_int_;
   pending_status_ = loaded.pending_status_;
   delay_us_ = loaded.delay_us_;
   mode_ = loaded.mode_;
   mounted_ = loaded.mounted_;
   file_name_ = loaded.file_name_;
   memcpy(buffer_, buffer.data(), sizeof buffer_);
   buffer_length_ = loaded.buffer_length_;
   current_dir_ = loaded.current_dir_;
   open_dir_ = loaded.open_dir_;
   pointer_ = loaded.pointer_;
   file_size_ = loaded.file_size_;
   dir_size_ = loaded.dir_size_;
   open_index_ = loaded.open_index_;
   dir_info_index_ = loaded.dir_info_index_;
   enum_entries_ = loaded.enum_entries_;
   enum_prefix_ = loaded.enum_prefix_;
   enum_next_ = loaded.enum_next_;
   remaining_ = loaded.remaining_;
   write_chunk_ = loaded.write_chunk_;
   write_position_ = loaded.write_position_;
   disk_active_ = loaded.disk_active_;
   disk_write_ = loaded.disk_write_;
   disk_lba_ = loaded.disk_lba_;
   disk_count_ = loaded.disk_count_;
   disk_block_ = loaded.disk_block_;
   memcpy(sector_, sector.data(), sizeof sector_);
   usb_address_ = loaded.usb_address_;
   retry_ = loaded.retry_;
   host_data_ = loaded.host_data_;
   token_sync_ = loaded.token_sync_;
   token_attribute_ = loaded.token_attribute_;
   nak_ms_ = loaded.nak_ms_;
   frame_us_ = loaded.frame_us_;
   // The device in the port now takes the state saved for it ; another one (or none saved) starts from its reset
   nak_retry_ = loaded.nak_retry_ && usb_device_ != nullptr;
   if (usb_device_ != nullptr)
   {
      StateReader device_state(device.data(), device.size());
      if (device.empty() || !usb_device_->LoadState(device_state))
      {
         usb_device_->BusReset();
         nak_retry_ = false;
      }
   }

   // The file open : opened again by its path (gone : closed)
   open_ = static_cast<Open>(open);
   open_name_ = loaded.open_name_;
   writable_ = false;
   if (open_ == Open::File)
   {
      IHostStorage* storage = Active();
      const std::string path = HostPath(current_dir_, open_name_);
      handle_ = storage != nullptr && storage->HasFiles() ? storage->Open(path, IHostStorage::OpenMode::ReadWrite)
                                                          : IHostStorage::kNoHandle;
      writable_ = handle_ != IHostStorage::kNoHandle && loaded.writable_;
      if (handle_ == IHostStorage::kNoHandle && storage != nullptr && storage->HasFiles())
         handle_ = storage->Open(path, IHostStorage::OpenMode::Read);
      if (handle_ == IHostStorage::kNoHandle)
      {
         open_ = Open::None;
         open_name_.clear();
      }
   }
   return true;
}
