#pragma once

#include <cstdint>

class StateWriter;
class StateReader;

// Dallas DS12885 real time clock (MC146818 compatible), the clock of the SYMBiFACE II : 14 registers and 114 bytes of
// RAM kept by its battery, a 32.768 kHz crystal.
//
// From the MC146818 / DS12885 data sheets :
// - registers 0-9 : seconds, seconds alarm, minutes, minutes alarm, hours, hours alarm, day of the week (1 = Sunday),
//   date, month, year ; in BCD or binary (register B bit 2, DM) and 12 / 24 hours (B bit 1 ; 12 hours : bit 7 of the
//   hours = PM). The chip counts in the format it is set to : changing DM or 24/12 does not convert the registers ;
// - register A : bit 7 UIP (read only), bits 6-4 DV (010 : the oscillator on and the countdown chain counting ; 11x :
//   the chain held in reset, the first update 500 ms after it is released), bits 3-0 RS (rate of the periodic flag,
//   taken from the chain : 0 none, 1 256 Hz, 2 128 Hz, 3-15 32768 >> (RS - 1) Hz) ;
// - register B : SET (no update, UIE cleared), PIE, AIE, UIE, SQWE, DM, 24/12, DSE ;
// - register C (read only, cleared by its read) : IRQF, PF, AF, UF ; register D : VRT (battery good), read as #80 ;
// - the update cycle, once a second when the chain rolls over (SET = 0) : the time advances a second (date, month and
//   year with the leap years of 2000-2099), UF is set, AF if the alarm registers match (C0-FF : any value) ; UIP is
//   high in the last 244 us before it.
// Model : the countdown chain is a 15-bit counter of the 32.768 kHz clock, stepped by 8 counts on each call of
// Tick (every 1/4096 s = 244 us : the UIP window is the last step before the roll over). The update cycle is done at
// once at the roll over (the chip takes up to 2 ms, UIP covers it).
//
// PROVISIONAL (RealCpc README, 1 bis, P29) : DSE (daylight saving) not modelled ; the square wave not modelled ; the
// periodic flag resolved to 244 us (rates above 4096 Hz set it on every step).
class Ds12885
{
public:
   static constexpr int kRegisters = 128;
   static constexpr int kFirstRam = 14;
   static constexpr int kTicksPerSecond = 4096;

   enum Register
   {
      kSeconds = 0, kSecondsAlarm, kMinutes, kMinutesAlarm, kHours, kHoursAlarm, kDayOfWeek, kDate, kMonth, kYear,
      kA, kB, kC, kD
   };
   static constexpr uint8_t kUip = 0x80;
   static constexpr uint8_t kSet = 0x80, kPie = 0x40, kAie = 0x20, kUie = 0x10, kDm = 0x04, k24h = 0x02;
   static constexpr uint8_t kIrqf = 0x80, kPf = 0x40, kAf = 0x20, kUf = 0x10;

   // Contents of a new battery : the registers A, B, D of the data sheet defaults (A = #26 : 32.768 kHz, 1024 Hz ;
   // B = #02 : BCD, 24 hours), the time 2000-01-01 00:00:00, the RAM at 0
   Ds12885();

   // The time of the host clock (what the battery kept counting while the emulator was off), written in the format
   // the registers are set to. day_of_week : 1 = Sunday
   void SetTime(int year, int month, int date, int hours, int minutes, int seconds, int day_of_week);

   uint8_t Read(int address);
   void Write(int address, uint8_t data);
   // Without the side effect of a read (register C kept)
   uint8_t Peek(int address) const { return address == kA ? A() : regs_[address & 0x7F]; }

   // One step of 1/4096 s
   void Tick();
   // The /IRQ pin (active : true)
   bool Irq() const { return (regs_[kC] & kIrqf) != 0; }

   void SaveState(StateWriter& state) const;
   bool LoadState(StateReader& state);

private:
   uint8_t A() const;
   bool Counting() const { return (regs_[kA] & 0x70) == 0x20; }
   bool ChainInReset() const { return (regs_[kA] & 0x60) == 0x60; }
   void Flag(uint8_t flag);
   void Update();
   // A time register in the current format <-> its value
   int Value(int address) const;
   void SetValue(int address, int value);
   int Hours24() const;
   void SetHours24(int hours);

   uint8_t regs_[kRegisters] = {};
   unsigned int chain_ = 0;     // 32.768 kHz countdown chain, 15 bits
};
