#include "stdafx.h"
#include "PrinterPort.h"

bool PrinterPort::Plug(IPrinterDevice* device)
{
   if (device == nullptr || device_ != nullptr)
      return false;
   device_ = device;
   device_->Plugged(this);
   // The device sees the pins as the latch drives them now
   device_->Pins(DataPins(), StrobeActive());
   return true;
}

bool PrinterPort::Unplug()
{
   if (device_ == nullptr)
      return false;
   IPrinterDevice* device = device_;
   device_ = nullptr;
   device->Unplugged();
   return true;
}
