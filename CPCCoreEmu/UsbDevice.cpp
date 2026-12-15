#include "stdafx.h"
#include "UsbDevice.h"

#include <algorithm>

#include "StateStream.h"

namespace
{
   // Standard requests (USB §9.4, table 9-4)
   enum StandardRequestCode : unsigned char
   {
      GET_STATUS = 0x00,
      CLEAR_FEATURE = 0x01,
      SET_FEATURE = 0x03,
      SET_ADDRESS = 0x05,
      GET_DESCRIPTOR = 0x06,
      GET_CONFIGURATION = 0x08,
      SET_CONFIGURATION = 0x09,
      GET_INTERFACE = 0x0A,
      SET_INTERFACE = 0x0B,
   };
   constexpr uint16_t kEndpointHalt = 0;
   constexpr uint16_t kRemoteWakeup = 1;
}

void UsbDevice::BusReset()
{
   address_ = 0;
   pending_address_ = -1;
   configuration_ = 0;
   stage_ = Stage::Idle;
   in_data_.clear();
   out_data_.clear();
   in_pos_ = 0;
   in_short_sent_ = false;
   toggle0_ = true;
   for (int i = 0; i < kMaxEndpoints; i++)
      toggle_in_[i] = toggle_out_[i] = halt_in_[i] = halt_out_[i] = false;
   OnReset();
}

bool UsbDevice::Endpoint(int endpoint, bool in) const
{
   // The endpoint descriptors of the configuration (USB §9.6.4 : bEndpointAddress, bit 7 IN)
   const std::vector<unsigned char>& config = ConfigurationDescriptor();
   for (size_t at = 0; at + 2 < config.size() && config[at] >= 2; at += config[at])
   {
      if (config[at + 1] == 0x05 && (config[at + 2] & 0x0F) == endpoint && ((config[at + 2] & 0x80) != 0) == in)
         return true;
   }
   return false;
}

///////////////////////////////////////////////////
// Transactions

UsbDevice::Handshake UsbDevice::Setup(unsigned char address, const unsigned char* data, size_t size)
{
   // A SETUP packet is 8 bytes : any other length is a damaged packet, not answered (USB §8.5.3)
   if (address != address_ || size != 8)
      return Handshake::Timeout;
   request_.type = data[0];
   request_.request = data[1];
   request_.value = static_cast<uint16_t>(data[2] | (data[3] << 8));
   request_.index = static_cast<uint16_t>(data[4] | (data[5] << 8));
   request_.length = static_cast<uint16_t>(data[6] | (data[7] << 8));
   // A new SETUP ends any control transfer in progress ; the data stage starts with DATA1
   in_data_.clear();
   out_data_.clear();
   in_pos_ = 0;
   in_short_sent_ = false;
   pending_address_ = -1;
   toggle0_ = true;
   if (!request_.ToHost() && request_.length > 0)
   {
      stage_ = Stage::DataOut;
      return Handshake::Ack;
   }
   std::vector<unsigned char> in;
   if (!Answer(in, out_data_))
   {
      stage_ = Stage::Stalled;
      return Handshake::Ack;
   }
   if (request_.ToHost() && request_.length > 0)
   {
      if (in.size() > request_.length) in.resize(request_.length);
      in_data_ = in;
      stage_ = Stage::DataIn;
   }
   else
   {
      stage_ = Stage::StatusIn;
   }
   return Handshake::Ack;
}

