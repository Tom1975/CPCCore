#include "gtest/gtest.h"

#include "TestUtils.h"
#include "DeviceDefinition.h"
#include "ExpansionPort.h"
#include "MachineState.h"
#include "MiniJson.h"
#include "Motherboard.h"
#include "RamExpansion.h"
#include "RomBoard.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

// Devices described by a definition file (DeviceDefinition.h) : the JSON reader, the definitions, and the two
// families they describe, ROM boards (RomBoard) and RAM expansions (RamExpansion) (docs/PERIPHERALS.md in SugarboxV2).

namespace
{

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

std::unique_ptr<IExpansionDevice> Define(const std::string& json)
{
   std::string error;
   std::unique_ptr<IExpansionDevice> device = DeviceDefinition::Create(json, error);
   EXPECT_NE(nullptr, device) << error;
   return device;
}

std::string Refused(const std::string& json)
{
   std::string error;
   EXPECT_EQ(nullptr, DeviceDefinition::Create(json, error)) << json;
   return error;
}

const char kRam256[] = R"({ "format": 1, "id": "ram_256k", "name": "256K RAM", "type": "ram_expansion",
                            "banks": 4, "first_bank": 1 })";

// The block of the card a page shows (bank of the card * 4 + block), -1 for none
int ShownBlock(RamExpansion& card, int page)
{
   IExpansionDevice::MemoryWindow window;
   if (!card.GetMemoryWindow(page, window)) return -1;
   EXPECT_TRUE(window.ram_dis);
   EXPECT_EQ(window.read, window.write);
   return static_cast<int>((window.read - card.Ram(0)) / 0x4000);
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------
// JSON reader

TEST(MiniJson, ReadsEveryKindOfValue)
{
   std::string error;
   auto json = MiniJson::Parse(R"( { "a": [1, -2.5, 3e2], "b": { "c": true, "d": false, "e": null },
                                     "s": "x\"y\\\né😀" } )", error);
   ASSERT_NE(nullptr, json) << error;
   ASSERT_TRUE(json->IsObject());
   const MiniJson* a = json->Find("a");
   ASSERT_TRUE(a != nullptr && a->IsArray() && a->Items().size() == 3);
   EXPECT_TRUE(a->Items()[0]->IsInteger());
   EXPECT_EQ(1, a->Items()[0]->Integer());
   EXPECT_FALSE(a->Items()[1]->IsInteger());
   EXPECT_DOUBLE_EQ(-2.5, a->Items()[1]->Number());
   EXPECT_EQ(300, a->Items()[2]->Integer());
   EXPECT_TRUE(json->Find("b")->Find("c")->Bool());
   EXPECT_TRUE(json->Find("b")->Find("e")->IsNull());
   EXPECT_EQ("x\"y\\\n\xC3\xA9\xF0\x9F\x98\x80", json->Find("s")->String());
   EXPECT_EQ(nullptr, json->Find("z"));
}

TEST(MiniJson, ErrorsSayWhere)
{
   std::string error;
   EXPECT_EQ(nullptr, MiniJson::Parse("{\n  \"a\": 1,\n  \"b\" 2\n}", error));
   EXPECT_NE(std::string::npos, error.find("line 3")) << error;
   for (const char* bad : { "", "{", "[1,]", "{\"a\":}", "\"abc", "tru", "01x", "{} {}", "{\"a\":1,}", "\"\t\"" })
   {
      error.clear();
      EXPECT_EQ(nullptr, MiniJson::Parse(bad, error)) << bad;
      EXPECT_FALSE(error.empty()) << bad;
   }
   EXPECT_EQ(nullptr, MiniJson::Parse(std::string(100, '[') + std::string(100, ']'), error)) << "too deep";
}

// ---------------------------------------------------------------------------------------------------------------------
// Definitions

TEST(DeviceDefinition, RomBoardFromItsDefinition)
{
   auto device = Define(R"({ "format": 1, "id": "rombo", "name": "Rombo", "type": "rom_board",
                             "machines": ["464", "6128"], "sockets": 8, "first_number": 1, "decoded_bits": 4,
                             "roms": { "0": "utopia.rom", "7": "protext.rom" } })");
   ASSERT_NE(nullptr, device);
   EXPECT_STREQ("rombo", device->Id());
   EXPECT_STREQ("Rombo", device->Name());
   EXPECT_EQ(IDevice::Category::Memory, device->GetCategory());
   EXPECT_TRUE(device->WorksWith(MachineSettings::OLD_464));
   EXPECT_FALSE(device->WorksWith(MachineSettings::OLD_664));
   EXPECT_NE(0u, strlen(device->Description())) << "a description is made when the file gives none";
   const IDevice::Setting* settings = nullptr;
   ASSERT_EQ(8, device->Settings(&settings));
   EXPECT_STREQ("Socket_7", settings[7].key);
   EXPECT_STREQ("Socket 7 (ROM 8)", settings[7].label);
   EXPECT_STREQ("utopia.rom", settings[0].default_value);
   EXPECT_STREQ("", settings[1].default_value);
   EXPECT_STREQ("protext.rom", settings[7].default_value);
}

