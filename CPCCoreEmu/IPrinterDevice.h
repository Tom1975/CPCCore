#pragma once

class PrinterPort;

// A device plugged into the printer connector of the CPC (Centronics subset, docs/PERIPHERALS.md in SugarboxV2).
//
// It sees what a real device sees on the connector : the data pins D0-D7 and /STROBE, driven by the printer latch of
// the CPC (PrinterPort), and answers on BUSY. ACK and the other Centronics lines are not wired on the CPC.
class IPrinterDevice
{
public:
   virtual ~IPrinterDevice() = default;

   // Short identifier, stable across versions (configuration files, saved states).
   virtual const char* Id() const = 0;
   // Name shown to the user.
   virtual const char* Name() const = 0;

   // Plugged into / unplugged from the connector. The device has its own power : plugging it does not power it on.
   virtual void Plugged(PrinterPort* port) { port_ = port; }
   virtual void Unplugged() { port_ = nullptr; }

   // Power on (switch of the device).
   virtual void PowerOn() {}

   // Levels on the connector after each write of the printer latch : data pins D0-D7, and /STROBE (true : low,
   // active).
   virtual void Pins(unsigned char data, bool strobe) = 0;
   // The same levels after a state restore : no edge to act on. By default, as Pins.
   virtual void SyncPins(unsigned char data, bool strobe) { Pins(data, strobe); }

   // BUSY (true : high, the device cannot take a byte).
   virtual bool Busy() const { return false; }

protected:
   PrinterPort* port_ = nullptr;
};
