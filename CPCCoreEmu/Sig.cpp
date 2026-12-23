#include "stdafx.h"
#include "Sig.h"
#include "CRTC.h"
#include "VGA.h"
#include "Z80_Full.h"
#include "Asic.h"


#define LOG(str) \
   if (log_) log_->WriteLog (str);
#define LOGEOL if (log_) log_->EndOfLine ();
#define LOGB(str) \
   if (log_) log_->WriteLogByte (str);


CSig::CSig(void) : interrupt_io_data_(0xFF), plus_(false)
{
   log_ = NULL;
   h_sync_ = false;
   v_sync_ = false;
   dispen_ = false;
   req_int_ = req_nmi_ = false;
   int_delay_ = 0;
   irq_ack_hold_ = 0;
   irq_ack_raster_ = false;
   dma_vector_pending_ = false;
   int_ = 0;
   nmi_ = 0;
   hsync_raise_ = false;
   hsync_fall_ = false;

   expansion_port_ = &no_card_port_;
   expansion_vector_ = 0xFF;

   printer_port_ = NULL;
   int_is_raster_ = false;
   int_is_gate_array_ = false;
}


CSig::~CSig(void)
{
}

void CSig::Reset ()
{
   h_sync_on_begining_of_line_ = false;
   pri_changed_ = false;
   h_sync_ = h_sync_wr_ = false;
   v_sync_ = v_sync_wr_ = false;
   dispen_ = false;
   req_int_ = req_nmi_ = false;
   int_delay_ = 0;
   irq_ack_hold_ = 0;
   irq_ack_raster_ = false;
   dma_vector_pending_ = false;
   int_ = 0;
   nmi_ = 0;
   hsync_raise_ = false;
   hsync_fall_ = hsync_fall_wr_ = false;;

   z80_->Reset();

   fdc_->Reset ();
   vga_->Reset ();
   crtc_->Reset ();
   ppi_->Reset ();

}

// This method propagate signal, so they can be used by other components
void CSig::Propagate()
{

   int_ |= req_int_;
   req_int_ = false;
   if (int_delay_ != 0 && --int_delay_ == 0)
      int_ = true;
   if (irq_ack_hold_ != 0)
      --irq_ack_hold_;

   nmi_ |= req_nmi_;
   req_nmi_ = false;

   // /INT of the expansion connector : a level, held low by the cards until they are acknowledged
   if (expansion_port_->IntActive())
      int_ = true;

   // /INT of the ASIC : a level, low while one of the request flip-flops of the DMA channels (DCSR D6-D4) is set
   // (Arnold V 2.7 : "it will continue to interrupt until it is acknowledged")
   // During an acknowledge, until the vector is read (AcqIntVector), the request being served is not a new one : the
   // flip-flop it comes from is only reset then. int_ is a latch here, it would bring the INT back after the handler.
   if (plus_ && !dma_vector_pending_ && (memory_->GetDCSR() & 0x70) != 0)
      int_ = true;

   // ctrl_int
   /*if (req_int_)
   {
      int_ = true;
      req_int_ = false;
   }
   // NMI
   if (req_nmi_)
   {
      nmi_ = true;
      req_nmi_ = false;
   }*/

}

void CSig::InStart(unsigned short address)
{
   expansion_port_->IoReadStart(address);
}

bool CSig::ExpansionWait() const
{
   return expansion_port_->WaitActive();
}

void CSig::M1()
{
   // The Z80A calls M1 on the /M1 cycle of its NMI response only
   expansion_port_->NmiAcknowledge();
}

// INT from the GATE ARRAY, seen by the Z80A from the T-state 'from_t_state' of this microsecond (1 : the next one,
// as req_int_). Propagate runs after the Z80A on each T-state.
void CSig::InterruptRaster(unsigned char from_t_state)
{
   if (from_t_state > 1)
      int_delay_ = from_t_state;
   else
      req_int_ = 1;
   int_is_raster_ = true;
}