TEST(DeviceDefinition, RamExpansionFromItsDefinition)
{
   auto device = Define(kRam256);
   ASSERT_NE(nullptr, device);
   RamExpansion* card = static_cast<RamExpansion*>(device.get());
   EXPECT_EQ(4, card->Banks());
   EXPECT_EQ(1, card->FirstBank());
   EXPECT_EQ(IDevice::kMachinesWithConnectors, card->Machines());
   const IDevice::Setting* settings = nullptr;
   EXPECT_EQ(0, card->Settings(&settings));
}

TEST(DeviceDefinition, MistakesAreRefusedWithTheirReason)
{
   EXPECT_NE(std::string::npos, Refused("[]").find("object"));
   EXPECT_NE(std::string::npos, Refused(R"({ "id": "a", "name": "A", "type": "rom_board" })").find("format"));
   EXPECT_NE(std::string::npos, Refused(R"({ "format": 2, "id": "a", "name": "A", "type": "rom_board" })").find("format"));
   EXPECT_NE(std::string::npos, Refused(R"({ "format": 1, "id": "Big Name", "name": "A", "type": "rom_board" })").find("id"));
   EXPECT_NE(std::string::npos, Refused(R"({ "format": 1, "id": "a", "type": "rom_board" })").find("name"));
   EXPECT_NE(std::string::npos, Refused(R"({ "format": 1, "id": "a", "name": "A", "type": "modem" })").find("type"));
   EXPECT_NE(std::string::npos, Refused(R"({ "format": 1, "id": "a", "name": "A", "type": "rom_board", "socket": 4 })").find("socket"))
      << "a misspelt parameter";
   EXPECT_NE(std::string::npos, Refused(R"({ "format": 1, "id": "a", "name": "A", "type": "rom_board", "sockets": 17 })").find("sockets"));
   EXPECT_NE(std::string::npos, Refused(R"({ "format": 1, "id": "a", "name": "A", "type": "rom_board", "decoded_bits": 6 })").find("decoded_bits"));
   EXPECT_NE(std::string::npos, Refused(R"({ "format": 1, "id": "a", "name": "A", "type": "rom_board", "sockets": 4, "roms": { "4": "x.rom" } })").find("roms"));
   EXPECT_NE(std::string::npos, Refused(R"({ "format": 1, "id": "a", "name": "A", "type": "rom_board", "machines": ["7128"] })").find("machines"));
   EXPECT_NE(std::string::npos, Refused(R"({ "format": 1, "id": "a", "name": "A", "type": "ram_expansion", "banks": 8, "first_bank": 1 })").find("bank 7"))
      << "D5-D3 select 8 banks";
   EXPECT_NE(std::string::npos, Refused(R"({ "format": 1, "id": "a", "name": "A", "type": "ram_expansion", "bank_scheme": "ports" })").find("bank_scheme"));
   // 64 banks with the address bits
   EXPECT_NE(nullptr, Define(R"({ "format": 1, "id": "a", "name": "A", "type": "ram_expansion", "banks": 63, "first_bank": 1, "bank_scheme": "address" })"));
}

// ---------------------------------------------------------------------------------------------------------------------
// RAM expansion : the pages each configuration gives to the card

