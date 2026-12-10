#include "gtest/gtest.h"

#include "TestUtils.h"
#include "MachineState.h"
#include "Motherboard.h"
#include "ExpansionPort.h"
#include "PlayCity.h"
#include "SoundMixer.h"
#include "MultifaceII.h"

#include <vector>

// The expansion connector (ExpansionPort) and the cards plugged into it (docs/PERIPHERALS.md in SugarboxV2).

namespace
{

// A card that records what it sees on the connector
class ProbeCard : public IExpansionDevice
{
public:
   ProbeCard(unsigned short mask, unsigned short value, unsigned char answer)
      : range_{ mask, value }, answer_(answer) {}

   const char* Id() const override { return "probe"; }
   const char* Name() const override { return "Probe"; }
   int IoRanges(const IoRange** ranges) const override { *ranges = &range_; return 1; }
   void PowerOn() override { ++power_on_; }
   void Reset() override { ++reset_; }
   void IoWrite(unsigned short address, unsigned char data) override { writes_.push_back((address << 8) | data); }
   bool IoRead(unsigned short address, unsigned char& data) override
   {
      if ((address & range_.mask) != range_.value) return false;
      data = answer_;
      return true;
   }
   bool InterruptAcknowledge(unsigned char& vector) override
   {
      if (!int_) return false;
      vector = answer_;
      int_ = false;
      port_->SetInt(this, false);
      return true;
   }
   void RaiseInt() { int_ = true; port_->SetInt(this, true); }

   IoRange range_;
   unsigned char answer_;
   bool int_ = false;
   int power_on_ = 0;
   int reset_ = 0;
   std::vector<unsigned int> writes_;
};

EmulatorEngine* Boot6128(DirectoriesImp& dirImp, CDisplay& display, Log& log,
                         SoundFactory& soundFactory, ConfigurationManager& conf_manager)
{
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
   for (int i = 0; i < 100; ++i)
      machine->RunTimeSlice();
   return machine;
}

void Poke(EmulatorEngine* machine, unsigned short address, const std::vector<unsigned char>& bytes)
{
   for (size_t i = 0; i < bytes.size(); ++i)
      machine->GetMem()->Set(static_cast<unsigned short>(address + i), bytes[i]);
}

// IM 2 program : CTC channel 0 of the PlayCity in timer mode with its interrupt, vector #10, I = #80.
// - #8010 -> #4100 : increments (#9000), EI, RETI ;
// - #80FF / #8100 -> #4200 : EI, RET, for the Gate Array interrupts (the bus reads #FF when no card answers).
void LoadCtcInterruptProgram(EmulatorEngine* machine)
{
   Poke(machine, 0x4000, {
      0xF3,                   // DI
      0xED, 0x5E,             // IM 2
      0x3E, 0x80,             // LD A,#80
      0xED, 0x47,             // LD I,A
      0x01, 0x80, 0xF8,       // LD BC,#F880 : CTC channel 0
      0x3E, 0x10,             // LD A,#10 : vector
      0xED, 0x79,             // OUT (C),A
      0x3E, 0x85,             // LD A,#85 : interrupt, timer, prescaler 16, time constant follows, control word
      0xED, 0x79,             // OUT (C),A
      0x3E, 0x20,             // LD A,#20 : time constant
      0xED, 0x79,             // OUT (C),A
      0xFB,                   // EI
      0x18, 0xFE              // JR $
   });
   Poke(machine, 0x4100, { 0x21, 0x00, 0x90, 0x34, 0xFB, 0xED, 0x4D });   // LD HL,#9000 : INC (HL) : EI : RETI
   Poke(machine, 0x4200, { 0xFB, 0xC9 });                               // EI : RET
   Poke(machine, 0x8010, { 0x00, 0x41 });
   Poke(machine, 0x80FF, { 0x00, 0x42 });
   Poke(machine, 0x9000, { 0x00 });
}

// Runs the program from #4000 (the state save brings the Z80A to an instruction boundary first)
void RunFrom4000(EmulatorEngine* machine, int slices)
{
   std::vector<unsigned char> state;
   ASSERT_TRUE(MachineState::Save(machine, state));
   machine->GetProc()->pc_ = 0x4000;
   for (int i = 0; i < slices; ++i)
      machine->RunTimeSlice();
}

}  // namespace

TEST(ExpansionPort, NoCardLeavesTheBusAlone)
{
   ExpansionPort port;
   EXPECT_FALSE(port.HasDevices());
   unsigned char data = 0x5A;
   port.IoRead(0xF880, data);
   EXPECT_EQ(0x5A, data);
   EXPECT_EQ(0xFF, port.InterruptAcknowledge());
   EXPECT_FALSE(port.IntActive());
}

TEST(ExpansionPort, CardSeesOnlyItsWindows)
{
   ExpansionPort port;
   ProbeCard card(0xFF00, 0xF800, 0x12);
   ASSERT_TRUE(port.Plug(&card));
   EXPECT_EQ(1, card.power_on_);

   port.IoWrite(0xF8AA, 0x01);
   port.IoWrite(0xF9AA, 0x02);   // A8 differs : not for this card
   port.IoWrite(0x7F00, 0x03);
   ASSERT_EQ(1u, card.writes_.size());
   EXPECT_EQ(0xF8AA01u, card.writes_[0]);

   unsigned char data = 0xFF;
   port.IoRead(0xF800, data);
   EXPECT_EQ(0x12, data);
   data = 0xFF;
   port.IoRead(0xF900, data);
   EXPECT_EQ(0xFF, data);
}

