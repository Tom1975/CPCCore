#include "gtest/gtest.h"

#include "TestUtils.h"
#include "MachineSettings.h"
#include "MachineState.h"
#include "Motherboard.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

// What is plugged into the connectors : machine settings ([Peripherals]), device catalogue of the motherboard, and
// saved states (PERI / DEVC chunks) (docs/PERIPHERALS.md in SugarboxV2).

namespace
{

// Configuration files held in memory : what MachineSettings writes, it reads back
class MemoryConfiguration : public IConfiguration
{
public:
   void OpenFile(const char*) override {}
   void CloseFile() override {}
   void SetConfiguration(const char* section, const char* key, const char* value, const char* file) override
   {
      files_[file][section][key] = value;
   }
   void SetConfiguration(const char*, const char*, const char*) override {}
   unsigned int GetConfiguration(const char* section, const char* key, const char* default_value, char* out_buffer,
                                 unsigned int buffer_size, const char* file) override
   {
      const std::string value = Find(section, key, file, default_value);
      strncpy(out_buffer, value.c_str(), buffer_size - 1);
      out_buffer[buffer_size - 1] = 0;
      return static_cast<unsigned int>(strlen(out_buffer));
   }
   unsigned int GetConfiguration(const char*, const char*, const char* default_value, char* out_buffer,
                                 unsigned int buffer_size) override
   {
      strncpy(out_buffer, default_value, buffer_size - 1);
      out_buffer[buffer_size - 1] = 0;
      return static_cast<unsigned int>(strlen(out_buffer));
   }
   unsigned int GetConfigurationInt(const char* section, const char* key, unsigned int default_value, const char* file) override
   {
      const std::string value = Find(section, key, file, "");
      return value.empty() ? default_value : static_cast<unsigned int>(std::stoul(value));
   }
   unsigned int GetConfigurationInt(const char*, const char*, unsigned int default_value) override { return default_value; }
   const char* GetFirstSection() override { return nullptr; }
   const char* GetNextSection() override { return nullptr; }
   const char* GetFirstKey(const char*) override { return nullptr; }
   const char* GetNextKey() override { return nullptr; }

private:
   std::string Find(const char* section, const char* key, const char* file, const char* default_value)
   {
      auto f = files_.find(file);
      if (f == files_.end()) return default_value;
      auto s = f->second.find(section);
      if (s == f->second.end()) return default_value;
      auto k = s->second.find(key);
      return (k == s->second.end()) ? std::string(default_value) : k->second;
   }
   std::map<std::string, std::map<std::string, std::map<std::string, std::string>>> files_;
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
   for (int i = 0; i < 50; ++i)
      machine->RunTimeSlice();
   return machine;
}

}  // namespace

TEST(PeripheralsConfig, SettingsWithoutThePeripheralsSectionKeepTheFormerDevices)
{
   MemoryConfiguration conf_manager;
   const char* path = "peripherals_defaults.ini";
   conf_manager.SetConfiguration("Hardware", "Type", "2", path);
   conf_manager.SetConfiguration("Hardware", "Type_CRTC", "1", path);

   MachineSettings settings;
   settings.Init(&conf_manager);
   ASSERT_TRUE(settings.SetFile(path));
   ASSERT_TRUE(settings.Load(true));
   EXPECT_TRUE(settings.GetExpansionChain().empty());
   EXPECT_EQ("idle_printer", settings.GetPrinterDevice());
   EXPECT_EQ("joystick", settings.GetJoystickDevice(0));
   EXPECT_EQ("", settings.GetJoystickDevice(1));
   EXPECT_FALSE(settings.GetDmp2000AutoLineFeed());
}

TEST(PeripheralsConfig, SettingsRoundTrip)
{
   MemoryConfiguration conf_manager;
   const char* path = "peripherals_roundtrip.ini";

   MachineSettings saved;
   saved.Init(&conf_manager);
   saved.SetExpansionChain({ "multiface2", "playcity" });
   saved.SetPrinterDevice("");                 // nothing on the printer connector
   saved.SetJoystickDevice(1, "joystick");
   saved.SetDmp2000AutoLineFeed(true);
   saved.SetRomBoardSocket(3, "HackIt.rom");
   ASSERT_TRUE(saved.Save(path));

   MachineSettings loaded;
   loaded.Init(&conf_manager);
   ASSERT_TRUE(loaded.SetFile(path));
   ASSERT_TRUE(loaded.Load(true));
   EXPECT_EQ((std::vector<std::string>{ "multiface2", "playcity" }), loaded.GetExpansionChain());
   EXPECT_EQ("", loaded.GetPrinterDevice());
   EXPECT_EQ("joystick", loaded.GetJoystickDevice(0));
   EXPECT_EQ("joystick", loaded.GetJoystickDevice(1));
   EXPECT_TRUE(loaded.GetDmp2000AutoLineFeed());
   EXPECT_EQ("HackIt.rom", loaded.GetRomBoardSocket(3));
   EXPECT_EQ("", loaded.GetRomBoardSocket(4));
}

