#include "gtest/gtest.h"

#include "TestUtils.h"
#include "AtaDrive.h"
#include "Ds12885.h"
#include "ExpansionPort.h"
#include "MachineState.h"
#include "Motherboard.h"
#include "StateStream.h"
#include "Symbiface2.h"

#include <cstring>
#include <memory>
#include <vector>

// SYMBiFACE II (Symbiface2.h) : its clock (Ds12885.h), its IDE drives (AtaDrive.h) through the ports of the board, its
// PS/2 mouse, its RAM, its state.

namespace
{
// A disk of 'sectors' sectors in memory, each filled with its number
class MemoryDisk : public IHostStorage
{
public:
   explicit MemoryDisk(unsigned int sectors) : data_(static_cast<size_t>(sectors) * kSectorSize)
   {
      for (unsigned int s = 0; s < sectors; s++)
         for (unsigned int i = 0; i < kSectorSize; i++)
            data_[s * kSectorSize + i] = static_cast<unsigned char>((i & 1) ? (s >> 8) : s);
   }
   std::string Describe() const override { return "memory"; }
   bool HasSectors() const override { return true; }
   uint64_t SectorCount() override { return data_.size() / kSectorSize; }
   bool ReadSectors(uint64_t first, unsigned int count, unsigned char* data) override
   {
      if ((first + count) * kSectorSize > data_.size()) return false;
      memcpy(data, &data_[first * kSectorSize], static_cast<size_t>(count) * kSectorSize);
      return true;
   }
   bool WriteSectors(uint64_t first, unsigned int count, const unsigned char* data) override
   {
      if (IsReadOnly() || (first + count) * kSectorSize > data_.size()) return false;
      memcpy(&data_[first * kSectorSize], data, static_cast<size_t>(count) * kSectorSize);
      return true;
   }
   std::vector<unsigned char> data_;
};

int Bcd(int value) { return ((value / 10) << 4) | (value % 10); }

void Seconds(Ds12885& rtc, int seconds)
{
   for (int i = 0; i < seconds * Ds12885::kTicksPerSecond; i++) rtc.Tick();
}

// The board alone, a disk on the master
struct Board
{
   Symbiface2 sf2;
   MemoryDisk* disk = nullptr;
   explicit Board(unsigned int sectors = 2048)
   {
      auto medium = std::make_unique<MemoryDisk>(sectors);
      disk = medium.get();
      EXPECT_TRUE(sf2.SetStorageSetting("Master", "disk.img", std::move(medium)));
      sf2.PowerOn();
   }
   unsigned char In(unsigned short port)
   {
      unsigned char data = 0x55;
      EXPECT_TRUE(sf2.IoRead(port, data)) << std::hex << port;
      return data;
   }
   void Out(unsigned short port, unsigned char data) { sf2.IoWrite(port, data); }
   // LBA28 address, count, command
   void Command(uint32_t lba, unsigned char count, unsigned char command, unsigned char device = 0)
   {
      Out(0xFD0A, count);
      Out(0xFD0B, static_cast<unsigned char>(lba));
      Out(0xFD0C, static_cast<unsigned char>(lba >> 8));
      Out(0xFD0D, static_cast<unsigned char>(lba >> 16));
      Out(0xFD0E, static_cast<unsigned char>(0xE0 | (device << 4) | ((lba >> 24) & 0x0F)));
      Out(0xFD0F, command);
   }
   std::vector<unsigned char> ReadBytes(int count)
   {
      std::vector<unsigned char> bytes;
      for (int i = 0; i < count; i++) bytes.push_back(In(0xFD08));
      return bytes;
   }
};
}  // namespace

// ---------------------------------------------------------------------------------------------------------------------
// DS12885