TEST(ExpansionPort, TwoCardsDrivingTheBusGiveTheirAnd)
{
   ExpansionPort port;
   ProbeCard first(0xFF00, 0xF800, 0xF0);
   ProbeCard second(0xFF00, 0xF800, 0x3C);
   ASSERT_TRUE(port.Plug(&first));
   ASSERT_TRUE(port.Plug(&second));

   unsigned char data = 0xFF;
   port.IoRead(0xF800, data);
   EXPECT_EQ(0x30, data);

   // The internal chips' byte is part of the AND too
   data = 0x7F;
   port.IoRead(0xF800, data);
   EXPECT_EQ(0x30, data);
}

TEST(ExpansionPort, UnpluggingReleasesTheCardAndItsInt)
{
   ExpansionPort port;
   ProbeCard card(0xFF00, 0xF800, 0x12);
   ASSERT_TRUE(port.Plug(&card));
   EXPECT_FALSE(port.Plug(&card));   // already plugged

   card.RaiseInt();
   EXPECT_TRUE(port.IntActive());

   ASSERT_TRUE(port.Unplug(&card));
   EXPECT_FALSE(port.IntActive());
   EXPECT_FALSE(port.HasDevices());

   card.writes_.clear();
   port.IoWrite(0xF800, 0x01);
   EXPECT_TRUE(card.writes_.empty());
}

TEST(ExpansionPort, IntIsHeldUntilAcknowledged)
{
   ExpansionPort port;
   ProbeCard quiet(0xFF00, 0xF800, 0x22);
   ProbeCard caller(0xFF00, 0xF900, 0x44);
   ASSERT_TRUE(port.Plug(&quiet));
   ASSERT_TRUE(port.Plug(&caller));

   caller.RaiseInt();
   EXPECT_TRUE(port.IntActive());
   // Only the card that holds /INT answers
   EXPECT_EQ(0x44, port.InterruptAcknowledge());
   EXPECT_FALSE(port.IntActive());
   EXPECT_EQ(0xFF, port.InterruptAcknowledge());
}

TEST(ExpansionPort, ChainIsLimited)
{
   ExpansionPort port;
   std::vector<ProbeCard> cards(ExpansionPort::kMaxDevices + 1, ProbeCard(0xFF00, 0xF800, 0));
   for (int i = 0; i < ExpansionPort::kMaxDevices; ++i)
      EXPECT_TRUE(port.Plug(&cards[i]));
   EXPECT_FALSE(port.Plug(&cards[ExpansionPort::kMaxDevices]));
}

TEST(ExpansionPort, ResetAndPowerOnReachTheCards)
{
   ExpansionPort port;
   ProbeCard card(0xFF00, 0xF800, 0);
   ASSERT_TRUE(port.Plug(&card));
   port.Reset();
   port.PowerOn();
   EXPECT_EQ(1, card.reset_);
   EXPECT_EQ(2, card.power_on_);
}

TEST(ExpansionPort, PlayCityCtcIsReadThroughTheConnector)
{
   ExpansionPort port;
   SoundMixer mixer;
   PlayCity playcity(&mixer);
   ASSERT_TRUE(port.Plug(&playcity));

   // Channel 1 : counter mode, time constant #42, read back before any trigger
   port.IoWrite(0xF881, 0x45);   // counter mode, time constant follows, control word
   port.IoWrite(0xF881, 0x42);
   unsigned char data = 0xFF;
   port.IoRead(0xF881, data);
   EXPECT_NE(0xFF, data) << "the CTC did not drive the bus";

   // The YMZ294s cannot be read : the bus stays as the CPC left it
   data = 0xA5;
   port.IoRead(0xF884, data);
   EXPECT_EQ(0xA5, data);
}

TEST(ExpansionPort, PlayCityCtcInterruptGivesItsVectorInIm2)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = Boot6128(dirImp, display, log, soundFactory, conf_manager);

   ASSERT_TRUE(machine->GetMotherboard()->GetExpansionPort()->Plug(machine->GetMotherboard()->GetPlayCity()));
   LoadCtcInterruptProgram(machine);
   RunFrom4000(machine, 20);

   const unsigned char count = machine->GetMem()->Get(0x9000);
   delete machine;
   // 512 µs per interrupt (prescaler 16, time constant 32, 4 MHz) : many of them in 20 slices
   EXPECT_GT(count, 10) << "the CTC interrupt did not reach its handler through vector #10";
}

TEST(ExpansionPort, WithoutPlayCityTheProgramGetsNoCtcInterrupt)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = Boot6128(dirImp, display, log, soundFactory, conf_manager);

   LoadCtcInterruptProgram(machine);
   RunFrom4000(machine, 20);

   const unsigned char count = machine->GetMem()->Get(0x9000);
   delete machine;
   EXPECT_EQ(0, count);
}

TEST(ExpansionPort, HotPlugAndUnplugWhileRunning)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = Boot6128(dirImp, display, log, soundFactory, conf_manager);
   ExpansionPort* port = machine->GetMotherboard()->GetExpansionPort();
   PlayCity* playcity = machine->GetMotherboard()->GetPlayCity();

   LoadCtcInterruptProgram(machine);
   RunFrom4000(machine, 5);
   EXPECT_EQ(0, machine->GetMem()->Get(0x9000));

   // Plugged while running : powered on, the CTC is not programmed yet ; run the program again
   ASSERT_TRUE(port->Plug(playcity));
   RunFrom4000(machine, 20);
   const unsigned char with_card = machine->GetMem()->Get(0x9000);
   EXPECT_GT(with_card, 10);

   // Unplugged : the count stops and /INT is released
   ASSERT_TRUE(port->Unplug(playcity));
   EXPECT_FALSE(port->IntActive());
   for (int i = 0; i < 20; ++i)
      machine->RunTimeSlice();
   EXPECT_EQ(with_card, machine->GetMem()->Get(0x9000));
   delete machine;
}

