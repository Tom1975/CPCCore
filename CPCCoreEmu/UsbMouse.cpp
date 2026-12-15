#include "stdafx.h"
#include "UsbMouse.h"

#include <algorithm>

#include "StateStream.h"

namespace
{
   // Device descriptor (USB §9.6.1) : USB 1.10, class in the interface, bMaxPacketSize0 8, vendor 1209h product 0001h,
   // release 1.00, no strings, one configuration
   const std::vector<unsigned char> kDevice = { 0x12, 0x01, 0x10, 0x01, 0x00, 0x00, 0x00, 0x08,
                                                0x09, 0x12, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01 };

   // Report descriptor (HID §6.2.2) : the boot mouse of HID appendix E.10 with a wheel
   const std::vector<unsigned char> kReport = {
      0x05, 0x01,   // Usage Page (Generic Desktop)
      0x09, 0x02,   // Usage (Mouse)
      0xA1, 0x01,   // Collection (Application)
      0x09, 0x01,   //   Usage (Pointer)
      0xA1, 0x00,   //   Collection (Physical)
      0x05, 0x09,   //     Usage Page (Buttons)
      0x19, 0x01,   //     Usage Minimum (1)
      0x29, 0x03,   //     Usage Maximum (3)
      0x15, 0x00,   //     Logical Minimum (0)
      0x25, 0x01,   //     Logical Maximum (1)
      0x95, 0x03,   //     Report Count (3)
      0x75, 0x01,   //     Report Size (1)
      0x81, 0x02,   //     Input (Data, Variable, Absolute)
      0x95, 0x01,   //     Report Count (1)
      0x75, 0x05,   //     Report Size (5)
      0x81, 0x01,   //     Input (Constant)
      0x05, 0x01,   //     Usage Page (Generic Desktop)
      0x09, 0x30,   //     Usage (X)
      0x09, 0x31,   //     Usage (Y)
      0x09, 0x38,   //     Usage (Wheel)
      0x15, 0x81,   //     Logical Minimum (-127)
      0x25, 0x7F,   //     Logical Maximum (127)
      0x75, 0x08,   //     Report Size (8)
      0x95, 0x03,   //     Report Count (3)
      0x81, 0x06,   //     Input (Data, Variable, Relative)
      0xC0,         //   End Collection
      0xC0          // End Collection
   };

   // HID descriptor (HID §6.2.1) : HID 1.11, no country, one report descriptor
   const std::vector<unsigned char> kHid = { 0x09, 0x21, 0x11, 0x01, 0x00, 0x01, 0x22,
                                             static_cast<unsigned char>(kReport.size()), 0x00 };

   std::vector<unsigned char> MakeConfiguration()
   {
      // Configuration (USB §9.6.2) : one interface, value 1, bus powered, 100 mA
      std::vector<unsigned char> config = { 0x09, 0x02, 0x00, 0x00, 0x01, 0x01, 0x00, 0x80, 0x32 };
      // Interface (USB §9.6.3) : HID, boot subclass, mouse, one endpoint
      config.insert(config.end(), { 0x09, 0x04, 0x00, 0x00, 0x01, 0x03, 0x01, 0x02, 0x00 });
      config.insert(config.end(), kHid.begin(), kHid.end());
      // Endpoint (USB §9.6.4) : 81h, interrupt, 4 bytes, 10 ms
      config.insert(config.end(), { 0x07, 0x05, 0x81, 0x03, 0x04, 0x00, 0x0A });
      config[2] = static_cast<unsigned char>(config.size());
      return config;
   }
   const std::vector<unsigned char> kConfiguration = MakeConfiguration();

   // HID class requests (HID §7.2)
   enum HidRequest : unsigned char
   {
      GET_REPORT = 0x01,
      GET_IDLE = 0x02,
      GET_PROTOCOL = 0x03,
      SET_REPORT = 0x09,
      SET_IDLE = 0x0A,
      SET_PROTOCOL = 0x0B,
   };

   // What the host moved beyond what the mouse keeps is lost, as with a real mouse moved too fast
   constexpr int kMaxPending = 1024;

