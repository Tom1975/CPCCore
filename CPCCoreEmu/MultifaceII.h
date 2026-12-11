#pragma once
#include "IExpansionDevice.h"

// Multiface II (Romantic Robot), on the expansion connector.
//
// 8 KB ROM at #0000-#1FFF and 8 KB RAM at #2000-#3FFF, served while the card is paged in : it then asserts ROMDIS and
// RAMDIS on the page #0000-#3FFF (whatever the lower ROM state) and drives the bus from its own memory.
// - Paging latch : set on the /M1 of the NMI response that follows the STOP button, or by OUT #FEE8 ; cleared by
//   OUT #FEEA and by /RESET.
// - STOP button : latches the request and pulls /NMI ; the Z80A answers with an /M1 cycle, the card pages in, and the
//   fetch at #0066 reads its ROM.
// - The card keeps a copy of the write-only registers of the CPC in its RAM (it decodes the OUTs to the Gate Array,
//   the CRTC, the PPI control and the upper ROM selection) : its software restores them when it returns.
//
// PROVISIONAL (RealCpc README, 1 bis, P15) : no measure on a real card.
// - The "invisible" mode (OUT #FEE8 ignored after a return from the card, until the next STOP) is not modelled :
//   the card stays visible.
// - The STOP button does nothing while the card is paged in.
// - The I/O decode of the snooped registers uses the whole high byte (#7Fxx, #BCxx, #BDxx, #F7xx, #DFxx).
class MultifaceII : public IExpansionDevice
{
public:
   static constexpr unsigned int kMemorySize = 0x4000;
   static constexpr unsigned short kRamStart = 0x2000;

   MultifaceII();

   const char* Id() const override { return "multiface2"; }
   const char* Name() const override { return "Multiface II"; }
   const char* Description() const override { return "8 KB ROM, 8 KB RAM and a STOP button (NMI) : freezes the running program"; }
   int IoRanges(const IoRange** ranges) const override;

   void PowerOn() override;
   void Reset() override;

   void IoWrite(unsigned short address, unsigned char data) override;
   void NmiAcknowledge() override;
   bool GetMemoryWindow(int page, MemoryWindow& window) const override;

   // STOP button (key "Stop"), pressed through EmulatorEngine::PressDeviceButton. False when it does nothing (card
   // unplugged or already paged in).
   int Buttons(const Button** buttons) const override;
   bool PressButton(const std::string& key) override;
   bool Stop();

   bool IsPagedIn() const { return paged_in_; }
   bool IsStopPending() const { return stop_pending_; }
   // ROM (#0000-#1FFF) then RAM (#2000-#3FFF), as the CPU sees them when the card is paged in
   unsigned char* GetMemory() { return memory_; }
   const unsigned char* GetMemory() const { return memory_; }

   // State restore
   void SetState(bool paged_in, bool stop_pending);

protected:
   void SetPagedIn(bool paged_in);

   unsigned char memory_[kMemorySize];
   bool paged_in_;
   bool stop_pending_;
};