// ---------------------------------------------------------------------------------------------------------------------
// Multiface II

TEST(ExpansionPort, MultifaceKeepsACopyOfTheWriteOnlyRegisters)
{
   ExpansionPort port;
   MultifaceII mf2;
   ASSERT_TRUE(port.Plug(&mf2));
   const unsigned char* m = mf2.GetMemory();

   port.IoWrite(0x7F00, 0x05);   // pen 5
   port.IoWrite(0x7F00, 0x4B);   // its colour
   port.IoWrite(0x7F00, 0x10);   // border
   port.IoWrite(0x7F00, 0x54);
   port.IoWrite(0x7F00, 0x8D);   // ROM configuration and mode
   port.IoWrite(0x7F00, 0xC4);   // RAM configuration
   port.IoWrite(0xBC00, 0x0C);   // CRTC R12
   port.IoWrite(0xBD00, 0x30);
   port.IoWrite(0xF700, 0x82);   // PPI control
   port.IoWrite(0xDF00, 0x07);   // upper ROM 7

   EXPECT_EQ(0x10, m[0x3FCF]);
   EXPECT_EQ(0x4B, m[0x3F95]);
   EXPECT_EQ(0x54, m[0x3FD0]);
   EXPECT_EQ(0x8D, m[0x3FEF]);
   EXPECT_EQ(0xC4, m[0x3FFF]);
   EXPECT_EQ(0x0C, m[0x3CFF]);
   EXPECT_EQ(0x30, m[0x3DBC]);
   EXPECT_EQ(0x82, m[0x37FF]);
   EXPECT_EQ(0x07, m[0x3AAC]);
   EXPECT_FALSE(mf2.IsPagedIn());
}

TEST(ExpansionPort, MultifacePagedInServesTheFirstPageWhateverTheLowerRom)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = Boot6128(dirImp, display, log, soundFactory, conf_manager);
   ExpansionPort* port = machine->GetMotherboard()->GetExpansionPort();
   MultifaceII* mf2 = machine->GetMotherboard()->GetMultiface();
   Memory* mem = machine->GetMem();

   mem->SetInfROMConnected(false);
   mem->Set(0x0000, 0x11);
   mem->Set(0x2000, 0x22);
   ASSERT_TRUE(port->Plug(mf2));
   EXPECT_EQ(0x11, mem->Get(0x0000)) << "plugged but not paged in : the CPC RAM";

   port->IoWrite(0xFEE8, 0);
   ASSERT_TRUE(mf2->IsPagedIn());
   EXPECT_EQ(mf2->GetMemory()[0x0000], mem->Get(0x0000)) << "RAMDIS : the card's ROM";
   mem->Set(0x0000, 0x33);   // its ROM ignores /WR
   mem->Set(0x2000, 0x44);   // its RAM takes it
   EXPECT_EQ(0xF3, mem->Get(0x0000));
   EXPECT_EQ(0x44, mem->Get(0x2000));
   EXPECT_EQ(0x44, mf2->GetMemory()[0x2000]);

   mem->SetInfROMConnected(true);
   EXPECT_EQ(0xF3, mem->Get(0x0000)) << "ROMDIS : the card's ROM, not the lower ROM";
   EXPECT_EQ(0x44, mem->Get(0x2000));

   port->IoWrite(0xFEEA, 0);
   EXPECT_FALSE(mf2->IsPagedIn());
   mem->SetInfROMConnected(false);
   EXPECT_EQ(0x11, mem->Get(0x0000));
   EXPECT_EQ(0x22, mem->Get(0x2000)) << "RAMDIS kept the CPC RAM from being written";

   // Unplugged while paged in : ROMDIS / RAMDIS are released
   port->IoWrite(0xFEE8, 0);
   ASSERT_TRUE(port->Unplug(mf2));
   EXPECT_EQ(0x11, mem->Get(0x0000));
   delete machine;
}

TEST(ExpansionPort, MultifaceStopButtonRunsItsRom)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = Boot6128(dirImp, display, log, soundFactory, conf_manager);
   MultifaceII* mf2 = machine->GetMotherboard()->GetMultiface();
   ASSERT_TRUE(machine->GetMotherboard()->GetExpansionPort()->Plug(mf2));

   Poke(machine, 0x4000, { 0x31, 0x00, 0x80, 0x18, 0xFE });   // LD SP,#8000 : JR $
   RunFrom4000(machine, 5);
   EXPECT_TRUE(machine->PressDeviceButton("multiface2", "Stop"));
   for (int i = 0; i < 5; ++i)
      machine->RunTimeSlice();

   EXPECT_TRUE(mf2->IsPagedIn());
   // Its NMI handler at #0066 starts with LD (#3EFE),SP : the stack holds the address the NMI interrupted
   const unsigned char* m = mf2->GetMemory();
   const unsigned short sp = static_cast<unsigned short>(m[0x3EFE] | (m[0x3EFF] << 8));
   EXPECT_EQ(0x7FFE, sp);
   const unsigned short interrupted = static_cast<unsigned short>(machine->GetMem()->Get(sp) | (machine->GetMem()->Get(sp + 1) << 8));
   EXPECT_EQ(0x4003, interrupted);
   delete machine;
}

TEST(ExpansionPort, MultifaceStopDoesNothingWhenUnplugged)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = Boot6128(dirImp, display, log, soundFactory, conf_manager);

   Poke(machine, 0x4000, { 0x31, 0x00, 0x80, 0x18, 0xFE });
   RunFrom4000(machine, 5);
   machine->PressDeviceButton("multiface2", "Stop");
   for (int i = 0; i < 5; ++i)
      machine->RunTimeSlice();
   EXPECT_EQ(0x4003, machine->GetProc()->pc_);
   delete machine;
}

