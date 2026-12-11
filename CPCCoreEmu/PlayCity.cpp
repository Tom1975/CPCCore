#include "stdafx.h"
#include "PlayCity.h"

//#define YMZ_CALL 32
#define YMZ_CALL (16>>CLOCK_DIV)


// &F884/&F984 (ymz294_1_) are the right channels, &F888/&F988 the left.
PlayCity::PlayCity(SoundMixer *sound_hub) : ymz294_1_(YMZ294::RIGHT, sound_hub), ymz294_2_(YMZ294::LEFT, sound_hub),
   trg0_(this), int_line_(this), nmi_line_(this)
{
   // Set the clk from ymz294's to output of CTC channel 0
   inner_line_.AddComponent(&ymz294_1_);
   inner_line_.AddComponent(&ymz294_2_);

   // The interrupts of every channel go to /INT
   // Channel 0 => YMZ294
   z84c30_.Init(Z84C30::CHANNEL_0, &trg0_, &int_line_);
   // Channel 1 => NMI
   z84c30_.Init(Z84C30::CHANNEL_1, &nmi_line_, &int_line_);
   // Channel 2 => Channel 3
   inner_line_channel_23_.AddComponent(z84c30_.GetCounter(Z84C30::CHANNEL_3));
   z84c30_.Init(Z84C30::CHANNEL_2, &inner_line_channel_23_, &int_line_);
   // Channel 3 has no ZC/TO pin : only its interrupt
   z84c30_.Init(Z84C30::CHANNEL_3, nullptr, &int_line_);
   drop_next_tick_ = false;
   trg0_update_ = false;
   // Tick() decrements this before testing it against 0, so leaving it
   // uninitialised here is fatal rather than merely untidy: starting from 0 it
   // goes straight to -1 and can never come back, and the two YMZ294s are then
   // never clocked at all -- PlayCity stays completely silent for the whole
   // session.
   next_call_ymz_ = YMZ_CALL;
}


PlayCity::~PlayCity(void)
{
}

int PlayCity::IoRanges(const IoRange** ranges) const
{
   // 1111 100x 1000 xxxx : &F880-&F88F and &F980-&F98F
   static const IoRange kRanges[] = { { 0xFEF0, 0xF880 } };
   *ranges = kRanges;
   return 1;
}

void PlayCity::PowerOn()
{
   drop_next_tick_ = false;
   trg0_update_ = false;
   Reset();
}

// /RESET of the bus goes to the CTC and to the YMZ294s
void PlayCity::Reset()
{
   z84c30_.HardReset();
   ymz294_1_.Reset();
   ymz294_2_.Reset();

   next_call_ymz_ = 1;
   UpdateInt();
}

void PlayCity::UpdateInt()
{
   if (port_ != nullptr) port_->SetInt(this, z84c30_.InterruptPending());
}

bool PlayCity::InterruptAcknowledge(unsigned char& vector)
{
   const bool answered = z84c30_.InterruptAcknowledge(vector);
   if (answered) UpdateInt();
   return answered;
}

void PlayCity::Cursor()
{
   // CURSOR is the trigger of channel 1
   z84c30_.channel_[1].Trg(true);
   z84c30_.channel_[1].Trg(false);
}

unsigned int PlayCity::Tick()
{
   // Channel 0 Trigger is set to 4Mhz clock
   if (!drop_next_tick_)
   {
      --next_call_ymz_;
      if (next_call_ymz_ == 0)
      {
         ymz294_1_.Tick();
         ymz294_2_.Tick();

         next_call_ymz_ = YMZ_CALL;
      }
   }
   else
   {
      drop_next_tick_ = false;
   }
   z84c30_.channel_[0].Trg(trg0_update_);
   trg0_update_ = !trg0_update_;
   return z84c30_.Tick();
}

void PlayCity::IoWrite(unsigned short address, unsigned char data)
{
   // 1111 100x 1000 xxxx
   // F880 -> F883 = Z84C30
   if ((address & 0xFEFF) == 0xF880)
   {
      z84c30_.Out(0, data);
   }
   else if ((address & 0xFEFF) == 0xF881)
   {
      z84c30_.Out(1, data);
   }
   else if ((address & 0xFEFF) == 0xF882)
   {
      z84c30_.Out(2, data);
   }
   else if ((address & 0xFEFF) == 0xF883)
   {
      z84c30_.Out(3, data);
   }
   // YMZ294 : Write (F884 = right, F888 = left)
   else if ((address & 0xFFFF) == 0xF884)
   {
       ymz294_1_.Access( &data, 0x2, 0);
   }
   else if ((address & 0xFFFF) == 0xF888)
   {
      ymz294_2_.Access( &data, 0x2, 0);
   }
   // YMZ : Select (F984  = right, F988 = left)
   else if ((address & 0xFFFF) == 0xF984)
   {
      ymz294_1_.Access( &data, 0x3, 0);
   }
   else if ((address & 0xFFFF) == 0xF988)
   {
      ymz294_2_.Access( &data, 0x3, 0);
   }
}

bool PlayCity::IoRead(unsigned short address, unsigned char& data)
{
   // Only the CTC can be read : the YMZ294 has no read line
   if ((address & 0xFEFC) == 0xF880)
   {
      z84c30_.In(&data, address & 0x3);
      return true;
   }
   return false;
}