void CSig::AcqInt (bool vector_now)
{
   // /M1 and /IORQ low : the cards that hold /INT answer, in every interrupt mode (the byte is used in IM 0 / IM 2)
   expansion_vector_ = expansion_port_->InterruptAcknowledge();

   req_int_ = false;
   int_ = 0;

   if (plus_)
   {
      // Interrupt controller of the ASIC (Arnold V 2.7). Four request flip-flops : the raster one (int_is_raster_,
      // set by the GATE ARRAY, seen once its delay is over) and the three of the DMA channels (DCSR D6-D4). The
      // acknowledge (/M1 and /IORQ low) samples a fixed priority encoder, raster > DMA 2 > DMA 1 > DMA 0 : its
      // output gives the bits 2-1 of the vector (raster 11, DMA 2 00, DMA 1 01, DMA 0 10) and resets the
      // flip-flop of that source only (a DMA one when IVR D0 = 0). Another request still set keeps /INT low
      // (Propagate) : it is served after the EI of the handler. Sonic GX : the DMA 0 INT (end of the screen)
      // comes 1 us before the DMA 1 one, both are served, PRI then DMA 2, 1, 0 when they come together.
      // The DMA side of the encoder is read when the Z80 reads the vector (AcqIntVector, rising edge of T3 of the
      // IM 2 acknowledge, after T2 and the two Tw), not on T1 : RealCpc P42 / P43 (6128 Plus, 2026-12-23), with the
      // 3 channels the Z80 acknowledges when the INT of channel 0 comes, about 2 us before the one of channel 2, and
      // reads the vector of channel 2. PROVISIONAL (RealCpc README 1 bis, P43) : the raster request is still taken
      // on T1 (the IRQACK hold of the GATE ARRAY needs it there) ; IM 0 / IM 1 read the DMA flags on T1 too.
      unsigned char dcsr = memory_->GetDCSR();
      const bool raster = int_is_raster_ && int_delay_ == 0;
      irq_ack_raster_ = raster;
      if (raster)
      {
         // IVR with the source 11, #00 with the ASIC locked (as GateArray::RequestRasterInterrupt)
         interrupt_io_data_ = vga_->unlocked_ ? ((memory_->GetIVR() & 0xF8) | 0x6) : 0x00;
         dcsr |= 0x80;
         int_is_raster_ = false;
         vga_->interrupt_counter_ &= 0x1F;
      }
      else
      {
         dcsr &= ~0x80;
         dma_vector_pending_ = true;
      }
      memory_->SetDCSR(dcsr);
      if (vector_now)
         AcqIntVector();
   }
   else
   {
      irq_ack_raster_ = int_is_raster_;
      if (int_is_raster_)
         vga_->interrupt_counter_ &= 0x1F;
   }

}

void CSig::AcqIntVector ()
{
   if (!dma_vector_pending_)
      return;
   dma_vector_pending_ = false;
   // DMA 2 (D4), then DMA 1 (D5), then DMA 0 (D6) : the flags as they are when the vector is read
   unsigned char dcsr = memory_->GetDCSR();
   for (int channel = 2; channel >= 0; --channel)
   {
      const unsigned char flag = 0x40 >> channel;
      if (dcsr & flag)
      {
         const unsigned char ivr = memory_->GetIVR();
         interrupt_io_data_ = (ivr & 0xF8) | ((2 - channel) << 1);
         if ((ivr & 1) == 0)
         {
            dcsr &= ~flag;
            memory_->SetDCSR(dcsr);
         }
         break;
      }
   }
}

void CSig::Out (unsigned short Addr_P, unsigned char Data_P, unsigned int t_state)
{

   address_ = Addr_P;
   data_ = Data_P;
   address_bus_->SetBus (address_);
   // The CRTC is not wired to RD / WR : A14 = 0 selects it and A9 is its R/W line (5.1). An OUT on &BExx / &BFxx (A9 = 1)
   // is a read for it : would it drive the data bus against the Z80A ? On a real CRTC 1, PALA14 / PALA14B (2026-11-19) saw
   // the RAM configuration written on &3Fxx spoiled by R15, P10 (p10pal.asm, 2026-12-02, same CPC) saw the byte of the
   // Z80A taken as is. No model explains both : nothing forced, the PAL takes the byte of the Z80A as on CRTC 0 and 2
   // (test Compendium_5.DISABLED_Crtc1DrivesTheBusOnAnOutToItsReadPort, RealCpc/README.md, P10, low priority).
   data_bus_->SetBus (data_);

   // Is it a PPI call ?
   if ( ((address_ &0x0800) ==0x0000 )
      )   {
      ppi_->DataWrite (&data_, (address_>>8)&0x3);
   }
   if ( fdc_present_ &&
         ( ((address_ &0x0581) ==0x0000 )
         ||((address_ &0x0580) ==0x0000 )
         ||((address_ &0x0581) ==0x0101 )
         ||((address_ &0x0581) ==0x0100 ))
      )
   {
      fdc_->Out (address_, data_);
   }


   if (plus_)
   {
      asic_->Out(Addr_P, Data_P, t_state);
   }
   else
   {
      if (((address_ & 0x4300) == 0x0000)
         || ((address_ & 0x4300) == 0x0100)
         )
      {
         crtc_->Out(address_, data_, t_state);
      }

      if (((address_ & 0xC000) == 0x4000)
         || ((address_ & 0x8000) == 0x0000)
         || ((address_ & 0x2000) == 0)
         )
      {
         vga_->TickIO();
      }
   }

   // Magnum Light Phaser

   // Is there something on the expansion port ?
   expansion_port_->IoWrite(Addr_P, Data_P);

   // Printer port ?
   if (( address_ & 0x1000) == 0x0000)
   {
      // Printer latch (74LS273) : clocked by the OUT
      if ( printer_port_ != NULL )
      {
         printer_port_->Write ( Data_P );
      }

   }
   //IORW = false;
}