TEST(Ds12885, BatteryDefaultsAndRam)
{
   Ds12885 rtc;
   EXPECT_EQ(0x26, rtc.Read(Ds12885::kA)) << "32.768 kHz, 1024 Hz";
   EXPECT_EQ(0x02, rtc.Read(Ds12885::kB)) << "BCD, 24 hours";
   EXPECT_EQ(0x80, rtc.Read(Ds12885::kD)) << "VRT : battery good";
   rtc.Write(Ds12885::kD, 0x00);
   rtc.Write(Ds12885::kC, 0xF0);
   EXPECT_EQ(0x80, rtc.Read(Ds12885::kD)) << "read only";
   EXPECT_EQ(0x00, rtc.Read(Ds12885::kC)) << "read only";
   for (int a = Ds12885::kFirstRam; a < Ds12885::kRegisters; a++) rtc.Write(a, static_cast<uint8_t>(a ^ 0x5A));
   for (int a = Ds12885::kFirstRam; a < Ds12885::kRegisters; a++) EXPECT_EQ(a ^ 0x5A, rtc.Read(a)) << a;
   EXPECT_EQ(0x5A ^ 14, rtc.Read(14 + 128)) << "7 address bits";
}

TEST(Ds12885, UpdateCycleOnceASecondWithUipBeforeIt)
{
   Ds12885 rtc;
   rtc.SetTime(2026, 12, 9, 12, 30, 15, 4);
   int uip_steps = 0;
   for (int i = 0; i < Ds12885::kTicksPerSecond; i++)
   {
      if (rtc.Read(Ds12885::kA) & Ds12885::kUip) uip_steps++;
      rtc.Tick();
   }
   EXPECT_EQ(1, uip_steps) << "UIP the last 244 us before the update";
   EXPECT_EQ(Bcd(16), rtc.Read(Ds12885::kSeconds));
   EXPECT_EQ(Ds12885::kUf, rtc.Read(Ds12885::kC) & Ds12885::kUf);
   EXPECT_EQ(0, rtc.Read(Ds12885::kC)) << "cleared by the read";
   EXPECT_FALSE(rtc.Irq()) << "UIE off";

   // SET : no update, UIE cleared, no UIP
   rtc.Write(Ds12885::kB, Ds12885::kSet | Ds12885::kUie | Ds12885::k24h);
   EXPECT_EQ(Ds12885::kSet | Ds12885::k24h, rtc.Read(Ds12885::kB));
   Seconds(rtc, 2);
   EXPECT_EQ(Bcd(16), rtc.Read(Ds12885::kSeconds));
   rtc.Write(Ds12885::kB, Ds12885::k24h | Ds12885::kUie);
   Seconds(rtc, 1);
   EXPECT_EQ(Bcd(17), rtc.Read(Ds12885::kSeconds));
   EXPECT_TRUE(rtc.Irq()) << "UF with UIE : IRQF";
   EXPECT_EQ(Ds12885::kIrqf | Ds12885::kUf, rtc.Read(Ds12885::kC) & (Ds12885::kIrqf | Ds12885::kUf)) << "PF too (1024 Hz)";
   EXPECT_FALSE(rtc.Irq());
}

TEST(Ds12885, CarriesToTheCenturyAndLeapYears)
{
   Ds12885 rtc;
   rtc.SetTime(2099, 12, 31, 23, 59, 59, 5);
   Seconds(rtc, 1);
   EXPECT_EQ(0x00, rtc.Read(Ds12885::kSeconds));
   EXPECT_EQ(0x00, rtc.Read(Ds12885::kMinutes));
   EXPECT_EQ(0x00, rtc.Read(Ds12885::kHours));
   EXPECT_EQ(0x01, rtc.Read(Ds12885::kDate));
   EXPECT_EQ(0x01, rtc.Read(Ds12885::kMonth));
   EXPECT_EQ(0x00, rtc.Read(Ds12885::kYear));
   EXPECT_EQ(6, rtc.Read(Ds12885::kDayOfWeek));
   rtc.SetTime(2024, 2, 28, 23, 59, 59, 4);
   Seconds(rtc, 1);
   EXPECT_EQ(0x29, rtc.Read(Ds12885::kDate)) << "2024 : leap year";
   rtc.SetTime(2026, 2, 28, 23, 59, 59, 7);
   Seconds(rtc, 1);
   EXPECT_EQ(0x01, rtc.Read(Ds12885::kDate));
   EXPECT_EQ(0x03, rtc.Read(Ds12885::kMonth));
}