TEST(RamExpansion, EveryConfigurationAndBankOnEveryPage)
{
   auto device = Define(kRam256);
   RamExpansion& card = *static_cast<RamExpansion*>(device.get());
   card.PowerOn();
   // Block of the bank shown per configuration and page (-1 : the base RAM, or the PAL of a 6128 for c3 page 1)
   const int kBlocks[8][4] = {
      { -1, -1, -1, -1 },   // c0
      { -1, -1, -1, 3 },    // c1
      { 0, 1, 2, 3 },       // c2
      { -1, -1, -1, 3 },    // c3
      { -1, 0, -1, -1 },    // c4
      { -1, 1, -1, -1 },    // c5
      { -1, 2, -1, -1 },    // c6
      { -1, 3, -1, -1 },    // c7
   };
   for (int bank = 0; bank < 8; bank++)
   {
      for (int c = 0; c < 8; c++)
      {
         card.IoWrite(0x7F00, static_cast<unsigned char>(0xC0 | (bank << 3) | c));
         EXPECT_EQ(bank, card.LatchedBank());
         EXPECT_EQ(c, card.Configuration());
         for (int page = 0; page < 4; page++)
         {
            // Banks 1 to 4 are the card's : its bank 0 is the bank 1
            const int expected = (bank >= 1 && bank <= 4 && kBlocks[c][page] >= 0) ? (bank - 1) * 4 + kBlocks[c][page] : -1;
            EXPECT_EQ(expected, ShownBlock(card, page)) << "bank " << bank << " c" << c << " page " << page;
         }
      }
   }
}

TEST(RamExpansion, OnlyTheRamConfigurationRegisterIsTaken)
{
   auto device = Define(kRam256);
   RamExpansion& card = *static_cast<RamExpansion*>(device.get());
   card.PowerOn();
   card.IoWrite(0x7F00, 0xCC);       // bank 1, c4
   ASSERT_EQ(0, ShownBlock(card, 1));
   card.IoWrite(0x7F00, 0x8D);       // Gate Array function 10 (RMR) : not the RAM register
   card.IoWrite(0x7F00, 0x54);       // ink
   card.IoWrite(0xFF00, 0xC0);       // A15 = 1 : not the Gate Array / PAL
   EXPECT_EQ(1, card.LatchedBank());
   EXPECT_EQ(4, card.Configuration());
   // The address scheme is not wired on this card : #7Exx is bank 1 again
   card.IoWrite(0x7E00, 0xCD);
   EXPECT_EQ(1, card.LatchedBank());
   // /RESET : configuration 0, the RAM stays
   card.Ram(0)[0] = 0x42;
   card.Reset();
   EXPECT_EQ(0, card.Configuration());
   EXPECT_EQ(-1, ShownBlock(card, 1));
   EXPECT_EQ(0x42, card.Ram(0)[0]);
   card.PowerOn();
   EXPECT_EQ(0x00, card.Ram(0)[0]) << "power on : the RAM is lost";
}

TEST(RamExpansion, AddressSchemeTakesA10ToA8Inverted)
{
   auto device = Define(R"({ "format": 1, "id": "ram_4m", "name": "4M", "type": "ram_expansion",
                             "banks": 63, "first_bank": 1, "bank_scheme": "address" })");
   RamExpansion& card = *static_cast<RamExpansion*>(device.get());
   card.PowerOn();
   const struct { unsigned short port; unsigned char data; int bank; } kCases[] = {
      { 0x7FFF, 0xC4, 0 }, { 0x7FFF, 0xFC, 7 }, { 0x7EFF, 0xC4, 8 }, { 0x7DFF, 0xCC, 17 }, { 0x78FF, 0xFC, 63 },
   };
   for (const auto& c : kCases)
   {
      card.IoWrite(c.port, c.data);
      EXPECT_EQ(c.bank, card.LatchedBank()) << std::hex << c.port << " " << int(c.data);
   }
   EXPECT_EQ(62 * 4, ShownBlock(card, 1)) << "bank 63 is the card's last";
}

