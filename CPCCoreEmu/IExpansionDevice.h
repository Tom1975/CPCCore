#pragma once

#include "IDevice.h"

class ExpansionPort;

// A card plugged into the expansion connector of the CPC (50 pins on the 464 / 6128, same signals on the Plus).
//
// The card sees what a real card sees on the connector and acts only through its pins, by way of the
// ExpansionPort it is plugged into (docs/PERIPHERALS.md in SugarboxV2) :
// - CPC to card : A0-A15 and D0-D7 on I/O writes (IoWrite), /M1 of the NMI response (NmiAcknowledge), the interrupt
//   acknowledge (/M1 and /IORQ low together, InterruptAcknowledge), CURSOR from the CRTC (Cursor), /RESET (Reset),
//   the 4 MHz clock (Tick).
// - card to CPC : /WAIT (ExpansionPort::SetWait : the Z80A stays in its I/O cycle while it is held), SOUND
//   (SoundLevel), D0-D7 on I/O reads (IoRead) and during the interrupt acknowledge, /INT (a level, held through
//   ExpansionPort::SetInt until the card releases it), /NMI (ExpansionPort::PulseNmi : the Z80A takes /NMI on
//   its falling edge), ROMDIS and RAMDIS with the memory the card drives instead (GetMemoryWindow, read again by
//   the port on ExpansionPort::UpdateMemory).
class IExpansionDevice : public IDevice
{
public:
   // An I/O window the card decodes : the card is called for every address with (address & mask) == value.
   struct IoRange
   {
      unsigned short mask;
      unsigned short value;
   };

   // A 16 KB page of the memory map while the card asserts ROMDIS / RAMDIS there.
   // - ROMDIS : the internal ROM enabled on this page (lower ROM, upper ROM, cartridge) does not drive the bus ;
   // - RAMDIS : the internal RAM of this page is not selected, neither on reads nor on writes ;
   // the card drives the reads it takes over from 'read' and receives the writes on 'write' (nullptr : the writes are
   // lost), from the offset 'write_from' in the page (below it, the card has ROM that ignores /WR).
   // A card that gates RAMDIS with /RD (the M4 Board in its NMI mode) asserts it on the reads only : 'ram_dis_on_writes'
   // false, the writes go to the internal RAM.
   struct MemoryWindow
   {
      bool rom_dis = false;
      bool ram_dis = false;
      bool ram_dis_on_writes = true;
      unsigned char* read = nullptr;
      unsigned char* write = nullptr;
      unsigned short write_from = 0;
      // Filled by the port, not by the card : ROMDIS and RAMDIS are two lines, each from the first card of the chain
      // that asserts it ; 'rom_read' is what the card on ROMDIS drives, 'read' / 'write' the card on RAMDIS.
      unsigned char* rom_read = nullptr;
   };

   // A Tick() result meaning "never call me again" : a card without its own clock.
   static constexpr unsigned int kNoClock = 0xFFFFFFFF;

   // Identifier, name, description, category, machines and settings : IDevice.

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
   // Start of an I/O read (T2 : /IORQ and /RD low, the address on the bus) : a slow card asserts /WAIT here, the data
   // is read once it is released (IoRead).
   virtual void IoReadStart(unsigned short /*address*/) {}
   // I/O read (IN) on an address of one of the card's windows. Returns true when the card drives the data bus.
   virtual bool IoRead(unsigned short /*address*/, unsigned char& /*data*/) { return false; }

   // /M1 cycle of the NMI response (the opcode fetch the Z80A makes before jumping to #0066). The other opcode
   // fetches are not forwarded : no card needs them yet, and they would cost a call per instruction.
   virtual void NmiAcknowledge() {}
   // Interrupt acknowledge (/M1 low with /IORQ), in every interrupt mode. A card that asserts /INT answers with the
   // byte it puts on the data bus (the vector in IM 2) and returns true.
   virtual bool InterruptAcknowledge(unsigned char& /*vector*/) { return false; }

   // ROMDIS / RAMDIS on the page 'page' (0 : #0000-#3FFF ... 3 : #C000-#FFFF). False when the card asserts neither.
   virtual bool GetMemoryWindow(int /*page*/, MemoryWindow& /*window*/) const { return false; }

   // CURSOR output of the CRTC, one pulse each time it is active.
   virtual void Cursor() {}

   // SOUND pin : an analog output of the card, mixed by the amplifier of the CPC (both channels, as the PSG mono).
   // HasSound : the card drives the pin (the port mixes it while such a card is plugged) ; SoundLevel : its level
   // now, -1 .. 1 (0 : silence).
   virtual bool HasSound() const { return false; }
   virtual double SoundLevel() const { return 0.0; }

protected:
   ExpansionPort* port_ = nullptr;
};
