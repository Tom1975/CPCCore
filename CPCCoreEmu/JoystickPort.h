#pragma once

#include "IJoystickDevice.h"

// The joystick connector of the CPC.
//
// Pins 1-7 (directions and fire) go to the columns of the keyboard matrix ; the connector has two common pins :
// COM1 (pin 8), driven by row 9 of the matrix, and COM2 (pin 9), driven by row 6. A single joystick uses COM1 ; a
// second one is plugged into the pass-through of the first and uses COM2. Its switches read as the keys of row 6
// (6, 5, R, T, G, F, B, V) : pressing it types them, as on the real machine.
class JoystickPort
{
public:
   static constexpr int kCom1 = 0;   // row 9
   static constexpr int kCom2 = 1;   // row 6

   JoystickPort() : devices_{ nullptr, nullptr } {}

   bool Plug(IJoystickDevice* device, int common)
   {
      if (device == nullptr || common < 0 || common > 1 || devices_[common] != nullptr) return false;
      if (devices_[1 - common] == device) return false;
      devices_[common] = device;
      return true;
   }
   bool Unplug(int common)
   {
      if (common < 0 || common > 1 || devices_[common] == nullptr) return false;
      devices_[common] = nullptr;
      return true;
   }
   IJoystickDevice* Device(int common) const { return (common == 0 || common == 1) ? devices_[common] : nullptr; }

   // Matrix row the common pin is driven by
   static int Row(int common) { return (common == kCom1) ? 9 : 6; }

   // Switches closed between the pins and this common
   unsigned char Switches(int common) const
   {
      const IJoystickDevice* device = Device(common);
      return (device != nullptr) ? device->Switches() : 0;
   }

protected:
   IJoystickDevice* devices_[2];
};