TEST(ExpansionPort, MultifaceResetPagesOutAndKeepsTheRam)
{
   ExpansionPort port;
   MultifaceII mf2;
   ASSERT_TRUE(port.Plug(&mf2));
   port.IoWrite(0xFEE9, 0);
   ASSERT_TRUE(mf2.IsPagedIn());
   mf2.GetMemory()[0x2100] = 0x5A;

   port.Reset();
   EXPECT_FALSE(mf2.IsPagedIn());
   EXPECT_EQ(0x5A, mf2.GetMemory()[0x2100]);

   port.PowerOn();
   EXPECT_EQ(0x00, mf2.GetMemory()[0x2100]);
   EXPECT_EQ(0xF3, mf2.GetMemory()[0x0000]) << "the ROM stays";
}

TEST(ExpansionPort, MultifaceStateIsSavedWhilePlugged)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = Boot6128(dirImp, display, log, soundFactory, conf_manager);
   ExpansionPort* port = machine->GetMotherboard()->GetExpansionPort();
   MultifaceII* mf2 = machine->GetMotherboard()->GetMultiface();
   ASSERT_TRUE(port->Plug(mf2));
   port->IoWrite(0xFEE8, 0);
   machine->GetMem()->Set(0x2345, 0xA7);

   std::vector<unsigned char> state;
   ASSERT_TRUE(MachineState::Save(machine, state));

   port->IoWrite(0xFEEA, 0);
   mf2->GetMemory()[0x2345] = 0;
   ASSERT_TRUE(MachineState::Load(machine, state.data(), state.size()));
   EXPECT_TRUE(mf2->IsPagedIn());
   EXPECT_EQ(0xA7, machine->GetMem()->Get(0x2345));
   delete machine;
}

// ---------------------------------------------------------------------------------------------------------------------
// Light pen : the beam of the monitor -> photodiode -> LPEN -> LPSTB of the CRTC -> R16 / R17

namespace
{
// A CPC 6128 with its firmware, at the BASIC prompt (the screen shows the paper)
EmulatorEngine* BootBasic(DirectoriesImp& dirImp, CDisplay& display, Log& log,
                          SoundFactory& soundFactory, ConfigurationManager& conf_manager)
{
   EmulatorEngine* machine = new EmulatorEngine();
   display.Init(false);
   display.Show(false);
   machine->SetDirectories(&dirImp);
   machine->SetLog(&log);
   machine->SetConfigurationManager(&conf_manager);
   machine->Init(&display, &soundFactory);
   machine->GetMem()->Initialisation();
   machine->LoadConfiguration("CONF/CPC6128FR.cfg");
   machine->Reinit();
   machine->SetFixedSpeed(true);
   machine->SetSpeedLimit(EmulatorEngine::E_FULL);
   for (int i = 0; i < 150; ++i)
      machine->RunTimeSlice(true);
   return machine;
}

unsigned short PenAddress(EmulatorEngine* machine, int x, int y, int frames)
{
   CRTC* crtc = machine->GetCRTC();
   crtc->registers_list_[16] = 0;
   crtc->registers_list_[17] = 0;
   machine->GetMotherboard()->GetLightPen()->HostAim(x, y);
   // The run loop that draws the screen (the light pen sees what the monitor shows)
   for (int i = 0; i < frames; ++i)
      machine->RunTimeSlice(true);
   return static_cast<unsigned short>((crtc->registers_list_[16] << 8) | crtc->registers_list_[17]);
}
}

TEST(LightPen, BeamOnThePenLatchesTheRefreshAddress)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = BootBasic(dirImp, display, log, soundFactory, conf_manager);
   Motherboard* board = machine->GetMotherboard();

   // Not plugged : nothing reaches the CRTC
   EXPECT_EQ(0, PenAddress(machine, 500, 150, 3));

   ASSERT_TRUE(board->GetExpansionPort()->Plug(board->GetLightPen()));
   // The BASIC paper (blue) : the screen starts at #3000 (R12 / R13), 40 characters a row, 8 lines a row
   const unsigned short at = PenAddress(machine, 500, 150, 3);
   EXPECT_GE(at, 0x3000);
   EXPECT_LT(at, 0x3400);
   EXPECT_EQ(at + 1, PenAddress(machine, 516, 150, 3)) << "16 pixels to the right : the next character";
   EXPECT_EQ(at + 40, PenAddress(machine, 500, 158, 3)) << "8 lines down : the next row of characters";

   // On the black of the horizontal flyback : no light, no strobe
   EXPECT_EQ(0, PenAddress(machine, 1000, 150, 3));

   board->GetLightPen()->HostAway();
   ASSERT_TRUE(board->GetExpansionPort()->Unplug(board->GetLightPen()));
   delete machine;
}

TEST(LightPen, Crtc1StatusSaysTheRegisterIsFull)
{
   CRTC crtc;
   crtc.DefinirTypeCRTC(CRTC::UM6845R);
   crtc.LightPenStrobe();
   EXPECT_EQ(0x40, crtc.In(0xBE00) & 0x40);
   crtc.Out(0xBC00, 16);
   crtc.In(0xBF00);
   EXPECT_EQ(0x00, crtc.In(0xBE00) & 0x40) << "reading R16 empties it";
}



// ---------------------------------------------------------------------------------------------------------------------
// Light guns