TEST(Ds12885, BinaryAnd12HoursCountInTheirFormat)
{
   Ds12885 rtc;
   rtc.Write(Ds12885::kB, Ds12885::kDm);   // binary, 12 hours
   rtc.SetTime(2026, 6, 15, 11, 59, 59, 2);
   EXPECT_EQ(11, rtc.Read(Ds12885::kHours));
   EXPECT_EQ(59, rtc.Read(Ds12885::kMinutes));
   Seconds(rtc, 1);
   EXPECT_EQ(0x80 | 12, rtc.Read(Ds12885::kHours)) << "12 PM";
   rtc.SetTime(2026, 6, 15, 23, 59, 59, 2);
   EXPECT_EQ(0x80 | 11, rtc.Read(Ds12885::kHours));
   Seconds(rtc, 1);
   EXPECT_EQ(12, rtc.Read(Ds12885::kHours)) << "12 AM";
   EXPECT_EQ(16, rtc.Read(Ds12885::kDate));
}

TEST(Ds12885, AlarmPeriodicFlagAndChainReset)
{
   Ds12885 rtc;
   rtc.SetTime(2026, 1, 1, 8, 0, 0, 5);
   // Alarm at 08:00:02, then any hour / minute at second 05
   rtc.Write(Ds12885::kSecondsAlarm, 0x02);
   rtc.Write(Ds12885::kMinutesAlarm, 0x00);
   rtc.Write(Ds12885::kHoursAlarm, 0x08);
   Seconds(rtc, 1);
   EXPECT_EQ(0, rtc.Read(Ds12885::kC) & Ds12885::kAf);
   Seconds(rtc, 1);
   EXPECT_EQ(Ds12885::kAf, rtc.Read(Ds12885::kC) & Ds12885::kAf);
   rtc.Write(Ds12885::kSecondsAlarm, 0x05);
   rtc.Write(Ds12885::kMinutesAlarm, 0xC0);
   rtc.Write(Ds12885::kHoursAlarm, 0xFF);
   Seconds(rtc, 3);
   EXPECT_EQ(Ds12885::kAf, rtc.Read(Ds12885::kC) & Ds12885::kAf) << "don't care";

   // Periodic flag at 1024 Hz : every 4 steps of 244 us
   rtc.Read(Ds12885::kC);
   int flags = 0;
   for (int i = 0; i < 64; i++)
   {
      rtc.Tick();
      if (rtc.Read(Ds12885::kC) & Ds12885::kPf) flags++;
   }
   EXPECT_EQ(16, flags);
   // 2 Hz (RS = 15)
   rtc.Write(Ds12885::kA, 0x2F);
   flags = 0;
   for (int i = 0; i < Ds12885::kTicksPerSecond; i++)
   {
      rtc.Tick();
      if (rtc.Read(Ds12885::kC) & Ds12885::kPf) flags++;
   }
   EXPECT_EQ(2, flags);

   // DV = 11x holds the chain ; released : the first update 500 ms later
   const uint8_t seconds = rtc.Read(Ds12885::kSeconds);
   rtc.Write(Ds12885::kA, 0x66);
   Seconds(rtc, 3);
   EXPECT_EQ(seconds, rtc.Read(Ds12885::kSeconds)) << "held";
   rtc.Write(Ds12885::kA, 0x26);
   for (int i = 0; i < Ds12885::kTicksPerSecond / 2 - 1; i++) rtc.Tick();
   EXPECT_EQ(seconds, rtc.Read(Ds12885::kSeconds));
   rtc.Tick();
   EXPECT_NE(seconds, rtc.Read(Ds12885::kSeconds)) << "500 ms";
}

// ---------------------------------------------------------------------------------------------------------------------
// IDE through the ports of the board