TEST(RamExpansion, ProgramWritesThroughTheCardOnA6128)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = Boot6128(dirImp, display, log, soundFactory, conf_manager);
   Motherboard* board = machine->GetMotherboard();
   std::string error;
   ASSERT_TRUE(board->AddDefinedDevice(Define(kRam256), error)) << error;
   ASSERT_TRUE(board->SetExpansionChain({ "ram_256k" }));
   RamExpansion* card = static_cast<RamExpansion*>(board->FindExpansionDevice("ram_256k"));
   Memory* mem = machine->GetMem();
   mem->Set(0x4000, 0x11);   // base RAM

   // From #8000 (page 2, never banked) : bank 1 c4, write #A5 at #4000 ; c0, copy #4000 to #9000 ;
   // bank 0 c4 (the 64 KB of the 6128), write #3C at #4000 ; c0
   const std::vector<unsigned char> program = {
      0xF3,                         // DI
      0x01, 0x00, 0x7F,             // LD BC,#7F00
      0x3E, 0xCC, 0xED, 0x79,       // LD A,#CC : OUT (C),A   bank 1, c4
      0x3E, 0xA5, 0x32, 0x00, 0x40, // LD A,#A5 : LD (#4000),A
      0x3E, 0xC0, 0xED, 0x79,       // LD A,#C0 : OUT (C),A   c0
      0x3A, 0x00, 0x40, 0x32, 0x00, 0x90,   // LD A,(#4000) : LD (#9000),A
      0x3E, 0xC4, 0xED, 0x79,       // LD A,#C4 : OUT (C),A   bank 0, c4 : the PAL of the 6128
      0x3E, 0x3C, 0x32, 0x00, 0x40, // LD A,#3C : LD (#4000),A
      0x3E, 0xC0, 0xED, 0x79,       // c0
      0x18, 0xFE                    // JR $
   };
   for (size_t i = 0; i < program.size(); i++)
      mem->Set(static_cast<unsigned short>(0x8000 + i), program[i]);
   std::vector<unsigned char> state;
   ASSERT_TRUE(MachineState::Save(machine, state));
   machine->GetProc()->pc_ = 0x8000;
   for (int i = 0; i < 5; ++i)
      machine->RunTimeSlice();

   EXPECT_EQ(0xA5, card->Ram(0)[0]) << "bank 1 is the first bank of the card";
   EXPECT_EQ(0x11, mem->Get(0x9000)) << "c0 : the base RAM was not written";
   EXPECT_EQ(0x11, mem->Get(0x4000));
   EXPECT_EQ(0xA5, card->Ram(0)[0]) << "bank 0 : the 6128 answers, not the card";
   EXPECT_EQ(0, card->Configuration());
   delete machine;
}

TEST(RamExpansion, UpperRomReadsWhileTheCardTakesTheWrites)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = Boot6128(dirImp, display, log, soundFactory, conf_manager);
   Motherboard* board = machine->GetMotherboard();
   std::string error;
   ASSERT_TRUE(board->AddDefinedDevice(Define(kRam256), error)) << error;
   // A ROM board and the RAM expansion on the same page : ROMDIS from the first, RAMDIS from the second
   ASSERT_TRUE(board->SetExpansionChain({ "rom_board", "ram_256k" }));
   RamExpansion* card = static_cast<RamExpansion*>(board->FindExpansionDevice("ram_256k"));
   std::vector<unsigned char> rom(0x4000, 0x77);
   ASSERT_TRUE(board->GetRomBoard()->LoadSocket(5, rom.data(), static_cast<unsigned int>(rom.size())));

   Memory* mem = machine->GetMem();
   board->GetExpansionPort()->IoWrite(0xDF00, 5);
   mem->SetSupROMConnected(true);
   mem->SetLogicalROM(5);
   board->GetExpansionPort()->IoWrite(0x7F00, 0xD1);   // bank 2, c1 : #C000 = block 3 of the card's bank 1
   mem->Set(0xC000, 0x99);
   EXPECT_EQ(0x77, mem->Get(0xC000)) << "the ROM of the board on the reads";
   EXPECT_EQ(0x99, card->Ram(1)[0xC000]) << "the card on the writes";
   mem->SetSupROMConnected(false);
   EXPECT_EQ(0x99, mem->Get(0xC000)) << "ROM off : the card on the reads too";
   delete machine;
}

TEST(RamExpansion, StateKeepsTheLatchAndTheRam)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = Boot6128(dirImp, display, log, soundFactory, conf_manager);
   Motherboard* board = machine->GetMotherboard();
   std::string error;
   ASSERT_TRUE(board->AddDefinedDevice(Define(kRam256), error)) << error;
   ASSERT_TRUE(board->SetExpansionChain({ "ram_256k" }));
   RamExpansion* card = static_cast<RamExpansion*>(board->FindExpansionDevice("ram_256k"));
   board->GetExpansionPort()->IoWrite(0x7F00, 0xE5);   // bank 4, c5
   card->Ram(3)[0x4000 + 0x1234] = 0x5E;   // bank 4 = the card's bank 3, block 1

   std::vector<unsigned char> state;
   ASSERT_TRUE(MachineState::Save(machine, state));
   board->GetExpansionPort()->IoWrite(0x7F00, 0xC0);
   card->Ram(3)[0x4000 + 0x1234] = 0;
   ASSERT_TRUE(MachineState::Load(machine, state.data(), state.size()));
   EXPECT_EQ(4, card->LatchedBank());
   EXPECT_EQ(5, card->Configuration());
   EXPECT_EQ(0x5E, card->Ram(3)[0x4000 + 0x1234]);
   EXPECT_EQ(0x5E, machine->GetMem()->Get(0x4000 + 0x1234)) << "c5 : block 1 at #4000, RAMDIS restored with the state";
   delete machine;
}

