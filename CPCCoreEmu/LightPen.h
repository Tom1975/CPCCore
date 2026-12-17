#pragma once

#include <atomic>

#include "IExpansionDevice.h"

// What the monitor tells a light sensor in front of the screen (Monitor::Tick)
class ILightSensor
{
public:
   virtual ~ILightSensor() { if (aim_y_.load() >= 0) --aiming_; }
   // Point of the screen the sensor looks at, in the coordinates of the monitor (beam x in pixels, line) : -1 when
   // it looks at nothing. Read on each microsecond by the monitor : kept in atomics, the host moves it.
   int AimX() const { return aim_x_; }
   int AimY() const { return aim_y_; }
   // The beam passed the point with this brightness (0-255, the brightest of the three guns)
   virtual void Beam(unsigned int brightness) = 0;

   // Host : the point the device looks at (monitor coordinates), or nothing ; the trigger of a gun
   void HostAim(int x, int y) { aim_x_ = x; Count(aim_y_.exchange(y), y); }
   void HostAway() { Count(aim_y_.exchange(-1), -1); aim_x_ = -1; }
   // A sensor looking at nothing never sees the beam : the monitor reads the sensors only when one of them, of any
   // machine, looks at the screen
   static bool AnyAiming() { return aiming_.load(std::memory_order_relaxed) != 0; }
   virtual void HostTrigger(bool /*pressed*/) {}
   // A light pen only sees the light pressed against the screen (the host presses it) ; a gun always looks at it
   virtual bool SensesWhenPressed() const { return false; }

protected:
   static void Count(int old_y, int new_y)
   {
      if (old_y < 0 && new_y >= 0) ++aiming_;
      else if (old_y >= 0 && new_y < 0) --aiming_;
   }
   static inline std::atomic<int> aiming_{ 0 };
   std::atomic<int> aim_x_{ -1 };
   std::atomic<int> aim_y_{ -1 };
};

// DK'tronics light pen, on the expansion connector.
//
// A photodiode and its amplifier : when the beam lights the point of the screen the pen is held against, the pen
// gives a pulse on LPEN (expansion connector pin 47 -> LPSTB of the CRTC, pin 3), whose rising edge latches the
// refresh address of the CRTC in R16 / R17 (CRTC::LightPenStrobe).
//
// PROVISIONAL (RealCpc README, 1 bis, P19) : the photodiode sees one pixel, it triggers above a fixed brightness,
// with no delay between the beam and the pulse ; the button of the pen is not modelled (its wiring is not known).
class LightPen : public IExpansionDevice, public ILightSensor
{
public:
   static constexpr unsigned int kThreshold = 0x60;

   const char* Id() const override { return "lightpen"; }
   const char* Name() const override { return "DK'tronics light pen"; }
   const char* Description() const override { return "LPEN -> CRTC R16 / R17 : click on the CPC screen to press the pen (hold to draw)"; }
   Category GetCategory() const override { return Category::Input; }
   int IoRanges(const IoRange** ranges) const override { *ranges = nullptr; return 0; }
   void PowerOn() override {}
   void Unplugged() override { HostAway(); IExpansionDevice::Unplugged(); }

   bool SensesWhenPressed() const override { return true; }

   void Beam(unsigned int brightness) override
   {
      if (port_ != nullptr && brightness >= kThreshold)
         port_->PulseLpen();
   }
};
