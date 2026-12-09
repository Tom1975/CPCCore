#pragma once

#include "IDevice.h"

// A device plugged into the joystick connector of the CPC (9 pins, docs/PERIPHERALS.md in SugarboxV2).
//
// A joystick is a set of switches between its pins and a common pin : the pins go to the columns of the keyboard
// matrix (PSG port A), the common pin to a row (the 74LS145 output that selects it). A closed switch reads as a
// pressed key on that row.
class IJoystickDevice : public IDevice
{
public:
   // Pins, as matrix bits : up, down, left, right, then the three fire pins
   static constexpr unsigned char kUp = 0x01;
   static constexpr unsigned char kDown = 0x02;
   static constexpr unsigned char kLeft = 0x04;
   static constexpr unsigned char kRight = 0x08;
   static constexpr unsigned char kFireBit4 = 0x10;
   static constexpr unsigned char kFireBit5 = 0x20;
   static constexpr unsigned char kFireBit6 = 0x40;

   // Identifier, name, description, category, machines and settings : IDevice. Every machine has the connector.
   Category GetCategory() const override { return Category::Input; }
   unsigned int Machines() const override { return kAllMachines; }

   // Switches closed now (matrix bits)
   virtual unsigned char Switches() const = 0;

   // What the host maps onto the device (a gamepad, keys) : IKeyboardHandler::joy_* bits
   virtual void HostInput(unsigned int /*joy_bits*/) {}

   // Host input taken into the emulation, once a frame with the keyboard (KeyboardHandler::ValidateKeyboardMap)
   virtual void Latch() {}

   // A device with its own clock (an interface that sends pulses) : 4 MHz ticks until the next call
   static constexpr unsigned int kNoClock = 0xFFFFFFFF;
   virtual bool HasClock() const { return false; }
   virtual unsigned int Tick() { return kNoClock; }
   // Plugged : the device starts from its power on state
   virtual void PowerOn() {}
};
