#pragma once

// A mouse of the emulated machine moved by the mouse of the host (AMX Mouse on the joystick port, USB mouse on the
// Albireo). The frontends find the one plugged (Motherboard::PluggedMouse) and give it the movement they capture.
// Every call may come from any thread.
class IHostMouse
{
public:
   static constexpr unsigned char kLeftButton = 0x01;
   static constexpr unsigned char kRightButton = 0x02;
   static constexpr unsigned char kMiddleButton = 0x04;

   virtual ~IHostMouse() = default;
   virtual const char* MouseName() const = 0;
   // Movement in mouse steps (x to the right, y downwards)
   virtual void HostMove(int dx, int dy) = 0;
   // The buttons held (kLeftButton...)
   virtual void HostButtons(unsigned char buttons) = 0;
   // Wheel notches (positive : away from the user) ; ignored by a mouse without a wheel
   virtual void HostWheel(int notches) { (void)notches; }
};