UsbDevice::Handshake UsbDevice::In(unsigned char address, int endpoint, std::vector<unsigned char>& data, bool& data1)
{
   data.clear();
   if (address != address_)
      return Handshake::Timeout;
   if (endpoint == 0)
   {
      switch (stage_)
      {
      case Stage::DataIn:
      {
         // Packets of bMaxPacketSize0, a short (or empty) one when the data ends before wLength (USB §5.5.3)
         const size_t size = std::min<size_t>(kMaxPacket0, in_data_.size() - in_pos_);
         data.assign(in_data_.begin() + in_pos_, in_data_.begin() + in_pos_ + size);
         in_pos_ += size;
         if (size < kMaxPacket0) in_short_sent_ = true;
         data1 = toggle0_;
         toggle0_ = !toggle0_;
         return Handshake::Ack;
      }
      case Stage::DataOut:
      {
         // The status stage of a request with OUT data : the request is carried out now
         std::vector<unsigned char> in;
         if (!Answer(in, out_data_))
         {
            stage_ = Stage::Stalled;
            return Handshake::Stall;
         }
         data1 = true;
         stage_ = Stage::Idle;
         return Handshake::Ack;
      }
      case Stage::StatusIn:
         // Empty DATA1 ; the new address is taken after it (USB §9.4.6)
         data1 = true;
         if (pending_address_ >= 0) address_ = static_cast<unsigned char>(pending_address_);
         pending_address_ = -1;
         stage_ = Stage::Idle;
         return Handshake::Ack;
      default:
         return Handshake::Stall;
      }
   }
   if (endpoint < 0 || endpoint >= kMaxEndpoints || configuration_ == 0 || !Endpoint(endpoint, true)
       || halt_in_[endpoint])
      return Handshake::Stall;
   const Handshake handshake = EndpointIn(endpoint, data);
   if (handshake != Handshake::Ack)
   {
      data.clear();
      return handshake;
   }
   data1 = toggle_in_[endpoint];
   toggle_in_[endpoint] = !toggle_in_[endpoint];
   return Handshake::Ack;
}

UsbDevice::Handshake UsbDevice::Out(unsigned char address, int endpoint, const unsigned char* data, size_t size,
                                    bool data1)
{
   if (address != address_)
      return Handshake::Timeout;
   if (endpoint == 0)
   {
      switch (stage_)
      {
      case Stage::DataIn:
         // The status stage of a request with IN data
         stage_ = Stage::Idle;
         return Handshake::Ack;
      case Stage::DataOut:
         // A packet with the toggle of the previous one is a retry : acknowledged, not kept (USB §8.6.2)
         if (data1 == toggle0_)
         {
            out_data_.insert(out_data_.end(), data, data + size);
            if (out_data_.size() > request_.length) out_data_.resize(request_.length);
            toggle0_ = !toggle0_;
         }
         return Handshake::Ack;
      default:
         return Handshake::Stall;
      }
   }
   if (endpoint < 0 || endpoint >= kMaxEndpoints || configuration_ == 0 || !Endpoint(endpoint, false)
       || halt_out_[endpoint])
      return Handshake::Stall;
   if (data1 != toggle_out_[endpoint])
      return Handshake::Ack;
   const Handshake handshake = EndpointOut(endpoint, data, size);
   if (handshake == Handshake::Ack) toggle_out_[endpoint] = !toggle_out_[endpoint];
   return handshake;
}

///////////////////////////////////////////////////
// Requests

bool UsbDevice::Answer(std::vector<unsigned char>& in, const std::vector<unsigned char>& out)
{
   if (request_.Kind() == 0)
      return StandardRequest(request_, in);
   return ClassRequest(request_, out, in);
}

bool UsbDevice::StandardRequest(const Request& request, std::vector<unsigned char>& in)
{
   const int endpoint = request.index & 0x0F;
   const bool endpoint_in = (request.index & 0x80) != 0;
   const bool endpoint_known = endpoint == 0 || Endpoint(endpoint, endpoint_in);
   switch (request.request)
   {
   case GET_STATUS:
      if (request.Recipient() == 2)
      {
         if (!endpoint_known) return false;
         const bool halted = endpoint != 0 && (endpoint_in ? halt_in_[endpoint] : halt_out_[endpoint]);
         in = { static_cast<unsigned char>(halted ? 1 : 0), 0 };
         return true;
      }
      in = { 0, 0 };   // bus powered, remote wakeup off
      return request.Recipient() <= 1;
   case CLEAR_FEATURE:
   case SET_FEATURE:
      if (request.Recipient() == 2 && request.value == kEndpointHalt && endpoint_known)
      {
         if (endpoint != 0)
         {
            const bool halt = request.request == SET_FEATURE;
            (endpoint_in ? halt_in_ : halt_out_)[endpoint] = halt;
            // Clearing the halt starts the endpoint again at DATA0 (USB §9.4.5)
            if (!halt) (endpoint_in ? toggle_in_ : toggle_out_)[endpoint] = false;
         }
         return true;
      }
      return request.Recipient() == 0 && request.value == kRemoteWakeup;
   case SET_ADDRESS:
      if (request.Recipient() != 0 || request.value > 127) return false;
      pending_address_ = request.value;
      return true;
   case GET_DESCRIPTOR:
   {
      if (request.Recipient() == 1)
         return InterfaceDescriptor(request.value, request.index, in);
      const int type = request.value >> 8;
      const int index = request.value & 0xFF;
      if (type == 1 && index == 0) in = DeviceDescriptor();
      else if (type == 2 && index == 0) in = ConfigurationDescriptor();
      else return false;   // no string descriptors
      return true;
   }
   case GET_CONFIGURATION:
      in = { configuration_ };
      return true;
   case SET_CONFIGURATION:
   {
      const std::vector<unsigned char>& config = ConfigurationDescriptor();
      if (request.value != 0 && (config.size() < 6 || request.value != config[5])) return false;
      configuration_ = static_cast<unsigned char>(request.value);
      // Every endpoint of the configuration starts at DATA0, not halted (USB §9.1.1.5)
      for (int i = 0; i < kMaxEndpoints; i++)
         toggle_in_[i] = toggle_out_[i] = halt_in_[i] = halt_out_[i] = false;
      OnConfiguration();
      return true;
   }
   case GET_INTERFACE:
      if (configuration_ == 0) return false;
      in = { 0 };
      return true;
   case SET_INTERFACE:
      return configuration_ != 0 && request.value == 0;
   default:
      return false;
   }
}