   void Add(std::atomic<int>& pending, int delta)
   {
      int value = pending.load();
      int next;
      do
      {
         next = std::clamp(value + delta, -kMaxPending, kMaxPending);
      } while (!pending.compare_exchange_weak(value, next));
   }
}

const std::vector<unsigned char>& UsbMouse::DeviceDescriptor() const { return kDevice; }
const std::vector<unsigned char>& UsbMouse::ConfigurationDescriptor() const { return kConfiguration; }

void UsbMouse::HostMove(int dx, int dy)
{
   Add(pending_x_, dx);
   Add(pending_y_, dy);
}

void UsbMouse::HostWheel(int notches)
{
   Add(pending_wheel_, notches);
}

void UsbMouse::OnReset()
{
   report_protocol_ = true;
   idle_rate_ = 0;
   idle_ms_ = 0;
   last_buttons_ = 0;
}

void UsbMouse::Frame()
{
   if (idle_ms_ < 0xFFFF) ++idle_ms_;
}

bool UsbMouse::InterfaceDescriptor(uint16_t value, uint16_t index, std::vector<unsigned char>& descriptor)
{
   if (index != 0) return false;
   if ((value >> 8) == 0x21) descriptor = kHid;
   else if ((value >> 8) == 0x22) descriptor = kReport;
   else return false;
   return true;
}

int UsbMouse::Take(std::atomic<int>& pending)
{
   int value = pending.load();
   int step;
   do
   {
      step = std::clamp(value, -127, 127);
   } while (!pending.compare_exchange_weak(value, value - step));
   return step;
}

bool UsbMouse::Changed() const
{
   return pending_x_ != 0 || pending_y_ != 0 || (report_protocol_ && pending_wheel_ != 0) || buttons_ != last_buttons_;
}

std::vector<unsigned char> UsbMouse::TakeReport()
{
   last_buttons_ = buttons_;
   idle_ms_ = 0;
   std::vector<unsigned char> report = { last_buttons_, static_cast<unsigned char>(Take(pending_x_)),
                                         static_cast<unsigned char>(Take(pending_y_)) };
   if (report_protocol_) report.push_back(static_cast<unsigned char>(Take(pending_wheel_)));
   else pending_wheel_ = 0;   // the boot report has no wheel
   return report;
}

UsbMouse::Handshake UsbMouse::EndpointIn(int endpoint, std::vector<unsigned char>& data)
{
   if (endpoint != 1) return Handshake::Stall;
   const bool idle_due = idle_rate_ != 0 && idle_ms_ >= 4u * idle_rate_;
   if (!Changed() && !idle_due) return Handshake::Nak;
   data = TakeReport();
   return Handshake::Ack;
}

bool UsbMouse::ClassRequest(const Request& request, const std::vector<unsigned char>& out, std::vector<unsigned char>& in)
{
   (void)out;
   if (request.Kind() != 1 || request.Recipient() != 1 || (request.index & 0xFF) != 0) return false;
   switch (request.request)
   {
   case GET_REPORT:
      if ((request.value >> 8) != 1) return false;   // input reports only
      in = TakeReport();
      return true;
   case GET_IDLE:
      in = { idle_rate_ };
      return true;
   case GET_PROTOCOL:
      in = { static_cast<unsigned char>(report_protocol_ ? 1 : 0) };
      return true;
   case SET_IDLE:
      idle_rate_ = static_cast<unsigned char>(request.value >> 8);
      idle_ms_ = 0;
      return true;
   case SET_PROTOCOL:
      if (request.value > 1) return false;
      report_protocol_ = request.value == 1;
      return true;
   case SET_REPORT:
   default:
      return false;   // no output or feature report
   }
}

void UsbMouse::SaveDeviceState(StateWriter& state) const
{
   state.Bool(report_protocol_);
   state.U8(idle_rate_);
   state.U32(idle_ms_);
   state.U8(last_buttons_);
}

bool UsbMouse::LoadDeviceState(StateReader& state)
{
   report_protocol_ = state.Bool();
   idle_rate_ = static_cast<unsigned char>(state.U8());
   idle_ms_ = static_cast<unsigned int>(state.U32());
   last_buttons_ = static_cast<unsigned char>(state.U8() & 0x07);
   return state.Ok();
}
