#pragma once

#include "IExpansionDevice.h"

#include <functional>

class IClockable;
class Memory;
class CRTC;
class SoundMixer;
#include "ISound.h"

// The expansion connector of the CPC, with the cards plugged into it.
//
// The cards are daisy-chained : each passes the bus to the next one, so the order of the chain is the order they were
// plugged in. Lines the cards drive :
// - D0-D7 on a read : every card that decodes the address drives the bus. As for the internal chips (Sig.cpp, CRTC 1
//   and the Z80A on an OUT), the low level wins : the byte read is the AND of the drivers, the bus pull-ups give #FF
//   when nobody drives it.
// - /INT : open collector, low while one card at least holds it. CSig::Propagate samples it as the Gate Array INT.
// - /NMI : open collector, the Z80A takes its falling edge : PulseNmi.
// - /WAIT (READY) : open collector, low while one card at least holds it (SetWait). The Z80A samples it with the
//   READY of the GATE ARRAY : an I/O cycle stays in Tw, one microsecond at a time, while a card holds it.
// - SOUND : the analog outputs of the cards, summed into the amplifier of the CPC (an external source of the mixer
//   while a card with a sound output is plugged).
// - ROMDIS / RAMDIS : open collector, asserted by a card on the pages it serves (UpdateMemory). Two cards serving
//   the same page would both drive the bus : the first one in the chain is kept.
//
// A machine without card pays one test on an empty decode table per I/O access, and the run loops do not tick the
// port (HasDevices).
class ExpansionPort : public IExternalSource
{
public:
   static constexpr int kMaxDevices = 8;
   static constexpr unsigned int kNever = 0xFFFFFFFF;

   ExpansionPort();

   // /NMI of the Z80A
   void ConnectNmi(IClockable* nmi_line) { nmi_line_ = nmi_line; }
   // /RESET of the CPC (pin 40) : a card that pulls it low resets the CPC, as its reset button does
   void ConnectReset(std::function<void()> reset_line) { reset_line_ = std::move(reset_line); }
   // Memory map, which ROMDIS / RAMDIS act on
   void ConnectMemory(Memory* memory) { memory_ = memory; }
   // LPEN (pin 47) goes to the LPSTB input of the CRTC
   void ConnectLightPenStrobe(CRTC* crtc) { crtc_ = crtc; }
   // SOUND goes to the amplifier
   void ConnectMixer(SoundMixer* mixer) { mixer_ = mixer; }

   // Plug a card at the end of the chain (hot plug allowed : the card starts from its power on state). False when
   // the chain is full or the card is already plugged.
   bool Plug(IExpansionDevice* device);
   // Unplug a card : the lines it held are released.
   bool Unplug(IExpansionDevice* device);
   bool IsPlugged(const IExpansionDevice* device) const;
   int NbDevices() const { return nb_devices_; }
   IExpansionDevice* Device(int index) const { return (index >= 0 && index < nb_devices_) ? devices_[index] : nullptr; }
   bool HasDevices() const { return nb_devices_ != 0; }

   // Bus cycles, from CSig
   void IoWrite(unsigned short address, unsigned char data)
   {
      const IoEntry& entry = io_table_[address >> 8];
      for (int i = 0; i < entry.nb; i++)
         devices_[entry.index[i]]->IoWrite(address, data);
   }
   // T2 of an I/O read : the cards that decode the address may hold /WAIT before the data is read
   void IoReadStart(unsigned short address)
   {
      const IoEntry& entry = io_table_[address >> 8];
      for (int i = 0; i < entry.nb; i++)
         devices_[entry.index[i]]->IoReadStart(address);
   }
   // data : what the internal chips put on the bus ; the cards that drive it pull bits low
   void IoRead(unsigned short address, unsigned char& data)
   {
      const IoEntry& entry = io_table_[address >> 8];
      for (int i = 0; i < entry.nb; i++)
      {
         unsigned char driven = 0xFF;
         if (devices_[entry.index[i]]->IoRead(address, driven))
            data &= driven;
      }
   }
   // /M1 of the NMI response
   void NmiAcknowledge()
   {
      for (int i = 0; i < nb_devices_; i++)
         devices_[i]->NmiAcknowledge();
   }
   // Interrupt acknowledge : the byte the cards put on the data bus (#FF when none answers)
   unsigned char InterruptAcknowledge();
   // CURSOR pulse from the CRTC
   void Cursor()
   {
      for (int i = 0; i < nb_devices_; i++)
         devices_[i]->Cursor();
   }
   // /RESET
   void Reset();
   // Power on of the CPC, which powers the cards
   void PowerOn();

   // Lines driven by the cards
   void SetInt(const IExpansionDevice* device, bool active);
   bool IntActive() const { return nb_int_ != 0; }
   void PulseNmi();
   // /RESET pulled low by a card (the M4 Board after |M4ROMOFF) : the reset of the CPC, which every card sees too
   void PulseReset()
   {
      if (reset_line_) reset_line_();
   }
   // LPEN : a pulse, the CRTC takes its rising edge
   void PulseLpen();
   // /WAIT (READY), held by a card until it releases it
   void SetWait(const IExpansionDevice* device, bool active);
   bool WaitActive() const { return nb_wait_ != 0; }

   // SOUND (IExternalSource of the mixer) : the sum of the cards
   bool SoundOn() override { return nb_sound_ != 0; }
   double GetSoundVolume() override;
   // A card changed ROMDIS / RAMDIS or the memory it drives : the memory map is rebuilt
   void UpdateMemory();

   // Scheduler : run loops count time from 0 at the start of each slice. Tick runs every card whose deadline is
   // reached ; Rebase moves the deadlines to the start of the next slice.
   void Tick(unsigned int now)
   {
      for (int i = 0; i < nb_devices_; i++)
      {
         if (deadline_[i] <= now)
         {
            const unsigned int next = devices_[i]->Tick();
            deadline_[i] = (next == IExpansionDevice::kNoClock) ? kNever : deadline_[i] + next;
         }
      }
   }
   void Rebase(unsigned int elapsed)
   {
      for (int i = 0; i < nb_devices_; i++)
      {
         if (deadline_[i] != kNever)
            deadline_[i] = (deadline_[i] > elapsed) ? deadline_[i] - elapsed : 0;
      }
   }

private:
   void RebuildDecodeTable();

   struct IoEntry
   {
      unsigned char nb;
      unsigned char index[kMaxDevices];
   };

   IExpansionDevice* devices_[kMaxDevices];
   unsigned int deadline_[kMaxDevices];
   bool int_[kMaxDevices];
   int nb_devices_;
   int nb_int_;

   // Cards to call for each value of A15-A8
   IoEntry io_table_[256];

   IClockable* nmi_line_;
   std::function<void()> reset_line_;
   Memory* memory_;
   CRTC* crtc_ = nullptr;
   SoundMixer* mixer_ = nullptr;
   bool wait_[kMaxDevices] = {};
   int nb_wait_ = 0;
   int nb_sound_ = 0;

   void UpdateSound();
};
