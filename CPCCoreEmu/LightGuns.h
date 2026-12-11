#pragma once

#include <atomic>

#include "IJoystickDevice.h"
#include "LightPen.h"
#include "AuxPort.h"

// Light guns. The gun holds a photodiode behind a lens : when the beam lights the point of the screen the gun aims
// at, the photodiode gives a pulse ; the software, which times its reads against the frame (or flashes the targets),
// tells where the gun points. The trigger is a switch.

// On the joystick connector (COM1) : the photodiode output closes a direction switch, the trigger a fire switch.
// - Loriciel West Phaser : light on Up (row 9 bit 0), trigger on Fire 1 (row 9 bit 5) ;
// - MHT Gunstick : light on Down (row 9 bit 1), trigger on Fire 2 (row 9 bit 4).
// PROVISIONAL (RealCpc README, 1 bis, P20) : the photodiode sees one pixel above a fixed brightness ; its output
// stays closed about one line (64 us, phosphor afterglow and amplifier), the interface timing is not documented.
class JoystickLightGun : public IJoystickDevice, public ILightSensor
{
public:
   static constexpr unsigned int kThreshold = 0x60;
   static constexpr unsigned int kPeriod = 64;        // 16 us of the 4 MHz clock
   static constexpr int kHoldPeriods = 4;             // light held about 64 us

   JoystickLightGun(const char* id, const char* name, unsigned char light_switch, unsigned char trigger_switch)
      : id_(id), name_(name), light_switch_(light_switch), trigger_switch_(trigger_switch) {}

   const char* Id() const override { return id_; }
   const char* Name() const override { return name_; }
   const char* Description() const override { return "Light gun on the joystick port : aim with the pointer, click to shoot"; }

   unsigned char Switches() const override
   {
      return (hold_ > 0 ? light_switch_ : 0) | (trigger_ ? trigger_switch_ : 0);
   }
   bool HasClock() const override { return true; }
   void PowerOn() override { hold_ = 0; }
   unsigned int Tick() override
   {
      if (hold_ > 0) --hold_;
      return kPeriod;
   }

   void Beam(unsigned int brightness) override
   {
      if (brightness >= kThreshold)
      {
         hold_ = kHoldPeriods;
         ++flashes_;
      }
   }
   void HostTrigger(bool pressed) override { trigger_ = pressed; }

   bool LightSeen() const { return hold_ > 0; }
   // Times the photodiode saw the beam (debug)
   unsigned int Flashes() const { return flashes_; }

protected:
   const char* id_;
   const char* name_;
   unsigned char light_switch_;
   unsigned char trigger_switch_;
   int hold_ = 0;
   unsigned int flashes_ = 0;
   std::atomic<bool> trigger_{ false };
};

// Amstrad Magnum Phaser, on the expansion connector : the photodiode goes to LPEN (CRTC R16 / R17), as a light pen,
// with the trigger on the same signal.
// PROVISIONAL (RealCpc README, 1 bis, P20) : the trigger is taken as gating the light (LPEN pulses only while it is
// held) ; one pixel, fixed brightness, no delay.
class MagnumPhaser : public IExpansionDevice, public ILightSensor
{
public:
   static constexpr unsigned int kThreshold = 0x60;

   const char* Id() const override { return "magnum_phaser"; }
   const char* Name() const override { return "Amstrad Magnum Phaser"; }
   const char* Description() const override { return "Light gun : LPEN -> CRTC R16 / R17 while the trigger (click) is held"; }
   Category GetCategory() const override { return Category::Input; }
   int IoRanges(const IoRange** ranges) const override { *ranges = nullptr; return 0; }
   void PowerOn() override {}

   void Beam(unsigned int brightness) override
   {
      if (port_ != nullptr && trigger_ && brightness >= kThreshold)
         port_->PulseLpen();
   }
   void HostTrigger(bool pressed) override { trigger_ = pressed; }

protected:
   std::atomic<bool> trigger_{ false };
};

// Trojan Light Phazer, on the AUX socket of the CPC Plus / GX4000 : the photodiode on LPEN (pin 3, the light pen
// input of the CRTC), the trigger on Fire 2 (pin 4, row 9 bit 4) ; the light is not gated by the trigger.
// PROVISIONAL (RealCpc README, 1 bis, P20) : one pixel, fixed brightness, no delay.
class TrojanPhazer : public IAuxDevice, public ILightSensor
{
public:
   static constexpr unsigned int kThreshold = 0x60;

   const char* Id() const override { return "trojan_phazer"; }
   const char* Name() const override { return "Trojan Light Phazer"; }
   const char* Description() const override { return "Light gun on the AUX socket : aim with the pointer, click to shoot"; }
   unsigned char Switches() const override { return trigger_ ? 0x10 : 0x00; }

   void Beam(unsigned int brightness) override
   {
      if (port_ != nullptr && brightness >= kThreshold)
         port_->PulseLpen();
   }
   void HostTrigger(bool pressed) override { trigger_ = pressed; }

protected:
   std::atomic<bool> trigger_{ false };
};
