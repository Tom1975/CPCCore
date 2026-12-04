#include "gtest/gtest.h"

#include "TestUtils.h"
#include "MachineSettings.h"
#include "MachineState.h"
#include "Motherboard.h"

#include <algorithm>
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
   EXPECT_EQ("0", settings.GetDeviceSetting("dmp2000", "AutoLineFeed", "0"));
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
   saved.SetDeviceSetting("dmp2000", "AutoLineFeed", "1");
   saved.SetDeviceSetting("rom_board", "Socket_3", "HackIt.rom");
   ASSERT_TRUE(saved.Save(path));

   MachineSettings loaded;
   loaded.Init(&conf_manager);
   ASSERT_TRUE(loaded.SetFile(path));
   ASSERT_TRUE(loaded.Load(true));
   EXPECT_EQ((std::vector<std::string>{ "multiface2", "playcity" }), loaded.GetExpansionChain());
   EXPECT_EQ("", loaded.GetPrinterDevice());
   EXPECT_EQ("joystick", loaded.GetJoystickDevice(0));
   EXPECT_EQ("joystick", loaded.GetJoystickDevice(1));
   // Same sections and keys as before the settings were generic : [dmp2000] AutoLineFeed, [rom_board] Socket_<n>
   EXPECT_EQ("1", loaded.GetDeviceSetting("dmp2000", "AutoLineFeed", "0"));
   EXPECT_EQ("HackIt.rom", loaded.GetDeviceSetting("rom_board", "Socket_3", ""));
   EXPECT_EQ("", loaded.GetDeviceSetting("rom_board", "Socket_4", ""));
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

// Device description (IDevice) : every device of every catalogue says what it is, and its settings are well formed
TEST(PeripheralsConfig, EveryDeviceDescribesItself)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = Boot6128(dirImp, display, log, soundFactory, conf_manager);
   Motherboard* board = machine->GetMotherboard();

   const std::vector<IDevice*> devices = board->AllDevices();
   ASSERT_FALSE(devices.empty());
   for (IDevice* device : devices)
   {
      SCOPED_TRACE(device->Id());
      EXPECT_NE(0u, strlen(device->Id()));
      EXPECT_NE(0u, strlen(device->Name()));
      EXPECT_NE(0u, strlen(device->Description()));
      EXPECT_NE(0u, device->Machines());
      const std::vector<IDevice*> same_id = board->FindDevices(device->Id());
      EXPECT_NE(same_id.end(), std::find(same_id.begin(), same_id.end(), device));
      const IDevice::Setting* settings = nullptr;
      const int count = device->Settings(&settings);
      for (int i = 0; i < count; i++)
      {
         SCOPED_TRACE(settings[i].key);
         EXPECT_EQ(&settings[i], device->FindSetting(settings[i].key)) << "keys are unique";
         EXPECT_NE(0u, strlen(settings[i].label));
         EXPECT_NE(nullptr, settings[i].default_value);
         // The value of a device just booted is its default, and a default is a valid value
         // (File, Folder and Image settings go through the engine, which reads or opens them)
         if (settings[i].type != IDevice::Setting::Type::File && settings[i].type != IDevice::Setting::Type::Folder
             && settings[i].type != IDevice::Setting::Type::Image)
         {
            EXPECT_EQ(settings[i].default_value, device->GetSetting(settings[i].key));
            EXPECT_TRUE(device->SetSetting(settings[i].key, settings[i].default_value));
         }
      }
   }
   // Every device once, the two joysticks share their identifier
   EXPECT_EQ(2u, board->FindDevices("joystick").size());
   EXPECT_EQ(board->GetDmp2000(), board->FindDevice("dmp2000"));
   EXPECT_EQ(nullptr, board->FindDevice("teletype"));

   // A 6128 has the expansion connector, not the AUX socket
   EXPECT_TRUE(board->WorksHere(board->GetPlayCity()));
   EXPECT_FALSE(board->WorksHere(board->GetTrojanPhazer()));
   EXPECT_TRUE(board->GetTrojanPhazer()->WorksWith(MachineSettings::PLUS_6128));
   EXPECT_FALSE(board->GetPlayCity()->WorksWith(MachineSettings::GX400));
   delete machine;
}

