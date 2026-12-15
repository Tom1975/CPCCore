#include "gtest/gtest.h"

#include <cmath>

#include "TestUtils.h"
#include "MachineState.h"
#include "Motherboard.h"
#include "PrinterPort.h"
#include "Dmp2000.h"
#include "Digiblaster.h"
#include "SoundMixer.h"

#include <string>
#include <vector>

// The printer connector (PrinterPort) and the devices plugged into it (docs/PERIPHERALS.md in SugarboxV2).

namespace
{

class ProbePrinter : public IPrinterDevice
{
public:
   const char* Id() const override { return "probe"; }
   const char* Name() const override { return "Probe"; }
   void Pins(unsigned char data, bool strobe) override { pins_.push_back({ data, strobe }); }
   bool Busy() const override { return busy_; }

   struct Level { unsigned char data; bool strobe; };
   std::vector<Level> pins_;
   bool busy_ = false;
};

// What the firmware does for each byte : the byte, the byte with bit 7 set (/STROBE low), the byte again
void Send(PrinterPort& port, const std::string& bytes)
{
   for (unsigned char c : bytes)
   {
      port.Write(c & 0x7F);
      port.Write(c | 0x80);
      port.Write(c & 0x7F);
   }
}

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

}  // namespace

TEST(PrinterPort, LatchDrivesSevenDataPinsAndStrobeFromBit7)
{
   PrinterPort port;
   ProbePrinter probe;
   EXPECT_TRUE(port.Busy()) << "nothing plugged : the pull-up keeps BUSY high";
   ASSERT_TRUE(port.Plug(&probe));
   EXPECT_FALSE(port.Busy());
   probe.pins_.clear();

   port.Write(0xC1);
   ASSERT_EQ(1u, probe.pins_.size());
   EXPECT_EQ(0x41, probe.pins_[0].data) << "the data pin D7 is grounded";
   EXPECT_TRUE(probe.pins_[0].strobe) << "bit 7 = 1 : /STROBE low";
   port.Write(0x41);
   EXPECT_FALSE(probe.pins_[1].strobe);

   probe.busy_ = true;
   EXPECT_TRUE(port.Busy());

   ProbePrinter other;
   EXPECT_FALSE(port.Plug(&other)) << "one device on the connector";
   ASSERT_TRUE(port.Unplug());
   EXPECT_TRUE(port.Busy());
}

TEST(PrinterPort, MachineStartsWithAReadyPrinter)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = Boot6128(dirImp, display, log, soundFactory, conf_manager);
   Motherboard* board = machine->GetMotherboard();
   EXPECT_EQ(board->GetIdlePrinter(), board->GetPrinterPort()->Device());
   EXPECT_FALSE(board->GetPrinterPort()->Busy());
   board->ConnectPrinter(false);
   EXPECT_TRUE(board->GetPrinterPort()->Busy());
   delete machine;
}

TEST(Dmp2000, TakesTheByteOnTheStrobeEdgeOnly)
{
   PrinterPort port;
   Dmp2000 dmp;
   port.Write(0xC1);   // /STROBE already low when the cable is plugged : no byte
   ASSERT_TRUE(port.Plug(&dmp));
   port.Write(0xC1);
   port.Write(0x41);
   port.Write(0x42);   // data changes, /STROBE stays high
   EXPECT_EQ("", dmp.Text());
   Send(port, "AB");
   EXPECT_EQ("AB", dmp.Text());
}

TEST(Dmp2000, TextKeepsTheContent)
{
   PrinterPort port;
   Dmp2000 dmp;
   ASSERT_TRUE(port.Plug(&dmp));
   Send(port, "Hello\r\n");
   Send(port, "\x1B" "E" "Bold\x1B" "F, \x1B" "-1under\x1B" "-0\r\n");
   static const char kGraphics[] = "Graph\x1BK\x03\x00\xFF\x81\xFF!\r\n";
   Send(port, std::string(kGraphics, sizeof(kGraphics) - 1));
   Send(port, "Over\rOver\r\n");          // overprinted (bold by a second pass)
   Send(port, "A\tB\r\n");                // tab : column 8
   Send(port, "Page 1\r\n\x0CPage 2\r\n");
   EXPECT_EQ("Hello\nBold, under\nGraph!\nOver\nA       B\nPage 1\n\fPage 2\n", dmp.Text());
}

