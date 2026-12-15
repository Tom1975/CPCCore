#include "stdafx.h"
#include "AtaDrive.h"

#include <algorithm>
#include <cstring>

#include "StateStream.h"

namespace
{
   constexpr int kMaxMultiple = 16;
   constexpr uint64_t kMaxLba28 = 0x0FFFFFFF;

   // An ATA string : two characters per word, the first in the high byte, padded with spaces
   void PutString(uint16_t* words, int first, int count, const char* text)
   {
      const size_t length = strlen(text);
      for (int i = 0; i < count * 2; i++)
      {
         const char c = (static_cast<size_t>(i) < length) ? text[i] : ' ';
         uint16_t& word = words[first + i / 2];
         if (i % 2 == 0) word = static_cast<uint16_t>((word & 0x00FF) | (static_cast<uint8_t>(c) << 8));
         else word = static_cast<uint16_t>((word & 0xFF00) | static_cast<uint8_t>(c));
      }
   }
}

void AtaDrive::SetMedium(std::unique_ptr<IHostStorage> medium)
{
   medium_ = (medium != nullptr && medium->HasSectors()) ? std::move(medium) : nullptr;
   DefaultGeometry();
   ResetRegisters();
}

void AtaDrive::DefaultGeometry()
{
   heads_ = 16;
   sectors_ = 63;
   const uint64_t count = medium_ ? medium_->SectorCount() : 0;
   cylinders_ = static_cast<int>(std::min<uint64_t>(count / (16 * 63), 16383));
}

void AtaDrive::ResetRegisters()
{
   // Signature of an ATA device : sector count and number 1, cylinder 0 ; ready
   regs_[kError] = Present() ? 0x01 : 0x00;   // diagnostic : no error
   regs_[kSectorCount] = 1;
   regs_[kSectorNumber] = 1;
   regs_[kCylinderLow] = 0;
   regs_[kCylinderHigh] = 0;
   regs_[kDeviceHead] = static_cast<uint8_t>(regs_[kDeviceHead] & kDev);
   status_ = Present() ? static_cast<uint8_t>(kDrdy | kDsc) : 0;
   transfer_ = Transfer::None;
   position_ = 0;
   remaining_ = 0;
}

void AtaDrive::Reset()
{
   regs_[kDeviceHead] = 0;
   control_ = 0;
   multiple_ = 0;
   DefaultGeometry();
   ResetRegisters();
}

void AtaDrive::WriteDeviceControl(uint8_t data)
{
   // SRST : the devices held in reset while it is high, the signature when it falls
   const bool was_reset = (control_ & kSrst) != 0;
   control_ = data;
   if (data & kSrst)
   {
      status_ = Present() ? kBsy : 0;
      transfer_ = Transfer::None;
   }
   else if (was_reset)
   {
      ResetRegisters();
   }
}

uint8_t AtaDrive::ReadRegister(int reg)
{
   reg &= 7;
   if (reg == kStatus)
      return status_;   // INTRQ not modelled : reading the status has nothing to clear
   return regs_[reg];
}

void AtaDrive::WriteRegister(int reg, uint8_t data)
{
   reg &= 7;
   if (control_ & kSrst)
      return;
   if (reg == kCommand)
   {
      if (Selected() && Present())
         Execute(data);
      return;
   }
   regs_[reg] = data;
}

bool AtaDrive::CurrentAddress(uint64_t& lba) const
{
   if (regs_[kDeviceHead] & kLba)
   {
      lba = (static_cast<uint64_t>(regs_[kDeviceHead] & 0x0F) << 24) | (regs_[kCylinderHigh] << 16)
            | (regs_[kCylinderLow] << 8) | regs_[kSectorNumber];
   }
   else
   {
      const int cylinder = (regs_[kCylinderHigh] << 8) | regs_[kCylinderLow];
      const int head = regs_[kDeviceHead] & 0x0F;
      const int sector = regs_[kSectorNumber];
      if (sector == 0 || sector > sectors_ || head >= heads_)
         return false;
      lba = (static_cast<uint64_t>(cylinder) * heads_ + head) * sectors_ + (sector - 1);
   }
   return lba < medium_->SectorCount();
}