TEST(LightGun, WestPhaserAndGunstickSwitches)
{
   JoystickLightGun west("west_phaser", "West Phaser", IJoystickDevice::kUp, IJoystickDevice::kFireBit5);
   west.PowerOn();
   EXPECT_EQ(0, west.Switches());
   west.HostTrigger(true);
   EXPECT_EQ(IJoystickDevice::kFireBit5, west.Switches());
   west.HostTrigger(false);

   west.Beam(0x20);   // too dark
   EXPECT_EQ(0, west.Switches());
   west.Beam(0x80);
   EXPECT_EQ(IJoystickDevice::kUp, west.Switches());
   for (int i = 0; i < JoystickLightGun::kHoldPeriods - 1; ++i)
      west.Tick();
   EXPECT_EQ(IJoystickDevice::kUp, west.Switches()) << "held about one line";
   west.Tick();
   EXPECT_EQ(0, west.Switches());
}

TEST(LightGun, GunsSeeTheLitScreenOnly)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = BootBasic(dirImp, display, log, soundFactory, conf_manager);
   Motherboard* board = machine->GetMotherboard();

   // Gunstick on the joystick port : its photodiode sees the beam once a frame on the paper, never on the flyback
   ASSERT_TRUE(board->SetJoystickDevice(JoystickPort::kCom1, "gunstick"));
   EXPECT_EQ(1u, board->PluggedLightSensors().size());
   JoystickLightGun* gun = board->GetGunstick();
   gun->HostAim(500, 150);
   const unsigned int before = gun->Flashes();
   for (int i = 0; i < 3; ++i) machine->RunTimeSlice(true);
   EXPECT_GE(gun->Flashes() - before, 2u);
   gun->HostAim(1000, 150);
   const unsigned int dark = gun->Flashes();
   for (int i = 0; i < 3; ++i) machine->RunTimeSlice(true);
   EXPECT_EQ(dark, gun->Flashes());
   gun->HostAway();

   // Magnum Phaser on the expansion port : LPEN only while the trigger is held
   ASSERT_TRUE(board->GetExpansionPort()->Plug(board->GetMagnumPhaser()));
   EXPECT_EQ(0, PenAddress(machine, 500, 150, 3)) << "PenAddress aims the light pen, not plugged : nothing";
   MagnumPhaser* magnum = board->GetMagnumPhaser();
   CRTC* crtc = machine->GetCRTC();
   magnum->HostAim(500, 150);
   crtc->registers_list_[16] = crtc->registers_list_[17] = 0;
   for (int i = 0; i < 3; ++i) machine->RunTimeSlice(true);
   EXPECT_EQ(0, crtc->registers_list_[16] | crtc->registers_list_[17]) << "trigger released";
   magnum->HostTrigger(true);
   for (int i = 0; i < 3; ++i) machine->RunTimeSlice(true);
   const unsigned short at = static_cast<unsigned short>((crtc->registers_list_[16] << 8) | crtc->registers_list_[17]);
   EXPECT_GE(at, 0x3000);
   EXPECT_LT(at, 0x3400);
   magnum->HostTrigger(false);
   magnum->HostAway();
   delete machine;
}

// ---------------------------------------------------------------------------------------------------------------------
// ROM board

#include "HackItV7.rom.h"

namespace
{
// A background ROM : its initialisation (#C010, called by the firmware at power on) returns at once
std::vector<unsigned char> MarkerRom()
{
   std::vector<unsigned char> rom(0x4000, 0);
   const unsigned char header[] = {
      0x01, 0x01, 0x00, 0x00,   // background ROM, mark 1, version 0.0
      0x09, 0xC0,               // command names at #C009
      0xC3, 0x10, 0xC0,         // #C006 : JP init
      'M', 'A', 'R', 'K' | 0x80, 0x00,
   };
   std::copy(std::begin(header), std::end(header), rom.begin());
   const unsigned char init[] = { 0x3E, 0x5A, 0x32, 0x00, 0x90, 0x37, 0xC9 };   // LD A,#5A : LD (#9000),A : SCF : RET
   std::copy(std::begin(init), std::end(init), rom.begin() + 0x10);
   return rom;
}
}

TEST(RomBoard, SelectedSocketDrivesTheUpperRom)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = BootBasic(dirImp, display, log, soundFactory, conf_manager);
   Motherboard* board = machine->GetMotherboard();
   RomBoard* roms = board->GetRomBoard();
   ASSERT_TRUE(board->GetExpansionPort()->Plug(roms));
   const std::vector<unsigned char> marker = MarkerRom();
   ASSERT_TRUE(roms->LoadSocket(5, marker.data(), static_cast<unsigned int>(marker.size())));
   EXPECT_EQ("MARK", roms->RomName(5));

   // Upper ROM on (RMR), then OUT #DF05 / #DF00 : the board drives ROM 5, the CPC its BASIC for 0
   Memory* mem = machine->GetMem();
   board->GetExpansionPort()->IoWrite(0xDF00, 5);
   mem->SetSupROMConnected(true);
   mem->SetLogicalROM(5);
   EXPECT_EQ(0x01, mem->Get(0xC000));
   EXPECT_EQ('M', mem->Get(0xC009));
   board->GetExpansionPort()->IoWrite(0xDF00, 0);
   mem->SetLogicalROM(0);
   EXPECT_NE(0x01, mem->Get(0xC000)) << "ROM 0 : the BASIC of the CPC";
   // Upper ROM off : the RAM, whatever the latch
   board->GetExpansionPort()->IoWrite(0xDF00, 5);
   mem->SetLogicalROM(5);
   mem->SetSupROMConnected(false);
   mem->Set(0xC000, 0x77);
   EXPECT_EQ(0x77, mem->Get(0xC000));
   delete machine;
}