TEST(Symbiface2, IdeSignatureAndIdentify)
{
   Board board;
   EXPECT_EQ("1 MB", board.sf2.SettingNote("Master"));
   EXPECT_EQ("no drive", board.sf2.SettingNote("Slave"));
   EXPECT_EQ(AtaDrive::kDrdy | AtaDrive::kDsc, board.In(0xFD0F));
   EXPECT_EQ(AtaDrive::kDrdy | AtaDrive::kDsc, board.In(0xFD06)) << "alternate status";
   EXPECT_EQ(0x01, board.In(0xFD0A));
   EXPECT_EQ(0x01, board.In(0xFD0B));
   EXPECT_EQ(0x00, board.In(0xFD0C));
   // The slave is absent : 0
   board.Out(0xFD0E, 0xB0);
   EXPECT_EQ(0x00, board.In(0xFD0F));
   board.Out(0xFD0E, 0xA0);

   board.Out(0xFD0F, 0xEC);
   EXPECT_EQ(AtaDrive::kDrdy | AtaDrive::kDsc | AtaDrive::kDrq, board.In(0xFD0F));
   const std::vector<unsigned char> id = board.ReadBytes(512);
   EXPECT_EQ(AtaDrive::kDrdy | AtaDrive::kDsc, board.In(0xFD0F)) << "512 bytes : DRQ off";
   auto word = [&id](int w) { return id[2 * w] | (id[2 * w + 1] << 8); };
   EXPECT_EQ(0x0040, word(0));
   EXPECT_EQ(2048, word(60) | (word(61) << 16)) << "LBA sectors";
   EXPECT_EQ(0x0200, word(49) & 0x0200) << "LBA";
   EXPECT_EQ('S', id[2 * 27 + 1]) << "model : the first character in the high byte";
   EXPECT_EQ('U', id[2 * 27]);
   EXPECT_EQ(2, word(1)) << "cylinders : 2048 / (16 x 63)";
}

TEST(Symbiface2, ReadAndWriteSectorsLowByteFirst)
{
   Board board;
   // Sector 300 : bytes 300 & 255, 300 >> 8, ... ; two sectors
   board.Command(300, 2, 0x20);
   std::vector<unsigned char> data = board.ReadBytes(1024);
   EXPECT_EQ(300 & 0xFF, data[0]);
   EXPECT_EQ(300 >> 8, data[1]);
   EXPECT_EQ(301 & 0xFF, data[512]);
   EXPECT_EQ(AtaDrive::kDrdy | AtaDrive::kDsc, board.In(0xFD0F));
   EXPECT_EQ(301 & 0xFF, board.In(0xFD0B)) << "the address of the last sector";

   // Write sector 7, read it back
   board.Command(7, 1, 0x30);
   EXPECT_TRUE(board.In(0xFD0F) & AtaDrive::kDrq);
   for (int i = 0; i < 512; i++) board.Out(0xFD08, static_cast<unsigned char>(i * 3));
   EXPECT_EQ(AtaDrive::kDrdy | AtaDrive::kDsc, board.In(0xFD0F));
   EXPECT_EQ(3, board.disk->data_[7 * 512 + 1]);
   EXPECT_EQ(static_cast<unsigned char>(511 * 3), board.disk->data_[7 * 512 + 511]);
   board.Command(7, 1, 0x20);
   data = board.ReadBytes(512);
   EXPECT_EQ(static_cast<unsigned char>(100 * 3), data[100]);

   // CHS : cylinder 1, head 2, sector 3 = (1 x 16 + 2) x 63 + 2 = 1136
   board.Out(0xFD0A, 1);
   board.Out(0xFD0B, 3);
   board.Out(0xFD0C, 1);
   board.Out(0xFD0D, 0);
   board.Out(0xFD0E, 0xA2);
   board.Out(0xFD0F, 0x20);
   data = board.ReadBytes(2);
   EXPECT_EQ(1136 & 0xFF, data[0]);
   EXPECT_EQ(1136 >> 8, data[1]);
}

