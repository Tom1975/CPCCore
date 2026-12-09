#pragma once

#include <atomic>

#include "IHostMouse.h"
#include "UsbDevice.h"

// A USB mouse (HID class), low speed : three buttons, X, Y and a wheel, moved by the mouse of the host.
//
// Reference : "Device Class Definition for Human Interface Devices (HID)" 1.11 (cited HID §), appendix B.2 for the
// boot protocol. One configuration, one interface (class 3, subclass 1 boot, protocol 2 mouse), one interrupt IN
// endpoint 1 (4 bytes, every 10 ms).
// - Report protocol (the default after a reset, HID §7.2.6) : buttons, X, Y, wheel, as its report descriptor says ;
//   boot protocol (SET_PROTOCOL 0, what the drivers of the Albireo ask) : buttons, X, Y (HID B.2).
// - X and Y are relative steps, -127 to 127 ; what the host moved beyond goes in the next reports.
// - The endpoint answers NAK while nothing changed ; with an idle rate (SET_IDLE, 4 ms units, 0 by default for a
//   mouse : HID §7.2.4) the report is sent again when that time passes without a change.
// The descriptors are those of a plain HID boot mouse : vendor 1209h (pid.codes) and product 0001h (its test product),
// no strings.
class UsbMouse : public UsbDevice, public IHostMouse
{
public:
   bool LowSpeed() const override { return true; }
   void Frame() override;

   const char* MouseName() const override { return "USB mouse"; }
   void HostMove(int dx, int dy) override;
   void HostButtons(unsigned char buttons) override { buttons_ = buttons & 0x07; }
   void HostWheel(int notches) override;

   bool BootProtocol() const { return !report_protocol_; }
   unsigned char IdleRate() const { return idle_rate_; }

protected:
   const std::vector<unsigned char>& DeviceDescriptor() const override;
   const std::vector<unsigned char>& ConfigurationDescriptor() const override;
   bool InterfaceDescriptor(uint16_t value, uint16_t index, std::vector<unsigned char>& descriptor) override;
   bool ClassRequest(const Request& request, const std::vector<unsigned char>& out, std::vector<unsigned char>& in) override;
   Handshake EndpointIn(int endpoint, std::vector<unsigned char>& data) override;
   void OnReset() override;
   void SaveDeviceState(StateWriter& state) const override;
   bool LoadDeviceState(StateReader& state) override;

private:
   // The report now (the movement it carries taken from the pending one)
   std::vector<unsigned char> TakeReport();
   bool Changed() const;
   static int Take(std::atomic<int>& pending);

   // Host side
   std::atomic<int> pending_x_{ 0 };
   std::atomic<int> pending_y_{ 0 };
   std::atomic<int> pending_wheel_{ 0 };
   std::atomic<unsigned char> buttons_{ 0 };

   // Device
   bool report_protocol_ = true;
   unsigned char idle_rate_ = 0;          // 4 ms units, 0 : only on a change
   unsigned int idle_ms_ = 0;             // since the last report
   unsigned char last_buttons_ = 0;       // in the last report
};