TEST(RomBoard, FirmwareInitialisesTheBackgroundRomAtPowerOn)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = BootBasic(dirImp, display, log, soundFactory, conf_manager);
   Motherboard* board = machine->GetMotherboard();
   ASSERT_TRUE(board->GetExpansionPort()->Plug(board->GetRomBoard()));
   const std::vector<unsigned char> marker = MarkerRom();
   ASSERT_TRUE(board->GetRomBoard()->LoadSocket(6, marker.data(), static_cast<unsigned int>(marker.size())));

   // A breakpoint on its initialisation (#C010) : reached with ROM 6 selected on the board
   machine->AddBreakpoint(0xC010);
   machine->OnOff();
   bool reached = false;
   for (int i = 0; i < 300 && !reached; ++i)
      reached = machine->RunTimeSlice() != 0;
   ASSERT_TRUE(reached) << "the firmware never called the initialisation of ROM 6";
   // The break is taken on the fetch of #C010 : the PC already points to the next byte
   EXPECT_GE(machine->GetProc()->pc_, 0xC010);
   EXPECT_LE(machine->GetProc()->pc_, 0xC011);
   EXPECT_EQ(6, board->GetRomBoard()->Latch());
   delete machine;
}

TEST(RomBoard, HeaderNameAndLatchInTheState)
{
   RomBoard roms;
   ASSERT_TRUE(roms.LoadSocket(0, HackitROMV07, sizeof(HackitROMV07), "HackItV7.rom"));
   EXPECT_EQ("HACKIT", roms.RomName(0));
   EXPECT_EQ("", roms.RomName(1));
   roms.ClearSocket(0);
   EXPECT_FALSE(roms.IsFilled(0));

   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = Boot6128(dirImp, display, log, soundFactory, conf_manager);
   Motherboard* board = machine->GetMotherboard();
   ASSERT_TRUE(board->SetExpansionChain({ "rom_board" }));
   board->GetExpansionPort()->IoWrite(0xDF00, 9);
   std::vector<unsigned char> state;
   ASSERT_TRUE(MachineState::Save(machine, state));
   board->GetExpansionPort()->IoWrite(0xDF00, 2);
   ASSERT_TRUE(MachineState::Load(machine, state.data(), state.size()));
   EXPECT_EQ(9, board->GetRomBoard()->Latch());
   delete machine;
}


// ---------------------------------------------------------------------------------------------------------------------
// AUX socket (CPC Plus) and the Trojan Light Phazer

TEST(AuxPort, NoSocketOnTheOlderCpc)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = BootBasic(dirImp, display, log, soundFactory, conf_manager);
   EXPECT_FALSE(machine->GetMotherboard()->SetAuxDevice("trojan_phazer"));
   EXPECT_EQ("", machine->GetMotherboard()->GetAuxDeviceId());
   delete machine;
}

TEST(AuxPort, TrojanPhazerOnThePlus)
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
   machine->LoadConfiguration("CONF/CPC6128PLUSFR.cfg");
   machine->Reinit();
   machine->SetFixedSpeed(true);
   machine->SetSpeedLimit(EmulatorEngine::E_FULL);
   for (int i = 0; i < 150; ++i)
      machine->RunTimeSlice(true);
   Motherboard* board = machine->GetMotherboard();
   ASSERT_TRUE(machine->IsPLUS());
   ASSERT_TRUE(board->SetAuxDevice("trojan_phazer"));
   EXPECT_EQ(1u, board->PluggedLightSensors().size());
   TrojanPhazer* gun = board->GetTrojanPhazer();

   // Trigger : Fire 2 of row 9, in parallel with the first joystick
   KeyboardHandler* keyboard = machine->GetKeyboardHandler();
   EXPECT_EQ(0x10, keyboard->GetKeyboardMap(9) & 0x10);
   gun->HostTrigger(true);
   EXPECT_EQ(0x00, keyboard->GetKeyboardMap(9) & 0x10);
   gun->HostTrigger(false);

   // Light : LPEN, without the trigger. Aimed at a lit point of the screen shown now.
   int aim_x = -1, aim_y = -1;
   for (int y = 40; y < 280 && aim_y < 0; y++)
   {
      for (int x = 200; x < 900; x++)
      {
         const unsigned int pixel = static_cast<unsigned int>(display.GetVideoBuffer(y)[x]);
         if ((pixel & 0xFF) >= 0x80 || ((pixel >> 8) & 0xFF) >= 0x80 || ((pixel >> 16) & 0xFF) >= 0x80)
         {
            aim_x = x;
            aim_y = y;
            break;
         }
      }
   }
   ASSERT_GE(aim_y, 0) << "nothing lit on the screen of the Plus";
   CRTC* crtc = machine->GetCRTC();
   crtc->registers_list_[16] = crtc->registers_list_[17] = 0;
   gun->HostAim(aim_x, aim_y);
   for (int i = 0; i < 3; ++i) machine->RunTimeSlice(true);
   EXPECT_NE(0, crtc->registers_list_[16] | crtc->registers_list_[17]) << "the Phazer pulsed LPEN";
   gun->HostAway();

   // Back to a CPC without the socket : the device stays plugged, the socket does nothing
   board->SetPlus(false);
   EXPECT_TRUE(board->PluggedLightSensors().empty());
   gun->HostTrigger(true);
   EXPECT_EQ(0x10, keyboard->GetKeyboardMap(9) & 0x10);
   gun->HostTrigger(false);
   delete machine;
}

// ---------------------------------------------------------------------------------------------------------------------
// /WAIT and SOUND