TEST(Symbiface2, IdeErrors)
{
   Board board;
   board.Command(5000, 1, 0x20);
   EXPECT_EQ(AtaDrive::kErr, board.In(0xFD0F) & (AtaDrive::kErr | AtaDrive::kDrq)) << "beyond the disk";
   EXPECT_EQ(AtaDrive::kIdnf, board.In(0xFD09));
   board.Out(0xFD0F, 0xC4);
   EXPECT_EQ(AtaDrive::kAbrt, board.In(0xFD09)) << "READ MULTIPLE before SET MULTIPLE MODE";
   board.Out(0xFD0F, 0x55);
   EXPECT_EQ(AtaDrive::kAbrt, board.In(0xFD09)) << "unknown command";
   EXPECT_TRUE(board.In(0xFD0F) & AtaDrive::kErr);
   // SET MULTIPLE 4, READ MULTIPLE of 8 : two blocks
   board.Out(0xFD0A, 4);
   board.Out(0xFD0F, 0xC6);
   EXPECT_EQ(0, board.In(0xFD0F) & AtaDrive::kErr);
   board.Command(10, 8, 0xC4);
   const std::vector<unsigned char> data = board.ReadBytes(8 * 512);
   EXPECT_EQ(17, data[7 * 512]);
   EXPECT_EQ(AtaDrive::kDrdy | AtaDrive::kDsc, board.In(0xFD0F));
   // Read only : WRITE aborted
   board.disk->SetReadOnly(true);
   board.Command(1, 1, 0x30);
   EXPECT_EQ(AtaDrive::kAbrt, board.In(0xFD09));
   // Software reset : BSY while SRST, the signature after
   board.Out(0xFD06, AtaDrive::kSrst);
   EXPECT_EQ(AtaDrive::kBsy, board.In(0xFD0F));
   board.Out(0xFD06, 0);
   EXPECT_EQ(AtaDrive::kDrdy | AtaDrive::kDsc, board.In(0xFD0F));
   EXPECT_EQ(0x01, board.In(0xFD0B));
}

// ---------------------------------------------------------------------------------------------------------------------
// Mouse, clock ports, RAM, state

TEST(Symbiface2, MouseReports)
{
   Board board;
   EXPECT_EQ(0x00, board.In(0xFD10)) << "nothing";
   auto report = [&board]() {
      for (int i = 0; i < Symbiface2::kTicksPerReport; i++) board.sf2.Tick();
   };
   board.sf2.HostMove(5, -3);   // right 5, up 3
   board.sf2.HostButtons(IHostMouse::kLeftButton);
   report();
   EXPECT_EQ(0x40 | 5, board.In(0xFD10));
   EXPECT_EQ(0x80 | 3, board.In(0xFD10));
   EXPECT_EQ(0xC0 | 0x01, board.In(0xFD10));
   EXPECT_EQ(0x00, board.In(0xFD10)) << "end of the report";
   report();
   EXPECT_EQ(0x00, board.In(0xFD10)) << "nothing changed : no report";
   // 40 to the left : -32 then -8 ; a new report only once the previous one is read
   board.sf2.HostMove(-40, 0);
   board.sf2.HostWheel(1);
   report();
   EXPECT_EQ(0x40 | (-32 & 0x3F), board.In(0xFD10));
   report();
   EXPECT_EQ(0x80, board.In(0xFD10));
   EXPECT_EQ(0xC1, board.In(0xFD10));
   EXPECT_EQ(0xE0 | (-1 & 0x1F), board.In(0xFD10)) << "wheel away from the user : negative";
   EXPECT_EQ(0x00, board.In(0xFD10));
   report();
   EXPECT_EQ(0x40 | (-8 & 0x3F), board.In(0xFD10));
}