TEST(PeripheralsConfig, CatalogPlugsTheChainInOrder)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = Boot6128(dirImp, display, log, soundFactory, conf_manager);
   Motherboard* board = machine->GetMotherboard();

   EXPECT_TRUE(board->GetExpansionChain().empty());
   EXPECT_EQ("idle_printer", board->GetPrinterDeviceId());
   EXPECT_EQ("joystick", board->GetJoystickDeviceId(0));
   EXPECT_EQ("", board->GetJoystickDeviceId(1));

   EXPECT_FALSE(board->SetExpansionChain({ "multiface2", "unknown", "playcity" })) << "an unknown device is skipped";
   EXPECT_EQ((std::vector<std::string>{ "multiface2", "playcity" }), board->GetExpansionChain());

   // The same chain again : nothing is unplugged, the Multiface keeps its RAM
   board->GetMultiface()->GetMemory()[0x2100] = 0x5A;
   EXPECT_TRUE(board->SetExpansionChain({ "multiface2", "playcity" }));
   EXPECT_EQ(0x5A, board->GetMultiface()->GetMemory()[0x2100]);

   EXPECT_TRUE(board->SetExpansionChain({ "playcity" }));
   EXPECT_EQ((std::vector<std::string>{ "playcity" }), board->GetExpansionChain());
   EXPECT_FALSE(board->GetExpansionPort()->IsPlugged(board->GetMultiface()));

   EXPECT_TRUE(board->SetPrinterDevice("dmp2000"));
   EXPECT_EQ(board->GetDmp2000(), board->GetPrinterPort()->Device());
   EXPECT_TRUE(board->SetPrinterDevice(""));
   EXPECT_EQ(nullptr, board->GetPrinterPort()->Device());
   EXPECT_FALSE(board->SetPrinterDevice("teletype"));

   EXPECT_TRUE(board->SetJoystickDevice(1, "joystick"));
   EXPECT_EQ(board->GetJoystick(1), board->GetJoystickPort()->Device(1));
   delete machine;
}

TEST(PeripheralsConfig, StateCarriesWhatIsPlugged)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = Boot6128(dirImp, display, log, soundFactory, conf_manager);
   Motherboard* board = machine->GetMotherboard();

   ASSERT_TRUE(board->SetExpansionChain({ "multiface2", "playcity" }));
   ASSERT_TRUE(board->SetPrinterDevice("dmp2000"));
   ASSERT_TRUE(board->SetJoystickDevice(1, "joystick"));
   board->GetExpansionPort()->IoWrite(0xFEE8, 0);   // Multiface paged in
   board->GetMultiface()->GetMemory()[0x2345] = 0xA7;
   board->GetPrinterPort()->Write(0xC1);              // 'A' with /STROBE low : printed once
   ASSERT_EQ("A", board->GetDmp2000()->Text());

   std::vector<unsigned char> state;
   ASSERT_TRUE(MachineState::Save(machine, state));

   // Everything changed, then the state comes back
   ASSERT_TRUE(board->SetExpansionChain({}));
   ASSERT_TRUE(board->SetPrinterDevice("idle_printer"));
   ASSERT_TRUE(board->SetJoystickDevice(1, ""));
   board->GetPrinterPort()->Write(0x00);
   board->GetMultiface()->GetMemory()[0x2345] = 0;

   ASSERT_TRUE(MachineState::Load(machine, state.data(), state.size()));
   EXPECT_EQ((std::vector<std::string>{ "multiface2", "playcity" }), board->GetExpansionChain());
   EXPECT_EQ("dmp2000", board->GetPrinterDeviceId());
   EXPECT_EQ("joystick", board->GetJoystickDeviceId(1));
   EXPECT_TRUE(board->GetMultiface()->IsPagedIn());
   EXPECT_EQ(0xA7, board->GetMultiface()->GetMemory()[0x2345]);
   EXPECT_EQ(0xA7, machine->GetMem()->Get(0x2345));
   EXPECT_EQ(0xC1, board->GetPrinterPort()->Latch());
   EXPECT_EQ("A", board->GetDmp2000()->Text()) << "restoring the latch is not a /STROBE edge";

   // Unplugged in the saved state : unplugged after the load
   ASSERT_TRUE(board->SetExpansionChain({}));
   ASSERT_TRUE(board->SetPrinterDevice(""));
   ASSERT_TRUE(MachineState::Save(machine, state));
   ASSERT_TRUE(board->SetExpansionChain({ "playcity" }));
   ASSERT_TRUE(board->SetPrinterDevice("idle_printer"));
   ASSERT_TRUE(MachineState::Load(machine, state.data(), state.size()));
   EXPECT_TRUE(board->GetExpansionChain().empty());
   EXPECT_EQ("", board->GetPrinterDeviceId());
   delete machine;
}
