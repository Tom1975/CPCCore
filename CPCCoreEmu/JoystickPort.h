#pragma once

#include "IJoystickDevice.h"
#include "AuxPort.h"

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

   static constexpr unsigned int kNever = 0xFFFFFFFF;

   JoystickPort() : devices_{ nullptr, nullptr }, deadline_{ kNever, kNever } {}

   bool Plug(IJoystickDevice* device, int common)
   {
      if (device == nullptr || common < 0 || common > 1 || devices_[common] != nullptr) return false;
      if (devices_[1 - common] == device) return false;
      devices_[common] = device;
      device->PowerOn();
      deadline_[common] = device->HasClock() ? 0 : kNever;
      return true;
   }
   bool Unplug(int common)
   {
      if (common < 0 || common > 1 || devices_[common] == nullptr) return false;
      devices_[common] = nullptr;
      deadline_[common] = kNever;
      return true;
   }
   IJoystickDevice* Device(int common) const { return (common == 0 || common == 1) ? devices_[common] : nullptr; }

   // Matrix row the common pin is driven by
   static int Row(int common) { return (common == kCom1) ? 9 : 6; }

   // The fire pins of the AUX socket (CPC Plus) are in parallel with the ones of the first joystick
   void ConnectAux(const AuxPort* aux) { aux_ = aux; }

   // Switches closed between the pins and this common
   unsigned char Switches(int common) const
   {
      const IJoystickDevice* device = Device(common);
      unsigned char switches = (device != nullptr) ? device->Switches() : 0;
      if (common == kCom1 && aux_ != nullptr) switches |= aux_->Switches();
      return switches;
   }

   // Frame latch of the host input (with the keyboard)
   void Latch()
   {
      for (IJoystickDevice* device : devices_)
         if (device != nullptr) device->Latch();
   }

   // Scheduler, as ExpansionPort : run loops count time from 0 at the start of each slice
   bool HasClock() const { return deadline_[0] != kNever || deadline_[1] != kNever; }
   void Tick(unsigned int now)
   {
      for (int common = 0; common < 2; common++)
      {
         if (deadline_[common] <= now)
         {
            const unsigned int next = devices_[common]->Tick();
            deadline_[common] = (next == IJoystickDevice::kNoClock) ? kNever : deadline_[common] + next;
         }
      }
   }
   void Rebase(unsigned int elapsed)
   {
      for (unsigned int& deadline : deadline_)
         if (deadline != kNever) deadline = (deadline > elapsed) ? deadline - elapsed : 0;
   }

protected:
   IJoystickDevice* devices_[2];
   unsigned int deadline_[2];
   const AuxPort* aux_ = nullptr;
};