TEST(Dmp2000, PitchesAndLineSpacingMoveTheHead)
{
   PrinterPort port;
   Dmp2000 dmp;
   ASSERT_TRUE(port.Plug(&dmp));
   Send(port, "AB");
   EXPECT_NEAR(0.2, dmp.HeadX(), 1e-9) << "pica : 10 characters an inch";
   Send(port, "\r\x1BM" "AB");
   EXPECT_NEAR(2.0 / 12, dmp.HeadX(), 1e-9) << "elite";
   Send(port, "\r\x1BP\x0F" "AB\x12");
   EXPECT_NEAR(2.0 / 17.16, dmp.HeadX(), 1e-9) << "condensed";
   Send(port, "\r\x0E" "AB");
   EXPECT_NEAR(0.4, dmp.HeadX(), 1e-9) << "SO : double width";

   Send(port, "\n");
   EXPECT_NEAR(1.0 / 6, dmp.HeadY(), 1e-9);
   Send(port, "\x1B" "0\n");
   EXPECT_NEAR(1.0 / 6 + 1.0 / 8, dmp.HeadY(), 1e-9);
   Send(port, "\x1B" "3\x24\n");
   EXPECT_NEAR(1.0 / 6 + 1.0 / 8 + 36.0 / 216, dmp.HeadY(), 1e-9);

   // Past the right margin (80 columns) : next line
   Send(port, "\x1B@\r");
   const double y = dmp.HeadY();
   Send(port, std::string(81, 'x'));
   EXPECT_NEAR(y + 1.0 / 6, dmp.HeadY(), 1e-9);
   EXPECT_NEAR(0.1, dmp.HeadX(), 1e-9);
}

TEST(Dmp2000, GraphicsPrintDotsAtTheirDensity)
{
   PrinterPort port;
   Dmp2000 dmp;
   ASSERT_TRUE(port.Plug(&dmp));
   // 120 dpi, 2 columns : the 2nd pin, then the 8th. The 7 bits port cannot reach the top pin (bit 7).
   Send(port, std::string("\x1BL\x02\x00\x40\x01", 6));
   ASSERT_EQ(1u, dmp.Pages().size());
   const auto& dots = dmp.Pages()[0].dots;
   ASSERT_EQ(2u, dots.size());
   EXPECT_NEAR(0.0, dots[0].x, 1e-9);
   EXPECT_NEAR(1.0 / 72, dots[0].y, 1e-9);
   EXPECT_NEAR(1.0 / 120, dots[1].x, 1e-9);
   EXPECT_NEAR(7.0 / 72, dots[1].y, 1e-9);
   EXPECT_NEAR(2.0 / 120, dmp.HeadX(), 1e-9);
   Send(port, "A");
   EXPECT_EQ(1u, dmp.Pages()[0].glyphs.size()) << "the graphics bytes are not characters";
}

TEST(Dmp2000, PdfHasOnePagePerSheet)
{
   PrinterPort port;
   Dmp2000 dmp;
   ASSERT_TRUE(port.Plug(&dmp));
   Send(port, "\x1B" "E(Bold)\x1B" "F\r\n\x0C" "Second\r\n\x0C");
   const std::string pdf = dmp.Pdf();
   EXPECT_EQ(0u, pdf.find("%PDF-1.4"));
   EXPECT_NE(std::string::npos, pdf.find("/Count 2")) << "the empty sheet after the last form feed is not printed";
   EXPECT_NE(std::string::npos, pdf.find("(\\()"));
   EXPECT_NE(std::string::npos, pdf.find("/F2 12.00 Tf"));
   EXPECT_EQ(pdf.size() - 6, pdf.rfind("%%EOF\n"));

   // startxref points at the cross reference table
   const size_t at = pdf.rfind("startxref\n");
   ASSERT_NE(std::string::npos, at);
   const size_t xref = std::stoul(pdf.substr(at + 10));
   EXPECT_EQ(0u, pdf.compare(xref, 4, "xref"));

   dmp.Clear();
   EXPECT_FALSE(dmp.HasOutput());
   EXPECT_NE(std::string::npos, dmp.Pdf().find("/Count 1")) << "nothing printed : one blank sheet";
}

TEST(Dmp2000, FirmwarePrintsThroughTheConnector)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = Boot6128(dirImp, display, log, soundFactory, conf_manager);
   PrinterPort* port = machine->GetMotherboard()->GetPrinterPort();
   Dmp2000* dmp = machine->GetMotherboard()->GetDmp2000();
   port->Unplug();
   ASSERT_TRUE(port->Plug(dmp));

   // LD HL,#4100 ; loop : LD A,(HL) ; OR A ; JR Z,$ ; CALL MC PRINT CHAR (#BD2B) ; INC HL ; JR loop
   const std::vector<unsigned char> program = { 0x21, 0x00, 0x41, 0x7E, 0xB7, 0x28, 0xFE, 0xCD, 0x2B, 0xBD, 0x23, 0x18, 0xF6 };
   for (size_t i = 0; i < program.size(); ++i)
      machine->GetMem()->Set(static_cast<unsigned short>(0x4000 + i), program[i]);
   const std::string message = "CPC\r\n";
   for (size_t i = 0; i <= message.size(); ++i)
      machine->GetMem()->Set(static_cast<unsigned short>(0x4100 + i), i < message.size() ? message[i] : 0);

   std::vector<unsigned char> state;
   ASSERT_TRUE(MachineState::Save(machine, state));
   machine->GetProc()->pc_ = 0x4000;
   for (int i = 0; i < 20; ++i)
      machine->RunTimeSlice();

   EXPECT_EQ("CPC\n", dmp->Text());
   delete machine;
}

