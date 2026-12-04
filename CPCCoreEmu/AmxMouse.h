#pragma once

#include <atomic>

#include "IJoystickDevice.h"

// AMX Mouse, on the joystick connector (COM1, keyboard row 9).
//
// The interface turns the movement of the mouse into the direction switches of a joystick, the software (AMX Art,
// AMX Desktop...) counts them while it polls row 9 :
// - a clock of its own samples the movement every 1/300 s ; during each period, the direction pin of each axis is
//   closed while one step at least is waiting on that axis, one step is taken ;
// - the three buttons close the fire pins : left on bit 4, right on bit 5, middle on bit 6.
//
// PROVISIONAL (RealCpc README, 1 bis, P18) : no documentation of the interface, timing and bits as MAME uses them
// (sampling at the 300 Hz of the CPC interrupt, buttons on bits 4-6). One step per period at most : a fast movement
// takes longer to come out.
class AmxMouse : public IJoystickDevice
{
public:
   static constexpr unsigned int kPeriod = 4000000 / 300;   // 4 MHz ticks
   static constexpr unsigned char kLeftButton = 0x01;
   static constexpr unsigned char kRightButton = 0x02;
   static constexpr unsigned char kMiddleButton = 0x04;

   const char* Id() const override { return "amx_mouse"; }
   const char* Name() const override { return "AMX Mouse"; }
   const char* Description() const override { return "Mouse : click on the CPC screen to hand the mouse over, Ctrl+Alt to take it back"; }

   unsigned char Switches() const override { return directions_ | static_cast<unsigned char>(buttons_.load() << 4); }

   bool HasClock() const override { return true; }
   void PowerOn() override
   {
      pending_x_ = 0;
      pending_y_ = 0;
      directions_ = 0;
   }
   unsigned int Tick() override
   {
      // One step on each axis at most during this period
      unsigned char directions = 0;
      int x = pending_x_.load();
      if (x > 0) { directions |= kRight; pending_x_ -= 1; }
      else if (x < 0) { directions |= kLeft; pending_x_ += 1; }
      int y = pending_y_.load();
      if (y > 0) { directions |= kDown; pending_y_ -= 1; }
      else if (y < 0) { directions |= kUp; pending_y_ += 1; }
      directions_ = directions;
      return kPeriod;
   }

   // Host : movement in mouse steps (x to the right, y downwards) and the buttons held (kLeftButton...). Any thread.
   void HostMove(int dx, int dy)
   {
      Add(pending_x_, dx);
      Add(pending_y_, dy);
   }
   void HostButtons(unsigned char buttons) { buttons_ = buttons & 0x07; }

   int PendingX() const { return pending_x_; }
   int PendingY() const { return pending_y_; }

protected:
   // The steps waiting are bounded : a movement the interface cannot follow is not kept for later
   static constexpr int kMaxPending = 64;
   static void Add(std::atomic<int>& pending, int delta)
   {
      int value = pending.load();
      int next;
      do
      {
         next = value + delta;
         if (next > kMaxPending) next = kMaxPending;
         if (next < -kMaxPending) next = -kMaxPending;
      } while (!pending.compare_exchange_weak(value, next));
   }

   std::atomic<int> pending_x_{ 0 };
   std::atomic<int> pending_y_{ 0 };
   std::atomic<unsigned char> buttons_{ 0 };
   unsigned char directions_ = 0;
};