void CSig::In (unsigned char* a, unsigned char b, unsigned char c, bool int_mode_0)
{
   unsigned short address_ = b<<8|c;
   bool found = false;

   *a = 0xFF;

   // Est-ce un composant actif ?
   if ( ((b &0x08) ==0x00 )
      && (int_mode_0 == false)
      )
   {
      // Non, Action
      *a = data_;
      ppi_->DataRead ( a, b&0x3);

      found = true;
   }
   if (fdc_present_ &&
         ( ((address_ &0x0581) ==0x0000 )
         ||((address_ &0x0581) ==0x0100 )
         ||((address_ &0x0581) ==0x0101 )
         )
      && (int_mode_0 == false)
      )
   {
      *a = fdc_->In ( address_ );
      found = true;
   }
   // CRTC : selected by A14 = 0, its R/W line is A9 (no RD / WR, compendium 5.1 : select and write on A9 = 0,
   // status and read on A9 = 1). It drives the data bus only for A9 = 1 : an IN on &BCxx / &BDxx leaves the bus
   // to the other circuits, as the PPI with A11 = 0 (acid, ppi.dsk, "ppi i/o decode (f5xx)" : port B reads the
   // same with A14 = 0 or 1).
   if ((b &0x40) ==0x00 && (b & 0x02) == 0x02 && (int_mode_0 == false))
   {
      *a = crtc_->In ( address_ );
      found = true;
   }
   if (plus_ && (int_mode_0 == false))
   {
       data_bus_->SetBus( (unsigned char)memory_->GetLastValueRead()  ); // 0x76 on 464 / 0x79 on 6128 todo
      asic_->In(a, address_);
   }
   else if (int_mode_0 == false && (address_ & 0xC000) == 0x4000 && (*a & 0xC0) != 0xC0)
   {
      // GATE ARRAY 40010 : its registers are strobed by A15 = 0, A14 = 1, IORQ low and M1 high, neither RD nor WR
      // (40010-simplified, sheet Registers, U401) : an IN that selects it gives it the byte on the data bus, as a
      // write. Measured on a real CPC (UnitTests/RealCpc/README.md, T1, 2026-11-18) : IN A,(C) with BC = &7400 reads
      // the PSG register 0 (#4C) through the PPI port A, and the border turns bright red. Compendium 4.4 says the
      // opposite ("une lecture sur ce circuit n'est pas prise en compte"). The RAM configuration (#C0 to #FF) is
      // decoded by the PAL of the 6128, not by the 40010 : not known, a read leaves it (and an IN that reads nothing,
      // the bus at #FF, then has no effect).
      address_bus_->SetBus(address_);
      data_bus_->SetBus(*a);
      vga_->TickIO();
   }

   if (int_mode_0 == false)
      expansion_port_->IoRead(address_, *a);
   else
   {
      // IM 0 : the Z80A executes the byte on the data bus during the acknowledge (/M1 and /IORQ low). The ASIC of
      // the Plus drives its vector byte there on every acknowledge, whatever the interrupt mode it does not know
      // (AcqInt : IVR with the source bits, #00 while it is locked) : a NOP after a reset, not the RST #38 of the
      // pull-ups of the CPC (Roudoudou atboot.cpr : "Testing Interrupt Mode IM 00" on a real 6128 Plus). The
      // cards of the expansion connector pull it low too.
      if (plus_)
         *a = interrupt_io_data_;
      *a &= expansion_vector_;
   }

   // Traces
   if (!found)
   {
      LOG ( "IN : ");
      LOGB( b);
      LOGB( c);
      LOG ( " -> Ret : ");
      LOGB( *a);
      LOGEOL
   }

}