void AtaDrive::SetAddress(uint64_t lba)
{
   if (regs_[kDeviceHead] & kLba)
   {
      regs_[kSectorNumber] = static_cast<uint8_t>(lba);
      regs_[kCylinderLow] = static_cast<uint8_t>(lba >> 8);
      regs_[kCylinderHigh] = static_cast<uint8_t>(lba >> 16);
      regs_[kDeviceHead] = static_cast<uint8_t>((regs_[kDeviceHead] & 0xF0) | ((lba >> 24) & 0x0F));
   }
   else
   {
      const uint64_t track = lba / sectors_;
      const int cylinder = static_cast<int>(track / heads_);
      regs_[kSectorNumber] = static_cast<uint8_t>(lba % sectors_ + 1);
      regs_[kCylinderLow] = static_cast<uint8_t>(cylinder);
      regs_[kCylinderHigh] = static_cast<uint8_t>(cylinder >> 8);
      regs_[kDeviceHead] = static_cast<uint8_t>((regs_[kDeviceHead] & 0xF0) | (track % heads_));
   }
}

void AtaDrive::Abort()
{
   regs_[kError] = kAbrt;
   status_ = static_cast<uint8_t>(kDrdy | kDsc | kErr);
   transfer_ = Transfer::None;
}

void AtaDrive::Execute(uint8_t command)
{
   regs_[kError] = 0;
   status_ = static_cast<uint8_t>(kDrdy | kDsc);
   transfer_ = Transfer::None;
   switch (command)
   {
   case 0xEC:   // IDENTIFY DEVICE
      Identify();
      break;
   case 0x20: case 0x21:   // READ SECTORS
   case 0xC4:              // READ MULTIPLE
      if (command == 0xC4 && multiple_ == 0) { Abort(); break; }
      block_ = (command == 0xC4) ? multiple_ : 1;
      if (!CurrentAddress(lba_)) { regs_[kError] = kIdnf; status_ |= kErr; break; }
      remaining_ = Count();
      StartRead();
      break;
   case 0x30: case 0x31:   // WRITE SECTORS
   case 0xC5:              // WRITE MULTIPLE
      if (command == 0xC5 && multiple_ == 0) { Abort(); break; }
      if (medium_->IsReadOnly()) { Abort(); break; }
      block_ = (command == 0xC5) ? multiple_ : 1;
      if (!CurrentAddress(lba_)) { regs_[kError] = kIdnf; status_ |= kErr; break; }
      remaining_ = Count();
      buffer_.assign(static_cast<size_t>(std::min(block_, remaining_)) * kSectorSize, 0);
      position_ = 0;
      transfer_ = Transfer::Write;
      status_ |= kDrq;
      break;
   case 0x40: case 0x41:   // READ VERIFY SECTORS
   {
      uint64_t lba = 0;
      if (!CurrentAddress(lba) || lba + Count() > medium_->SectorCount()) { regs_[kError] = kIdnf; status_ |= kErr; break; }
      SetAddress(lba + Count() - 1);
      break;
   }
   case 0xC6:   // SET MULTIPLE MODE
      if (regs_[kSectorCount] > kMaxMultiple || (regs_[kSectorCount] & (regs_[kSectorCount] - 1)) != 0)
         Abort();
      else
         multiple_ = regs_[kSectorCount];
      break;
   case 0x91:   // INITIALIZE DEVICE PARAMETERS
      if (regs_[kSectorCount] == 0) { Abort(); break; }
      heads_ = (regs_[kDeviceHead] & 0x0F) + 1;
      sectors_ = regs_[kSectorCount];
      cylinders_ = static_cast<int>(std::min<uint64_t>(medium_->SectorCount() / (static_cast<uint64_t>(heads_) * sectors_), 65535));
      break;
   case 0x90:   // EXECUTE DEVICE DIAGNOSTIC : device 0 passed, no device 1 failure reported
      ResetRegisters();
      regs_[kError] = 0x01;
      break;
   case 0xF8:   // READ NATIVE MAX ADDRESS
      SetAddress(std::min<uint64_t>(medium_->SectorCount(), kMaxLba28 + 1) - 1);
      break;
   case 0xE5: case 0x98:   // CHECK POWER MODE : active
      regs_[kSectorCount] = 0xFF;
      break;
   case 0xEF:   // SET FEATURES (8-bit transfers, caches...) : accepted
   case 0xE7:   // FLUSH CACHE
   case 0xE0: case 0xE1: case 0xE2: case 0xE3: case 0xE6:   // power commands
   case 0x94: case 0x95: case 0x96: case 0x97: case 0x99:
      break;
   default:
      if ((command & 0xF0) == 0x10 || (command & 0xF0) == 0x70)   // RECALIBRATE, SEEK
         break;
      Abort();
      break;
   }
}