TEST(Symbiface2, ClockThroughItsPorts)
{
   Board board;
   board.Out(0xFD15, Ds12885::kYear);
   const unsigned char year = board.In(0xFD14);
   EXPECT_GE(year, 0x26) << "the host clock (2026 or later)";
   board.Out(0xFD15, 50);
   board.Out(0xFD14, 0xA5);
   board.Out(0xFD15, 51);
   board.Out(0xFD14, 0x5A);
   board.Out(0xFD15, 50);
   EXPECT_EQ(0xA5, board.In(0xFD14));
   unsigned char data = 0;
   EXPECT_FALSE(board.sf2.IoRead(0xFD15, data)) << "the address register is write only";
   // The clock runs on the ticks of the board
   board.Out(0xFD15, Ds12885::kSeconds);
   const unsigned char seconds = board.In(0xFD14);
   unsigned int ticks = 0;
   for (int i = 0; i < Ds12885::kTicksPerSecond; i++) ticks += board.sf2.Tick();
   EXPECT_EQ(4000000u, ticks) << "4096 steps : one second of 4 MHz";
   EXPECT_NE(seconds, board.In(0xFD14));
}

TEST(Symbiface2, RamExpansionAndStateOnTheMachine)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = new EmulatorEngine();
   display.Init(false);
   display.Show(false);
   machine->SetDirectories(&dirImp);
   machine->SetLog(&log);
   machine->SetConfigurationManager(&conf_manager);
   machine->Init(&display, &soundFactory);
   machine->GetMem()->Initialisation();
   machine->LoadConfiguration("6128", "./TestConf.ini");
   machine->Reinit();
   machine->SetFixedSpeed(true);
   machine->SetSpeedLimit(EmulatorEngine::E_FULL);
   Motherboard* board = machine->GetMotherboard();
   ASSERT_TRUE(board->SetExpansionChain({ "symbiface2" }));
   Symbiface2* sf2 = board->GetSymbiface2();
   EXPECT_EQ(sf2, board->PluggedMouse()) << "the PS/2 mouse gets the host mouse";
   Memory* mem = machine->GetMem();

   // c4 of bank 5 : #4000 shows the block 0 of the bank 5 of the board
   board->GetExpansionPort()->IoWrite(0x7F00, 0xC0 | (5 << 3) | 4);
   mem->Set(0x4000, 0x77);
   EXPECT_EQ(0x77, sf2->Ram().Ram(5)[0]);
   board->GetExpansionPort()->IoWrite(0x7F00, 0xC0);
   EXPECT_NE(0x77, mem->Get(0x4000)) << "c0 : the base RAM";
   // RAM off : the board does not answer
   ASSERT_TRUE(sf2->SetSetting("Ram", "0"));
   board->GetExpansionPort()->IoWrite(0x7F00, 0xC0 | (5 << 3) | 4);
   mem->Set(0x4000, 0x11);
   EXPECT_EQ(0x77, sf2->Ram().Ram(5)[0]);
   ASSERT_TRUE(sf2->SetSetting("Ram", "1"));
   board->GetExpansionPort()->IoWrite(0x7F00, 0xC0 | (5 << 3) | 4);

   // State : the clock RAM, the mouse bytes, the board RAM
   board->GetExpansionPort()->IoWrite(0xFD15, 60);
   board->GetExpansionPort()->IoWrite(0xFD14, 0x3C);
   sf2->HostMove(1, 0);
   for (int i = 0; i < Symbiface2::kTicksPerReport; i++) sf2->Tick();
   std::vector<unsigned char> state;
   ASSERT_TRUE(MachineState::Save(machine, state));
   board->GetExpansionPort()->IoWrite(0xFD14, 0x00);
   sf2->Ram().Ram(5)[0] = 0;
   unsigned char data = 0;
   sf2->IoRead(0xFD10, data);
   ASSERT_TRUE(MachineState::Load(machine, state.data(), state.size()));
   EXPECT_EQ(0x3C, sf2->Rtc().Peek(60));
   EXPECT_EQ(0x77, sf2->Ram().Ram(5)[0]);
   ASSERT_TRUE(sf2->IoRead(0xFD10, data));
   EXPECT_EQ(0x41, data);
   delete machine;
}