namespace
{
// Holds /WAIT for 'wait_us' microseconds after each access to #F8xx ; drives SOUND at a fixed level
class SlowCard : public IExpansionDevice
{
public:
   explicit SlowCard(int wait_us) : wait_us_(wait_us) {}
   const char* Id() const override { return "slow"; }
   const char* Name() const override { return "Slow card"; }
   int IoRanges(const IoRange** ranges) const override { *ranges = &range_; return 1; }
   void PowerOn() override { left_ = 0; }
   unsigned int Tick() override
   {
      if (left_ > 0 && --left_ == 0) port_->SetWait(this, false);
      return 4;   // 1 us
   }
   void IoWrite(unsigned short address, unsigned char) override { Access(address); }
   void IoReadStart(unsigned short address) override { Access(address); }
   bool IoRead(unsigned short address, unsigned char& data) override
   {
      if ((address & 0xFF00) != 0xF800) return false;
      data = 0x42;
      return true;
   }
   bool HasSound() const override { return sound_; }
   double SoundLevel() const override { return 0.25; }

   bool sound_ = false;

private:
   bool Access(unsigned short address)
   {
      if ((address & 0xFF00) != 0xF800) return false;
      if (wait_us_ > 0)
      {
         left_ = wait_us_;
         port_->SetWait(this, true);
      }
      return true;
   }
   IoRange range_{ 0xFF00, 0xF800 };
   int wait_us_;
   int left_ = 0;
};

// Loops over OUT (C),A (or IN A,(C)) to #F800, 1000 times : the count left after one slice (20 ms)
int LoopsLeft(int wait_us, bool in)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = Boot6128(dirImp, display, log, soundFactory, conf_manager);
   SlowCard card(wait_us);
   EXPECT_TRUE(machine->GetMotherboard()->GetExpansionPort()->Plug(&card));
   Poke(machine, 0x4000, {
      0xF3,                         // DI
      0x01, 0x00, 0xF8,             // LD BC,#F800
      0x21, 0xE8, 0x03,             // LD HL,1000
      0xED, static_cast<unsigned char>(in ? 0x78 : 0x79),   // loop : IN A,(C) / OUT (C),A
      0x2B,                         // DEC HL
      0x7C, 0xB5,                   // LD A,H : OR L
      0x20, 0xF9,                   // JR NZ,loop
      0x18, 0xFE                    // JR $
   });
   RunFrom4000(machine, 1);
   const int left = machine->GetProc()->hl_.w;
   machine->GetMotherboard()->GetExpansionPort()->Unplug(&card);
   delete machine;
   return left;
}
}

TEST(ExpansionPort, WaitHeldByACardStretchesTheIoCycles)
{
   // About 11 us a loop without wait : the 1000 loops are done within the slice
   EXPECT_EQ(0, LoopsLeft(0, false));
   // 20 us of /WAIT after each OUT : about 20 us more a loop, some 600-700 loops in 20 ms
   const int out_left = LoopsLeft(20, false);
   EXPECT_GT(out_left, 250);
   EXPECT_LT(out_left, 500);
   // The same on IN, read once /WAIT is released
   const int in_left = LoopsLeft(20, true);
   EXPECT_GT(in_left, 250);
   EXPECT_LT(in_left, 500);
}

TEST(ExpansionPort, SoundOfTheCardsGoesToTheAmplifier)
{
   ExpansionPort port;
   SoundMixer mixer;
   port.ConnectMixer(&mixer);
   SlowCard card(0);
   card.sound_ = true;
   SlowCard silent(0);
   EXPECT_FALSE(port.SoundOn());
   ASSERT_TRUE(port.Plug(&silent));
   EXPECT_FALSE(port.SoundOn()) << "a card without a sound output";
   ASSERT_TRUE(port.Plug(&card));
   EXPECT_TRUE(port.SoundOn());
   EXPECT_DOUBLE_EQ(0.25, port.GetSoundVolume());
   ASSERT_TRUE(port.Unplug(&card));
   EXPECT_FALSE(port.SoundOn());
   EXPECT_FALSE(port.WaitActive());
}

// ---------------------------------------------------------------------------------------------------------------------
// HackIt / Le Hackeur : EPROM on ROM 0 by ROMDIS, ON / OFF switch, RESET button

namespace
{
// Runs until the PC reaches 'address' (a breakpoint), at most 'slices' time slices
bool RunTo(EmulatorEngine* machine, unsigned short address, int slices = 300)
{
   machine->AddBreakpoint(address);
   bool reached = false;
   for (int i = 0; i < slices && !reached; ++i)
      reached = machine->RunTimeSlice() != 0;
   machine->RemoveBreakpoint(address);
   return reached;
}
}

TEST(HackIt, TakesTheCpcOverAtPowerOnInPlaceOfTheBasic)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = BootBasic(dirImp, display, log, soundFactory, conf_manager);
   Motherboard* board = machine->GetMotherboard();
   ASSERT_TRUE(board->SetExpansionChain({ "hackit" }));
   HackIt* hackit = board->GetHackIt();
   EXPECT_EQ("HackIt V7 built in", hackit->SettingNote("Rom"));
   machine->OnOff();
   // The firmware starts the foreground ROM 0 : #C010 of the V7 (LD SP,#C000 ; JP #C020)
   ASSERT_TRUE(RunTo(machine, 0xC020)) << "HackIt never started";
   EXPECT_EQ(0, hackit->Latch());
   EXPECT_TRUE(hackit->Selected());
   delete machine;
}