void AtaDrive::StartRead()
{
   if (ReadBlock())
   {
      transfer_ = Transfer::Read;
      status_ = static_cast<uint8_t>(kDrdy | kDsc | kDrq);
   }
}

bool AtaDrive::ReadBlock()
{
   const int count = std::min(block_, remaining_);
   buffer_.assign(static_cast<size_t>(count) * kSectorSize, 0);
   position_ = 0;
   if (lba_ + count > medium_->SectorCount() || !medium_->ReadSectors(lba_, static_cast<unsigned int>(count), buffer_.data()))
   {
      SetAddress(std::min<uint64_t>(lba_, medium_->SectorCount() - 1));
      regs_[kError] = kIdnf;
      status_ = static_cast<uint8_t>(kDrdy | kDsc | kErr);
      transfer_ = Transfer::None;
      return false;
   }
   SetAddress(lba_ + count - 1);
   lba_ += count;
   return true;
}

bool AtaDrive::WriteBlock()
{
   const int count = static_cast<int>(buffer_.size() / kSectorSize);
   if (lba_ + count > medium_->SectorCount() || !medium_->WriteSectors(lba_, static_cast<unsigned int>(count), buffer_.data()))
   {
      regs_[kError] = kIdnf;
      status_ = static_cast<uint8_t>(kDrdy | kDsc | kErr);
      transfer_ = Transfer::None;
      return false;
   }
   SetAddress(lba_ + count - 1);
   lba_ += count;
   return true;
}

void AtaDrive::Identify()
{
   uint16_t words[256] = {};
   const uint64_t total = std::min<uint64_t>(medium_->SectorCount(), kMaxLba28 + 1);
   words[0] = 0x0040;                                   // fixed device
   words[1] = static_cast<uint16_t>(cylinders_);
   words[3] = static_cast<uint16_t>(heads_);
   words[6] = static_cast<uint16_t>(sectors_);
   PutString(words, 10, 10, "SUGARBOX0001");           // serial number
   PutString(words, 23, 4, "1.0");                     // firmware revision
   PutString(words, 27, 20, "SUGARBOX ATA DISK");      // model number
   words[47] = static_cast<uint16_t>(0x8000 | kMaxMultiple);
   words[49] = 0x0200;                                  // LBA supported
   words[53] = 0x0001;                                  // words 54-58 valid
   words[54] = static_cast<uint16_t>(cylinders_);
   words[55] = static_cast<uint16_t>(heads_);
   words[56] = static_cast<uint16_t>(sectors_);
   const uint32_t chs = static_cast<uint32_t>(cylinders_) * heads_ * sectors_;
   words[57] = static_cast<uint16_t>(chs);
   words[58] = static_cast<uint16_t>(chs >> 16);
   words[59] = static_cast<uint16_t>(multiple_ ? (0x0100 | multiple_) : 0);
   words[60] = static_cast<uint16_t>(total);
   words[61] = static_cast<uint16_t>(total >> 16);
   buffer_.resize(kSectorSize);
   for (int i = 0; i < 256; i++)
   {
      buffer_[2 * i] = static_cast<uint8_t>(words[i]);
      buffer_[2 * i + 1] = static_cast<uint8_t>(words[i] >> 8);
   }
   position_ = 0;
   remaining_ = 1;
   block_ = 1;
   transfer_ = Transfer::Read;
   status_ = static_cast<uint8_t>(kDrdy | kDsc | kDrq);
}

