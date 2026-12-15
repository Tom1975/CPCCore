#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

class StateWriter;
class StateReader;

// A device on a USB port of the emulated machine, behind a host controller (the CH376 of the Albireo) : what its
// serial interface engine and its firmware answer to each transaction on the bus.
//
// Reference : "Universal Serial Bus Specification" revision 1.1 (cited USB §). A transaction is a token from the host,
// a data packet, a handshake (USB §8.5) :
// - the device answers the token addressed to it (its address and an endpoint) ; to any other address it says
//   nothing, the host times out ;
// - data packets alternate DATA0 / DATA1 on each endpoint, the toggle of the device advances when the host acknowledges
//   (the host acknowledges every packet it receives, USB §8.6) ;
// - endpoint 0 is the control pipe (USB §8.5.3) : SETUP (8 bytes, DATA0, always acknowledged), an IN or OUT data stage
//   starting with DATA1, a status stage in the other direction (empty, DATA1). The standard requests (USB §9.4) are
//   answered here, class requests and descriptors by the device ;
// - a bus reset (USB §7.1.7.3) brings it to the default state : address 0, not configured.
//
// A request with no data stage is carried out at its SETUP : the device does not wait for its status stage (a driver
// that skips it, as the BASIC mouse driver of the Albireo manual, still gets the request done). SET_ADDRESS waits for
// its status stage, as USB §9.4.6 asks.
class UsbDevice
{
public:
   enum class Handshake
   {
      Ack,
      Nak,
      Stall,
      Timeout
   };
   static constexpr int kMaxEndpoints = 16;

   virtual ~UsbDevice() = default;

   // 1.5 Mbit/s (USB §7.1.5 : the pull-up on D-)
   virtual bool LowSpeed() const = 0;
   // Bus reset, and the power of the port turned on
   void BusReset();
   // One frame of the bus (1 ms, USB §8.4.2.3)
   virtual void Frame() {}

   unsigned char Address() const { return address_; }
   unsigned char Configuration() const { return configuration_; }

   // Transactions (Timeout : not for this device)
   Handshake Setup(unsigned char address, const unsigned char* request, size_t size);
   Handshake In(unsigned char address, int endpoint, std::vector<unsigned char>& data, bool& data1);
   Handshake Out(unsigned char address, int endpoint, const unsigned char* data, size_t size, bool data1);

   void SaveState(StateWriter& state) const;
   bool LoadState(StateReader& state);

protected:
   // Request of a SETUP packet (USB §9.3)
   struct Request
   {
      unsigned char type = 0;       // bmRequestType
      unsigned char request = 0;    // bRequest
      uint16_t value = 0;
      uint16_t index = 0;
      uint16_t length = 0;
      bool ToHost() const { return (type & 0x80) != 0; }
      int Kind() const { return (type >> 5) & 3; }        // 0 standard, 1 class, 2 vendor
      int Recipient() const { return type & 0x1F; }        // 0 device, 1 interface, 2 endpoint
   };

   virtual const std::vector<unsigned char>& DeviceDescriptor() const = 0;
   // The configuration descriptor with its interface, class and endpoint descriptors
   virtual const std::vector<unsigned char>& ConfigurationDescriptor() const = 0;
   // A descriptor of an interface (GET_DESCRIPTOR to an interface : the HID and report descriptors). False : STALL.
   virtual bool InterfaceDescriptor(uint16_t value, uint16_t index, std::vector<unsigned char>& descriptor)
   {
      (void)value; (void)index; (void)descriptor;
      return false;
   }
   // A class or vendor request : the data of its IN data stage in 'in' ; 'out' the data of its OUT data stage. False :
   // STALL.
   virtual bool ClassRequest(const Request& request, const std::vector<unsigned char>& out, std::vector<unsigned char>& in)
   {
      (void)request; (void)out; (void)in;
      return false;
   }
   // Endpoints 1-15, configured : Ack with 'data', or Nak when it has nothing to send / take
   virtual Handshake EndpointIn(int endpoint, std::vector<unsigned char>& data)
   {
      (void)endpoint; (void)data;
      return Handshake::Stall;
   }
   virtual Handshake EndpointOut(int endpoint, const unsigned char* data, size_t size)
   {
      (void)endpoint; (void)data; (void)size;
      return Handshake::Stall;
   }
   // The device is back to its default state (bus reset) ; configured (SET_CONFIGURATION, 0 : deconfigured)
   virtual void OnReset() {}
   virtual void OnConfiguration() {}
   // State of the derived device
   virtual void SaveDeviceState(StateWriter& state) const { (void)state; }
   virtual bool LoadDeviceState(StateReader& state) { (void)state; return true; }

   static constexpr unsigned int kMaxPacket0 = 8;   // bMaxPacketSize0 of a low speed device (USB §5.5.3)

private:
   // Stage of the control transfer in progress (USB §8.5.3)
   enum class Stage
   {
      Idle,
      DataIn,        // data to the host, then an OUT status
      DataOut,       // data from the host, then an IN status
      StatusIn,      // no data stage : an IN status
      Stalled        // the request is not supported : every IN / OUT on endpoint 0 is stalled until the next SETUP
   };

   // A standard request : false : STALL
   bool StandardRequest(const Request& request, std::vector<unsigned char>& in);
   bool Answer(std::vector<unsigned char>& in, const std::vector<unsigned char>& out);
   bool Endpoint(int endpoint, bool in) const;   // an endpoint of the configuration

   unsigned char address_ = 0;
   int pending_address_ = -1;                    // SET_ADDRESS waiting for its status stage
   unsigned char configuration_ = 0;
   Stage stage_ = Stage::Idle;
   Request request_;
   std::vector<unsigned char> in_data_;          // data stage to the host
   size_t in_pos_ = 0;
   bool in_short_sent_ = false;                  // a short packet ended the data stage
   std::vector<unsigned char> out_data_;         // data stage from the host
   bool toggle0_ = true;                         // next toggle of the data stage on endpoint 0
   bool toggle_in_[kMaxEndpoints] = {};          // next DATA1 of each IN endpoint
   bool toggle_out_[kMaxEndpoints] = {};         // DATA1 expected on each OUT endpoint
   bool halt_in_[kMaxEndpoints] = {};
   bool halt_out_[kMaxEndpoints] = {};
};
