#pragma once

class ExpansionPort;

// A card plugged into the expansion connector of the CPC (50 pins on the 464 / 6128, same signals on the Plus).
//
// The card sees what a real card sees on the connector and acts only through its pins, by way of the
// ExpansionPort it is plugged into (docs/PERIPHERALS.md in SugarboxV2) :
// - CPC to card : A0-A15 and D0-D7 on I/O writes (IoWrite), /M1 (M1), the interrupt acknowledge (/M1 and /IORQ
//   low together, InterruptAcknowledge), CURSOR from the CRTC (Cursor), /RESET (Reset), the 4 MHz clock (Tick).
// - card to CPC : D0-D7 on I/O reads (IoRead) and during the interrupt acknowledge, /INT (a level, held through
//   ExpansionPort::SetInt until the card releases it) and /NMI (ExpansionPort::PulseNmi : the Z80A takes /NMI on
//   its falling edge).
class IExpansionDevice
{
public:
   // An I/O window the card decodes : the card is called for every address with (address & mask) == value.
   struct IoRange
   {
      unsigned short mask;
      unsigned short value;
   };

   // A Tick() result meaning "never call me again" : a card without its own clock.
   static constexpr unsigned int kNoClock = 0xFFFFFFFF;

   virtual ~IExpansionDevice() = default;

   // Short identifier, stable across versions (configuration files, saved states).
   virtual const char* Id() const = 0;
   // Name shown to the user.
   virtual const char* Name() const = 0;

   // The I/O windows the card decodes. The port builds its decode table from them when the card is plugged : the
   // card is only called for addresses in one of them, and must still check the whole address itself.
   virtual int IoRanges(const IoRange** ranges) const = 0;

   // Plugged into / unplugged from a port. A card is powered by the CPC : plugging it is its power on.
   virtual void Plugged(ExpansionPort* port) { port_ = port; PowerOn(); }
   virtual void Unplugged() { port_ = nullptr; }

   // Power on : the state of the card when the CPC is switched on (also when it is plugged).
   virtual void PowerOn() = 0;
   // /RESET pin : the reset button or the reset of the CPC. The card keeps what a real one keeps.
   virtual void Reset() {}

   // 4 MHz clock. Returns the number of ticks before the next call, kNoClock when the card has no clock.
   virtual unsigned int Tick() { return kNoClock; }

   // I/O write (OUT) on an address of one of the card's windows.
   virtual void IoWrite(unsigned short /*address*/, unsigned char /*data*/) {}
   // I/O read (IN) on an address of one of the card's windows. Returns true when the card drives the data bus.
   virtual bool IoRead(unsigned short /*address*/, unsigned char& /*data*/) { return false; }

   // Opcode fetch (/M1 low with /MREQ).
   virtual void M1() {}
   // Interrupt acknowledge (/M1 low with /IORQ), in every interrupt mode. A card that asserts /INT answers with the
   // byte it puts on the data bus (the vector in IM 2) and returns true.
   virtual bool InterruptAcknowledge(unsigned char& /*vector*/) { return false; }

   // CURSOR output of the CRTC, one pulse each time it is active.
   virtual void Cursor() {}

protected:
   ExpansionPort* port_ = nullptr;
};
