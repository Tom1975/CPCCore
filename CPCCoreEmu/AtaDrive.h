#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "HostStorage.h"

class StateWriter;
class StateReader;

// An ATA hard disk (or CompactFlash card) on an IDE bus : the task file of the ATA standard (ATA-2 / ATA-4) over an
// image of 512-byte sectors of the host (IHostStorage).
//
// Task file : data (16 bits), error / features, sector count, sector number (LBA 0-7), cylinder low (LBA 8-15),
// cylinder high (LBA 16-23), device / head (bit 6 LBA, bit 4 DEV, bits 3-0 head or LBA 24-27), status / command ;
// alternate status / device control (bit 2 SRST, bit 1 nIEN). Both devices of the bus take every write of the task
// file ; the one DEV selects drives the reads.
// Status : BSY, DRDY, DF, DSC, DRQ, CORR, IDX, ERR. Commands : IDENTIFY DEVICE, READ / WRITE SECTORS (and MULTIPLE),
// READ VERIFY, SET MULTIPLE MODE, INITIALIZE DEVICE PARAMETERS, RECALIBRATE, SEEK, EXECUTE DEVICE DIAGNOSTIC, SET
// FEATURES, the power commands, FLUSH CACHE, READ NATIVE MAX ADDRESS ; any other : ABRT. CHS addresses go through the
// current geometry (default : 16 heads, 63 sectors per track), LBA28 otherwise.
//
// PROVISIONAL (RealCpc README, 1 bis, P29) : the commands complete at once (BSY never seen) ; INTRQ not modelled ;
// the identity strings of the drive ; an absent device read as 0.
class AtaDrive
{
public:
   static constexpr int kSectorSize = 512;
   enum Register
   {
      kData = 0, kError = 1, kFeatures = 1, kSectorCount = 2, kSectorNumber = 3, kCylinderLow = 4, kCylinderHigh = 5,
      kDeviceHead = 6, kStatus = 7, kCommand = 7
   };
   static constexpr uint8_t kBsy = 0x80, kDrdy = 0x40, kDsc = 0x10, kDrq = 0x08, kErr = 0x01;
   static constexpr uint8_t kAbrt = 0x04, kIdnf = 0x10;
   static constexpr uint8_t kDev = 0x10, kLba = 0x40;
   static constexpr uint8_t kSrst = 0x04;

   explicit AtaDrive(int device) : device_(device) { ResetRegisters(); }

   // The medium (nullptr : no drive on this position)
   void SetMedium(std::unique_ptr<IHostStorage> medium);
   bool Present() const { return medium_ != nullptr; }
   IHostStorage* Medium() const { return medium_.get(); }

   // The device the device / head register selects is this one
   bool Selected() const { return ((regs_[kDeviceHead] & kDev) != 0) == (device_ == 1); }

   // Task file : registers 1-7 (8 bits), data (16 bits)
   uint8_t ReadRegister(int reg);
   void WriteRegister(int reg, uint8_t data);
   uint16_t ReadData();
   void WriteData(uint16_t data);
   uint8_t AlternateStatus() const { return status_; }
   void WriteDeviceControl(uint8_t data);

   // Hardware reset (/RESET of the bus)
   void Reset();

   void SaveState(StateWriter& state) const;
   bool LoadState(StateReader& state);

private:
   void ResetRegisters();
   void Execute(uint8_t command);
   void Abort();
   bool CurrentAddress(uint64_t& lba) const;
   void SetAddress(uint64_t lba);
   int Count() const { return regs_[kSectorCount] == 0 ? 256 : regs_[kSectorCount]; }
   void StartRead();
   bool ReadBlock();
   bool WriteBlock();
   void Identify();
   void DefaultGeometry();

   int device_;
   std::unique_ptr<IHostStorage> medium_;
   uint8_t regs_[8] = {};
   uint8_t status_ = 0;
   uint8_t control_ = 0;

   // Transfer
   enum class Transfer { None, Read, Write };
   Transfer transfer_ = Transfer::None;
   std::vector<uint8_t> buffer_;
   int position_ = 0;            // bytes of the buffer done
   int remaining_ = 0;           // sectors of the command left (the buffer included)
   int block_ = 1;               // sectors per DRQ block
   uint64_t lba_ = 0;            // next sector to read or write
   int multiple_ = 0;            // SET MULTIPLE MODE (0 : off)

   // Geometry
   int heads_ = 16;
   int sectors_ = 63;
   int cylinders_ = 0;
};