TEST(PeripheralsConfig, DeviceSettingsGoThroughTheEngine)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = Boot6128(dirImp, display, log, soundFactory, conf_manager);
   Motherboard* board = machine->GetMotherboard();

   // Bool
   EXPECT_TRUE(machine->SetDeviceSetting("dmp2000", "AutoLineFeed", "1"));
   EXPECT_TRUE(board->GetDmp2000()->AutoLineFeed());
   EXPECT_FALSE(machine->SetDeviceSetting("dmp2000", "AutoLineFeed", "yes")) << "not a Bool value";
   EXPECT_TRUE(board->GetDmp2000()->AutoLineFeed());
   EXPECT_FALSE(machine->SetDeviceSetting("dmp2000", "Pitch", "12")) << "unknown key";
   EXPECT_FALSE(machine->SetDeviceSetting("teletype", "AutoLineFeed", "1")) << "unknown device";

   // File : read by the engine, relative to the ROM directory or absolute
   const std::string rom_path = (std::filesystem::temp_directory_path() / "sugarbox_device_setting.rom").string();
   {
      std::vector<unsigned char> rom(0x4000, 0);
      rom[0] = 1;      // background ROM
      rom[4] = 0x10; rom[5] = 0xC0;      // command table at #C010
      const char name[] = "TESTRO";
      memcpy(&rom[0x10], name, 6);
      rom[0x16] = 'M' | 0x80;
      FILE* f = fopen(rom_path.c_str(), "wb");
      ASSERT_NE(nullptr, f);
      fwrite(rom.data(), 1, rom.size(), f);
      fclose(f);
   }
   EXPECT_TRUE(machine->SetDeviceSetting("rom_board", "Socket_6", rom_path));
   EXPECT_TRUE(board->GetRomBoard()->IsFilled(6));
   EXPECT_EQ(rom_path, board->GetRomBoard()->GetSetting("Socket_6"));
   EXPECT_EQ("TESTROM", board->GetRomBoard()->SettingNote("Socket_6"));

   // A file that cannot be read empties the socket : it no longer holds what its setting names
   EXPECT_FALSE(machine->SetDeviceSetting("rom_board", "Socket_6", rom_path + ".missing"));
   EXPECT_FALSE(board->GetRomBoard()->IsFilled(6));
   EXPECT_EQ("", board->GetRomBoard()->GetSetting("Socket_6"));
   EXPECT_TRUE(machine->LoadRomBoardSocket(6, rom_path));
   EXPECT_TRUE(machine->SetDeviceSetting("rom_board", "Socket_6", ""));
   EXPECT_FALSE(board->GetRomBoard()->IsFilled(6));

   // The machine settings keep the values of every device (StoreDeviceSettings), ApplyPeripherals gives them back.
   // Nothing is saved : the values stay in the settings in memory.
   MachineSettings& settings = *machine->GetSettings();
   machine->ApplyPeripherals();
   EXPECT_FALSE(board->GetDmp2000()->AutoLineFeed()) << "the default of the declaration (not in TestConf.ini)";
   ASSERT_TRUE(machine->SetDeviceSetting("dmp2000", "AutoLineFeed", "1"));
   ASSERT_TRUE(machine->LoadRomBoardSocket(2, rom_path));
   machine->StoreDeviceSettings();
   EXPECT_EQ("1", settings.GetDeviceSetting("dmp2000", "AutoLineFeed", "0"));
   EXPECT_EQ(rom_path, settings.GetDeviceSetting("rom_board", "Socket_2", ""));
   ASSERT_TRUE(machine->SetDeviceSetting("dmp2000", "AutoLineFeed", "0"));
   ASSERT_TRUE(machine->SetDeviceSetting("rom_board", "Socket_2", ""));
   machine->ApplyPeripherals();
   EXPECT_TRUE(board->GetDmp2000()->AutoLineFeed());
   EXPECT_TRUE(board->GetRomBoard()->IsFilled(2));
   EXPECT_EQ(rom_path, board->GetRomBoard()->Source(2));

   std::remove(rom_path.c_str());
   delete machine;
}