TEST(HackIt, SwitchOffGivesTheBasicBack)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = BootBasic(dirImp, display, log, soundFactory, conf_manager);
   Motherboard* board = machine->GetMotherboard();
   ASSERT_TRUE(board->SetExpansionChain({ "hackit" }));
   HackIt* hackit = board->GetHackIt();
   Memory* mem = machine->GetMem();
   mem->SetSupROMConnected(true);
   board->GetExpansionPort()->IoWrite(0xDF00, 0);
   mem->SetLogicalROM(0);
   EXPECT_EQ(0x00, mem->Get(0xC000)) << "HackIt : a foreground ROM";
   EXPECT_EQ('H', mem->Get(0xC009));
   ASSERT_TRUE(hackit->SetSetting("Switch", "0"));
   EXPECT_EQ(0x80, mem->Get(0xC000)) << "switch OFF : the BASIC of the CPC (its header type #80)";
   ASSERT_TRUE(hackit->SetSetting("Switch", "1"));
   EXPECT_EQ('H', mem->Get(0xC009));
   // Another number : ROM 0 is the BASIC again, ROM 1 HackIt
   ASSERT_TRUE(hackit->SetSetting("RomNumber", "1"));
   EXPECT_EQ(0x80, mem->Get(0xC000));
   board->GetExpansionPort()->IoWrite(0xDF00, 1);
   mem->SetLogicalROM(1);
   EXPECT_EQ('H', mem->Get(0xC009));
   board->GetExpansionPort()->IoWrite(0xDFFF, 0x81);
   mem->SetLogicalROM(0x81);
   EXPECT_FALSE(hackit->Selected()) << "8 bits compared (P28)";
   delete machine;
}

TEST(HackIt, ResetButtonRestartsIntoHackItWithTheRamKept)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = BootBasic(dirImp, display, log, soundFactory, conf_manager);
   Motherboard* board = machine->GetMotherboard();
   ASSERT_TRUE(board->SetExpansionChain({ "hackit" }));
   HackIt* hackit = board->GetHackIt();
   // Switch OFF : the BASIC starts ; a program in RAM
   ASSERT_TRUE(hackit->SetSetting("Switch", "0"));
   machine->OnOff();
   for (int i = 0; i < 100; ++i) machine->RunTimeSlice();
   Memory* mem = machine->GetMem();
   const unsigned char marker[] = { 0xDE, 0xAD, 0xBE, 0xEF };
   for (int i = 0; i < 4; i++) mem->Set(static_cast<unsigned short>(0x4000 + i), marker[i]);
   // Switch ON, RESET : the CPC restarts into HackIt, the RAM kept
   ASSERT_TRUE(hackit->SetSetting("Switch", "1"));
   EXPECT_FALSE(hackit->PressButton("Stop"));
   ASSERT_TRUE(hackit->PressButton("Reset"));
   ASSERT_TRUE(RunTo(machine, 0xC020)) << "HackIt never started after RESET";
   for (int i = 0; i < 4; i++) EXPECT_EQ(marker[i], mem->Get(static_cast<unsigned short>(0x4000 + i))) << i;
   delete machine;
}

TEST(HackIt, SettingsAndState)
{
   HackIt hackit;
   EXPECT_EQ("1", hackit.GetSetting("Switch"));
   EXPECT_EQ("0", hackit.GetSetting("RomNumber"));
   EXPECT_EQ("", hackit.GetSetting("Rom"));
   EXPECT_FALSE(hackit.SetSetting("Switch", "2"));
   EXPECT_FALSE(hackit.SetSetting("RomNumber", "256"));
   EXPECT_FALSE(hackit.SetSetting("RomNumber", "-1"));
   EXPECT_FALSE(hackit.SetSetting("RomNumber", ""));
   EXPECT_TRUE(hackit.SetSetting("RomNumber", "7"));
   EXPECT_EQ(7, hackit.Number());

   // A ROM file with its AMSDOS header : the header skipped ; no file : the V7 built in
   std::vector<unsigned char> file(128 + 16, 0);
   file[0] = 0x00;
   file[1] = 'X';
   unsigned int sum = 0;
   for (int i = 0; i < 67; i++) sum += file[i];
   file[67] = static_cast<unsigned char>(sum & 0xFF);
   file[68] = static_cast<unsigned char>(sum >> 8);
   file[128] = 0x01;
   file[129] = 0x42;
   ASSERT_TRUE(hackit.SetFileSetting("Rom", "MINE.ROM", file.data(), file.size()));
   EXPECT_EQ("MINE.ROM", hackit.GetSetting("Rom"));
   EXPECT_EQ(0x01, hackit.Rom()[0]);
   EXPECT_EQ(0x42, hackit.Rom()[1]);
   EXPECT_EQ(0x00, hackit.Rom()[0x3FFF]) << "padded";
   EXPECT_EQ("", hackit.SettingNote("Rom"));
   EXPECT_FALSE(hackit.SetFileSetting("Rom", "GONE.ROM", nullptr, 0)) << "a file not found";
   EXPECT_TRUE(hackit.SetFileSetting("Rom", "", nullptr, 0));
   EXPECT_EQ('H', hackit.Rom()[9]);
   EXPECT_EQ("HackIt V7 built in", hackit.SettingNote("Rom"));

   // The latch in the state
   hackit.IoWrite(0xDF00, 7);
   EXPECT_TRUE(hackit.Selected());
   std::vector<unsigned char> state;
   hackit.SaveState(state);
   hackit.IoWrite(0xDF00, 2);
   hackit.IoWrite(0xFF00, 9);
   EXPECT_EQ(2, hackit.Latch()) << "A13 high : not the ROM select";
   ASSERT_TRUE(hackit.LoadState(state.data(), state.size()));
   EXPECT_EQ(7, hackit.Latch());
   EXPECT_FALSE(hackit.LoadState(state.data(), 0));
}