TEST(Digiblaster, DacReadsTheLatchWithBit7Inverted)
{
   SoundMixer mixer;
   PrinterPort port;
   Digiblaster digiblaster(&mixer);
   ASSERT_TRUE(port.Plug(&digiblaster));
   EXPECT_TRUE(port.Busy()) << "the card does not drive BUSY";

   port.Write(0x00);   // signed 0
   EXPECT_EQ(0x80, digiblaster.Dac());
   EXPECT_DOUBLE_EQ(0.0, digiblaster.GetSoundVolume()) << "C1 charged at the plug : no click";
   port.Write(0x7F);   // signed +127
   EXPECT_EQ(0xFF, digiblaster.Dac());
   EXPECT_GT(digiblaster.GetSoundVolume(), 0.49) << "a step goes through C1";
   port.Write(0x80);   // signed -128
   EXPECT_EQ(0x00, digiblaster.Dac());
   EXPECT_LT(digiblaster.GetSoundVolume(), -0.49);

   EXPECT_TRUE(digiblaster.SoundOn());
   ASSERT_TRUE(port.Unplug());
   EXPECT_FALSE(digiblaster.SoundOn());
}

TEST(Digiblaster, LadderOfTheV3Schematic)
{
   // R-2R of 20K / 10K, R16 = 10K at the D0 end (not 20K) : the weights by Thevenin, in Vcc
   Digiblaster digiblaster(nullptr);
   EXPECT_DOUBLE_EQ(0.0, digiblaster.LadderVoltage(0x00));
   const double weight[8] = { 3.0 / 1024, 15.0 / 2048, 63.0 / 4096, 255.0 / 8192, 0.062438, 0.124969, 0.249983,
                              0.499989 };
   for (int bit = 0; bit < 8; bit++)
      EXPECT_NEAR(weight[bit], digiblaster.LadderVoltage(static_cast<unsigned char>(1 << bit)), 1e-6) << bit;
   EXPECT_NEAR(0.75, digiblaster.LadderVoltage(0x01) / (digiblaster.LadderVoltage(0x80) / 128), 1e-3)
      << "D0 : 0.75 step";
   EXPECT_NEAR(1.875, digiblaster.LadderVoltage(0x02) / (digiblaster.LadderVoltage(0x80) / 128), 1e-3);
   EXPECT_NEAR(0.994141, digiblaster.LadderVoltage(0xFF), 1e-6);
   // Linear : the sum of the weights
   double sum = 0;
   for (int bit = 0; bit < 8; bit++) sum += digiblaster.LadderVoltage(static_cast<unsigned char>(1 << bit));
   EXPECT_NEAR(sum, digiblaster.LadderVoltage(0xFF), 1e-12);
}

TEST(Digiblaster, C1AndRv1)
{
   SoundMixer mixer;
   PrinterPort port;
   Digiblaster digiblaster(&mixer);
   ASSERT_TRUE(port.Plug(&digiblaster));
   EXPECT_EQ("100", digiblaster.GetSetting("Volume"));
   EXPECT_DOUBLE_EQ(0.0, digiblaster.Rv1());

   // A level held : C1 (100 nF through 10K + 23.5K, 3.35 ms) brings the output back to 0
   port.Write(0x7F);
   const double step = digiblaster.GetSoundVolume();
   EXPECT_NEAR((0.994141 - 0.499989) * 2 * Digiblaster::kLevel, step, 0.01);
   double level = step;
   for (int tick = 1; tick < 419; tick++) level = digiblaster.GetSoundVolume();   // 3.35 ms : one time constant
   EXPECT_NEAR(step * 0.3679, level, 0.01);
   for (int tick = 0; tick < 2500; tick++) level = digiblaster.GetSoundVolume();
   EXPECT_LT(std::abs(level), 0.001) << "no DC from a latch left high (after printing)";

   // RV1 at 200K : the current 33.5K / 233.5K of the one at 0 ; the time constant 23.35 ms
   ASSERT_TRUE(digiblaster.SetSetting("Volume", "0"));
   EXPECT_EQ("0", digiblaster.GetSetting("Volume"));
   EXPECT_DOUBLE_EQ(200e3, digiblaster.Rv1());
   port.Write(0x00);
   EXPECT_NEAR(-step * 33.5 / 233.5, digiblaster.GetSoundVolume(), 0.005);
   ASSERT_TRUE(digiblaster.SetSetting("Volume", "50"));
   EXPECT_DOUBLE_EQ(100e3, digiblaster.Rv1());
   EXPECT_FALSE(digiblaster.SetSetting("Volume", "101"));
   EXPECT_FALSE(digiblaster.SetSetting("Volume", "-1"));
   EXPECT_FALSE(digiblaster.SetSetting("Volume", ""));
   EXPECT_FALSE(digiblaster.SetSetting("Gain", "50"));
   EXPECT_EQ("50", digiblaster.GetSetting("Volume"));
}
