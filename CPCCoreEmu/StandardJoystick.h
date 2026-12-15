#pragma once

#include "IJoystickDevice.h"
#include "IKeyboard.h"

// Digital joystick (Amstrad JY2 and the like) : four directions and the fire buttons, one switch each.
// The host buttons keep the mapping the emulator always had : joy_but1 on bit 6, joy_but2 on bit 5, joy_but3 on
// bit 4 (kept on purpose, although the sources disagree on which bit is "fire 1").
class StandardJoystick : public IJoystickDevice
{
public:
   const char* Id() const override { return "joystick"; }
   const char* Name() const override { return "Joystick"; }
   const char* Description() const override { return "Switches driven by the gamepad or the keys of the host"; }

   unsigned char Switches() const override { return switches_; }

   // The host input is taken once a frame, with the keyboard
   void Latch() override { switches_ = pending_; }

   void HostInput(unsigned int joy_bits) override
   {
      unsigned char switches = 0;
      if (joy_bits & IKeyboardHandler::joy_up) switches |= kUp;
      if (joy_bits & IKeyboardHandler::joy_down) switches |= kDown;
      if (joy_bits & IKeyboardHandler::joy_left) switches |= kLeft;
      if (joy_bits & IKeyboardHandler::joy_right) switches |= kRight;
      if (joy_bits & IKeyboardHandler::joy_but1) switches |= kFireBit6;
      if (joy_bits & IKeyboardHandler::joy_but2) switches |= kFireBit5;
      if (joy_bits & IKeyboardHandler::joy_but3) switches |= kFireBit4;
      pending_ = switches;
   }

protected:
   unsigned char pending_ = 0;
   unsigned char switches_ = 0;
};