uint16_t AtaDrive::ReadData()
{
   if (transfer_ != Transfer::Read || position_ + 1 >= static_cast<int>(buffer_.size()))
      return 0xFFFF;
   const uint16_t word = static_cast<uint16_t>(buffer_[position_] | (buffer_[position_ + 1] << 8));
   position_ += 2;
   if (position_ >= static_cast<int>(buffer_.size()))
   {
      remaining_ -= static_cast<int>(buffer_.size() / kSectorSize);
      transfer_ = Transfer::None;
      status_ = static_cast<uint8_t>(kDrdy | kDsc);
      if (remaining_ > 0)
         StartRead();
   }
   return word;
}

void AtaDrive::WriteData(uint16_t data)
{
   if (transfer_ != Transfer::Write || position_ + 1 >= static_cast<int>(buffer_.size()))
      return;
   buffer_[position_] = static_cast<uint8_t>(data);
   buffer_[position_ + 1] = static_cast<uint8_t>(data >> 8);
   position_ += 2;
   if (position_ < static_cast<int>(buffer_.size()))
      return;
   if (!WriteBlock())
      return;
   remaining_ -= static_cast<int>(buffer_.size() / kSectorSize);
   if (remaining_ <= 0)
   {
      transfer_ = Transfer::None;
      status_ = static_cast<uint8_t>(kDrdy | kDsc);
      return;
   }
   buffer_.assign(static_cast<size_t>(std::min(block_, remaining_)) * kSectorSize, 0);
   position_ = 0;
}

void AtaDrive::SaveState(StateWriter& state) const
{
   state.Bytes(regs_, sizeof regs_);
   state.U8(status_);
   state.U8(control_);
   state.U8(static_cast<unsigned int>(transfer_));
   state.Bytes(buffer_);
   state.U32(static_cast<uint32_t>(position_));
   state.U32(static_cast<uint32_t>(remaining_));
   state.U32(static_cast<uint32_t>(block_));
   state.U64(lba_);
   state.U32(static_cast<uint32_t>(multiple_));
   state.U32(static_cast<uint32_t>(heads_));
   state.U32(static_cast<uint32_t>(sectors_));
   state.U32(static_cast<uint32_t>(cylinders_));
}

bool AtaDrive::LoadState(StateReader& state)
{
   const std::vector<unsigned char> regs = state.Bytes();
   const uint8_t status = static_cast<uint8_t>(state.U8());
   const uint8_t control = static_cast<uint8_t>(state.U8());
   const unsigned int transfer = state.U8();
   std::vector<unsigned char> buffer = state.Bytes();
   const int position = static_cast<int>(state.U32());
   const int remaining = static_cast<int>(state.U32());
   const int block = static_cast<int>(state.U32());
   const uint64_t lba = state.U64();
   const int multiple = static_cast<int>(state.U32());
   const int heads = static_cast<int>(state.U32());
   const int sectors = static_cast<int>(state.U32());
   const int cylinders = static_cast<int>(state.U32());
   if (!state.Ok() || regs.size() != sizeof regs_ || transfer > 2 || buffer.size() > kMaxMultiple * kSectorSize
       || position < 0 || position > static_cast<int>(buffer.size()) || block < 1 || block > kMaxMultiple
       || multiple > kMaxMultiple || heads < 1 || heads > 16 || sectors < 1 || sectors > 255)
      return false;
   std::copy(regs.begin(), regs.end(), regs_);
   status_ = status;
   control_ = control;
   transfer_ = static_cast<Transfer>(transfer);
   buffer_ = std::move(buffer);
   position_ = position;
   remaining_ = remaining;
   block_ = block;
   lba_ = lba;
   multiple_ = multiple;
   heads_ = heads;
   sectors_ = sectors;
   cylinders_ = cylinders;
   return true;
}
