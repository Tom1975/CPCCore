#pragma once

#include "IDevice.h"

class CRTC;

// A device plugged into the AUX socket of the CPC Plus / GX4000.
class IAuxDevice : public IDevice
{
public:
   // Identifier, name, description, category and settings : IDevice. Only the Plus and the GX4000 have the socket.
   Category GetCategory() const override { return Category::Input; }
   unsigned int Machines() const override { return kMachinesPlus; }
   virtual void Plugged(class AuxPort* port) { port_ = port; }
   virtual void Unplugged() { port_ = nullptr; }
   // Fire switches closed (row 9 bits : Fire 2 = 0x10, Fire 1 = 0x20)
   virtual unsigned char Switches() const { return 0; }

protected:
   class AuxPort* port_ = nullptr;
};

// AUX socket of the CPC Plus / GX4000 (6 pins, RJ11 type) : +5 V (1), joystick 1 (2, in doubt), LPEN (3), Fire 2 (4),
// Fire 1 (5), ground (6). A shortcut to signals the machine already has : LPEN is the same signal as on the expansion
// connector (LPSTB of the CRTC), the fire pins are in parallel with the ones of the first joystick (keyboard row 9).
// The older CPC have no such socket : a device plugged there does nothing on them.
class AuxPort
{
public:
   bool Plug(IAuxDevice* device)
   {
      if (device == nullptr || device_ != nullptr) return false;
      device_ = device;
      device_->Plugged(this);
      return true;
   }
   bool Unplug()
   {
      if (device_ == nullptr) return false;
      IAuxDevice* device = device_;
      device_ = nullptr;
      device->Unplugged();
      return true;
   }
   IAuxDevice* Device() const { return device_; }

   // The socket exists on the Plus / GX4000 only
   void SetPresent(bool present) { present_ = present; }
   bool IsPresent() const { return present_; }

   // Wiring of the machine
   void ConnectLightPenStrobe(CRTC* crtc) { crtc_ = crtc; }

   // Pin 3 : LPEN
   void PulseLpen();
   // Pins 4 / 5, in parallel with the fire switches of the first joystick
   unsigned char Switches() const { return (present_ && device_ != nullptr) ? device_->Switches() : 0; }

protected:
   IAuxDevice* device_ = nullptr;
   CRTC* crtc_ = nullptr;
   bool present_ = false;
};