// ---------------------------------------------------------------------------------------------------------------------
// ROM board decoding 4 bits

TEST(RomBoard, FourBitsBoardAnswersToSixteenNumbers)
{
   auto device = Define(R"({ "format": 1, "id": "rom4", "name": "4 bits", "type": "rom_board",
                             "sockets": 4, "first_number": 8, "decoded_bits": 4 })");
   RomBoard& roms = *static_cast<RomBoard*>(device.get());
   roms.PowerOn();
   EXPECT_EQ(4, roms.NbSockets());
   EXPECT_EQ(11, roms.SocketNumber(3));
   const struct { unsigned char latch; int socket; } kCases[] = {
      { 8, 0 }, { 11, 3 }, { 0x18, 0 }, { 0xFA, 2 }, { 7, -1 }, { 12, -1 }, { 0x17, -1 },
   };
   for (const auto& c : kCases)
   {
      roms.IoWrite(0xDF00, c.latch);
      EXPECT_EQ(c.socket, roms.SelectedSocket()) << int(c.latch);
   }
   // Empty socket : no ROMDIS
   roms.IoWrite(0xDF00, 8);
   IExpansionDevice::MemoryWindow window;
   EXPECT_FALSE(roms.GetMemoryWindow(3, window));
   std::vector<unsigned char> rom(0x4000, 0x31);
   ASSERT_TRUE(roms.LoadSocket(0, rom.data(), static_cast<unsigned int>(rom.size())));
   EXPECT_TRUE(roms.GetMemoryWindow(3, window));
   EXPECT_TRUE(window.rom_dis);
   EXPECT_FALSE(roms.GetMemoryWindow(1, window));
}

// ---------------------------------------------------------------------------------------------------------------------
// The folder of definition files

TEST(DeviceDefinition, FolderIsReadInNameOrder)
{
   DirectoriesImp dirImp; CDisplay display; Log log;
   SoundFactory soundFactory; ConfigurationManager conf_manager;
   EmulatorEngine* machine = Boot6128(dirImp, display, log, soundFactory, conf_manager);
   Motherboard* board = machine->GetMotherboard();

   const std::filesystem::path folder = std::filesystem::temp_directory_path() / "sugarbox_device_definitions";
   std::filesystem::remove_all(folder);
   std::filesystem::create_directories(folder);
   auto write = [&folder](const char* name, const std::string& text)
   {
      std::ofstream(folder / name, std::ios::binary) << text;
   };
   write("a_ram.json", kRam256);
   write("b_same_id.json", kRam256);
   write("c_broken.json", "{ \"format\": 1, ");
   write("d_builtin_id.json", R"({ "format": 1, "id": "playcity", "name": "P", "type": "rom_board" })");
   write("e_rom.json", R"({ "format": 1, "id": "rom8", "name": "ROM 8", "type": "rom_board", "sockets": 8 })");
   write("notes.txt", "not a definition");

   const std::vector<std::string> messages = machine->LoadDeviceDefinitions(folder.string());
   ASSERT_EQ(3u, messages.size());
   EXPECT_NE(std::string::npos, messages[0].find("b_same_id.json"));
   EXPECT_NE(std::string::npos, messages[0].find("already"));
   EXPECT_NE(std::string::npos, messages[1].find("c_broken.json"));
   EXPECT_NE(std::string::npos, messages[2].find("d_builtin_id.json"));
   ASSERT_EQ(2u, board->DefinedDevices().size());
   EXPECT_NE(nullptr, board->FindExpansionDevice("ram_256k"));
   EXPECT_NE(nullptr, board->FindExpansionDevice("rom8"));
   // In the catalogue, after the built-in cards ; plugged and configured as any other device
   EXPECT_STREQ("rom8", board->ExpansionCatalog().back()->Id());
   EXPECT_TRUE(board->SetExpansionChain({ "rom8" }));
   EXPECT_FALSE(machine->SetDeviceSetting("rom8", "Socket_8", "")) << "8 sockets : 0 to 7";
   EXPECT_TRUE(machine->SetDeviceSetting("rom8", "Socket_7", ""));

   EXPECT_TRUE(machine->LoadDeviceDefinitions((folder / "missing").string()).empty());
   std::filesystem::remove_all(folder);
   delete machine;
}