///////////////////////////////////////////////////
// State

void UsbDevice::SaveState(StateWriter& state) const
{
   state.U8(address_);
   state.U32(static_cast<uint32_t>(pending_address_ + 1));
   state.U8(configuration_);
   state.U8(static_cast<unsigned int>(stage_));
   const unsigned char request[8] = { request_.type, request_.request,
                                      static_cast<unsigned char>(request_.value), static_cast<unsigned char>(request_.value >> 8),
                                      static_cast<unsigned char>(request_.index), static_cast<unsigned char>(request_.index >> 8),
                                      static_cast<unsigned char>(request_.length), static_cast<unsigned char>(request_.length >> 8) };
   state.Bytes(request, sizeof request);
   state.Bytes(in_data_);
   state.U32(in_pos_);
   state.Bool(in_short_sent_);
   state.Bytes(out_data_);
   state.Bool(toggle0_);
   for (int i = 0; i < kMaxEndpoints; i++)
   {
      state.Bool(toggle_in_[i]);
      state.Bool(toggle_out_[i]);
      state.Bool(halt_in_[i]);
      state.Bool(halt_out_[i]);
   }
   SaveDeviceState(state);
}

bool UsbDevice::LoadState(StateReader& state)
{
   const unsigned int address = state.U8();
   const int pending = static_cast<int>(state.U32()) - 1;
   const unsigned int configuration = state.U8();
   const unsigned int stage = state.U8();
   const std::vector<unsigned char> request = state.Bytes();
   std::vector<unsigned char> in_data = state.Bytes();
   const size_t in_pos = static_cast<size_t>(state.U32());
   const bool in_short_sent = state.Bool();
   std::vector<unsigned char> out_data = state.Bytes();
   const bool toggle0 = state.Bool();
   bool toggles[kMaxEndpoints][4];
   for (auto& endpoint : toggles)
      for (bool& value : endpoint) value = state.Bool();
   if (!state.Ok() || address > 127 || pending > 127 || stage > static_cast<unsigned int>(Stage::Stalled)
       || request.size() != 8 || in_pos > in_data.size())
      return false;
   address_ = static_cast<unsigned char>(address);
   pending_address_ = pending;
   configuration_ = static_cast<unsigned char>(configuration);
   stage_ = static_cast<Stage>(stage);
   request_.type = request[0];
   request_.request = request[1];
   request_.value = static_cast<uint16_t>(request[2] | (request[3] << 8));
   request_.index = static_cast<uint16_t>(request[4] | (request[5] << 8));
   request_.length = static_cast<uint16_t>(request[6] | (request[7] << 8));
   in_data_ = std::move(in_data);
   in_pos_ = in_pos;
   in_short_sent_ = in_short_sent;
   out_data_ = std::move(out_data);
   toggle0_ = toggle0;
   for (int i = 0; i < kMaxEndpoints; i++)
   {
      toggle_in_[i] = toggles[i][0];
      toggle_out_[i] = toggles[i][1];
      halt_in_[i] = toggles[i][2];
      halt_out_[i] = toggles[i][3];
   }
   return LoadDeviceState(state) && state.Ok();
}
