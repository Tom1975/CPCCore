#include "stdafx.h"
#include "Ds12885.h"

#include "StateStream.h"

namespace
{
   constexpr unsigned int kChainSteps = 32768;
   constexpr unsigned int kStep = kChainSteps / Ds12885::kTicksPerSecond;   // 8 counts of 32.768 kHz

   int DaysInMonth(int month, int year)
   {
      static const int kDays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
      if (month == 2 && year % 4 == 0) return 29;   // the leap years of the chip : every fourth year
      return (month >= 1 && month <= 12) ? kDays[month - 1] : 31;
   }
}

Ds12885::Ds12885()
{
   regs_[kA] = 0x26;
   regs_[kB] = k24h;
   regs_[kD] = 0x80;
   SetTime(2000, 1, 1, 0, 0, 0, 7);
}

uint8_t Ds12885::A() const
{
   // UIP : the last step before the roll over of the chain, while it counts and SET is low
   const bool uip = Counting() && (regs_[kB] & kSet) == 0 && chain_ >= kChainSteps - kStep;
   return static_cast<uint8_t>((regs_[kA] & 0x7F) | (uip ? kUip : 0));
}

uint8_t Ds12885::Read(int address)
{
   address &= 0x7F;
   if (address == kA)
      return A();
   const uint8_t data = regs_[address];
   if (address == kC)
      regs_[kC] = 0;   // the flags and /IRQ cleared by the read
   return data;
}

void Ds12885::Write(int address, uint8_t data)
{
   address &= 0x7F;
   switch (address)
   {
   case kA:
   {
      // UIP is read only ; the chain released from reset : the first update 500 ms later
      const bool was_in_reset = ChainInReset();
      regs_[kA] = data & 0x7F;
      if (ChainInReset())
         chain_ = 0;
      else if (was_in_reset)
         chain_ = kChainSteps / 2;
      break;
   }
   case kB:
      // SET clears UIE
      regs_[kB] = (data & kSet) ? static_cast<uint8_t>(data & ~kUie) : data;
      Flag(0);
      break;
   case kC:
   case kD:
      break;   // read only
   default:
      regs_[address] = data;
      break;
   }
}

void Ds12885::Flag(uint8_t flag)
{
   // IRQF : a flag set whose interrupt is enabled
   uint8_t c = static_cast<uint8_t>((regs_[kC] | flag) & (kPf | kAf | kUf));
   const uint8_t enabled = static_cast<uint8_t>(c & regs_[kB] & (kPie | kAie | kUie));
   if (enabled != 0) c |= kIrqf;
   regs_[kC] = c;
}

void Ds12885::Tick()
{
   if (!Counting())
      return;
   const unsigned int before = chain_;
   chain_ += kStep;
   // Periodic flag : the tap of the chain RS selects
   const int rs = regs_[kA] & 0x0F;
   if (rs != 0)
   {
      const unsigned int period = (rs == 1) ? 128 : (rs == 2) ? 256 : (1u << (rs - 1));
      if (period <= kStep || before / period != chain_ / period)
         Flag(kPf);
   }
   if (chain_ >= kChainSteps)
   {
      chain_ -= kChainSteps;
      if ((regs_[kB] & kSet) == 0)
         Update();
   }
}

int Ds12885::Value(int address) const
{
   const int raw = (address == kHours || address == kHoursAlarm) ? (regs_[address] & 0x7F) : regs_[address];
   return (regs_[kB] & kDm) ? raw : ((raw >> 4) * 10 + (raw & 0x0F));
}

void Ds12885::SetValue(int address, int value)
{
   regs_[address] = static_cast<uint8_t>((regs_[kB] & kDm) ? value : (((value / 10) << 4) | (value % 10)));
}

int Ds12885::Hours24() const
{
   const int hours = Value(kHours);
   if (regs_[kB] & k24h)
      return hours;
   const bool pm = (regs_[kHours] & 0x80) != 0;
   return (hours % 12) + (pm ? 12 : 0);
}

void Ds12885::SetHours24(int hours)
{
   if (regs_[kB] & k24h)
   {
      SetValue(kHours, hours);
      return;
   }
   const int twelve = (hours % 12 == 0) ? 12 : hours % 12;
   SetValue(kHours, twelve);
   if (hours >= 12) regs_[kHours] |= 0x80;
}

void Ds12885::SetTime(int year, int month, int date, int hours, int minutes, int seconds, int day_of_week)
{
   SetValue(kSeconds, seconds);
   SetValue(kMinutes, minutes);
   SetHours24(hours);
   SetValue(kDayOfWeek, day_of_week);
   SetValue(kDate, date);
   SetValue(kMonth, month);
   SetValue(kYear, year % 100);
}

void Ds12885::Update()
{
   // One second more, carried to the date
   int seconds = Value(kSeconds) + 1;
   int minutes = Value(kMinutes);
   int hours = Hours24();
   int dow = Value(kDayOfWeek);
   int date = Value(kDate);
   int month = Value(kMonth);
   int year = Value(kYear);
   if (seconds > 59)
   {
      seconds = 0;
      if (++minutes > 59)
      {
         minutes = 0;
         if (++hours > 23)
         {
            hours = 0;
            dow = (dow % 7) + 1;
            if (++date > DaysInMonth(month, year))
            {
               date = 1;
               if (++month > 12)
               {
                  month = 1;
                  year = (year + 1) % 100;
               }
            }
         }
      }
   }
   SetTime(year, month, date, hours, minutes, seconds, dow);

   // Alarm : each alarm register matches its time register, or is a don't care (C0-FF)
   auto match = [this](int alarm, int time) {
      return (regs_[alarm] & 0xC0) == 0xC0 || regs_[alarm] == regs_[time];
   };
   uint8_t flags = kUf;
   if (match(kSecondsAlarm, kSeconds) && match(kMinutesAlarm, kMinutes) && match(kHoursAlarm, kHours))
      flags |= kAf;
   Flag(flags);
}

void Ds12885::SaveState(StateWriter& state) const
{
   state.Bytes(regs_, sizeof regs_);
   state.U32(chain_);
}

bool Ds12885::LoadState(StateReader& state)
{
   const std::vector<unsigned char> regs = state.Bytes();
   const unsigned int chain = static_cast<unsigned int>(state.U32());
   if (!state.Ok() || regs.size() != sizeof regs_ || chain >= kChainSteps)
      return false;
   for (size_t i = 0; i < sizeof regs_; i++) regs_[i] = regs[i];
   chain_ = chain;
   return true;
}
