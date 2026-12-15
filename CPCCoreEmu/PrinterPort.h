#pragma once

#include "IPrinterDevice.h"

// The printer connector of the CPC 464 / 6128 and the device plugged into it.
//
// The CPC side is a 74LS273 latch, clocked by an OUT with A12 = 0 :
// - bits 0-6 drive the data pins D0-D6 ;
// - bit 7 drives /STROBE through an inverter : bit 7 = 1 puts /STROBE low (active). The firmware writes the byte,
//   then the same byte with bit 7 set, then without it ;
// - the data pin D7 of the connector is tied to ground : the port is 7 bits wide.
// BUSY comes back on PPI port B bit 6. Nothing plugged : the pull-up keeps it high (busy).
//
// PROVISIONAL (RealCpc README, 1 bis, P16) : the latch is not cleared by /RESET ; the 6128 Plus 8 bits port (D7 on
// the connector) is not modelled.
class PrinterPort
{
public:
   PrinterPort() : device_(nullptr), latch_(0) {}

   // One device on this connector : plugging replaces nothing, false when one is already plugged.
   bool Plug(IPrinterDevice* device);
   bool Unplug();
   IPrinterDevice* Device() const { return device_; }

   // OUT with A12 = 0
   void Write(unsigned char latch)
   {
      latch_ = latch;
      if (device_ != nullptr)
         device_->Pins(DataPins(), StrobeActive());
   }
   unsigned char Latch() const { return latch_; }
   // State restore : the latch as it was ; the device takes the levels without seeing an edge (it saw them
   // before the state was saved)
   void Restore(unsigned char latch)
   {
      latch_ = latch;
      if (device_ != nullptr)
         device_->SyncPins(DataPins(), StrobeActive());
   }
   unsigned char DataPins() const { return latch_ & 0x7F; }
   bool StrobeActive() const { return (latch_ & 0x80) != 0; }

   // BUSY pin
   bool Busy() const { return (device_ != nullptr) ? device_->Busy() : true; }

protected:
   IPrinterDevice* device_;
   unsigned char latch_;
};
