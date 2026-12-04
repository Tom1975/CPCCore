#pragma once

/*
 * (C) Copyright 2017 Thomas GUILLEMIN
 * 
 * 
 *
 */

#include "YMZ294.h"
#include "Z84C30.h"
#include "IExpansionDevice.h"
#include "ExpansionPort.h"

// PlayCity : a Z84C30 CTC and two YMZ294 on the expansion connector.
// - CTC channel 0 clocks the YMZ294s, its trigger is the 4 MHz clock ;
// - channel 1 : trigger from CURSOR (CRTC), output on /NMI ;
// - channel 2 cascades into channel 3 ;
// - the interrupts of the four channels go to /INT, the CTC answers the acknowledge with its vector.
class PlayCity : public IExpansionDevice
{
   friend class MachineState;

public:
   explicit PlayCity(SoundMixer *sound_hub);
   virtual ~PlayCity(void);

   const char* Id() const override { return "playcity"; }
   const char* Name() const override { return "PlayCity"; }
   const char* Description() const override { return "2 x YMZ294 and a Z84C30 CTC (#F880-#F98x) : 6 more sound channels"; }
   Category GetCategory() const override { return Category::Sound; }
   int IoRanges(const IoRange** ranges) const override;

   void PowerOn() override;
   void Reset() override;
   unsigned int Tick() override;
   void IoWrite(unsigned short address, unsigned char data) override;
   bool IoRead(unsigned short address, unsigned char& data) override;
   bool InterruptAcknowledge(unsigned char& vector) override;
   void Cursor() override;

   Z84C30* GetCtc() {return &z84c30_;}

   // /INT follows the interrupt pending flip-flops of the CTC
   class IntLine : public IClockable
   {
   public:
      explicit IntLine(PlayCity* playcity) : playcity_(playcity) {}
      unsigned int Tick() override { playcity_->UpdateInt(); return 1; }
      PlayCity* playcity_;
   };
   // ZC/TO1 is wired to /NMI
   class NmiLine : public IClockable
   {
   public:
      explicit NmiLine(PlayCity* playcity) : playcity_(playcity) {}
      unsigned int Tick() override { if (playcity_->port_ != nullptr) playcity_->port_->PulseNmi(); return 1; }
      PlayCity* playcity_;
   };

   class TRG0 : public IClockable
   {
   public:
      TRG0(PlayCity* playcity) :playcity_(playcity){};
      virtual unsigned int Tick() { playcity_->drop_next_tick_ = true; return 1; };
      PlayCity* playcity_;
   };

protected:

   // A Playcity is :
   // - 1 Z84C30
   Z84C30 z84c30_;
   // - 2 YMZ294
   YMZ294 ymz294_1_;
   YMZ294 ymz294_2_;

   void UpdateInt();

   TRG0 trg0_;
   IntLine int_line_;
   NmiLine nmi_line_;
   bool trg0_update_;
   // ClockLine : 
   // z84 -> both clk of ymz294
   CClockLine inner_line_;
   CClockLine inner_line_channel_23_;

   // Shall the next YMZ tick be dropped (due to TRG0) ?
   bool drop_next_tick_;

   // YMZ count to avoid multiple & useless calls
   int next_call_ymz_;
};

