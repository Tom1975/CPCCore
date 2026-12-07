#include "gtest/gtest.h"

#include "TestUtils.h"
#include "CslScript.h"
#include "ExpansionPort.h"
#include "M4Board.h"
#include "FatImageStorage.h"
#include "Motherboard.h"
#include "HostNetwork.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <thread>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

// M4 Board (M4Board.h) : the protocol of m4info.txt ("Developer information") on a host folder, then the M4 ROM of
// the firmware v2.0.8 on a 6128.

namespace fs = std::filesystem;

namespace
{

class M4Folder
{
public:
   explicit M4Folder(const char* name) : path_(fs::temp_directory_path() / name)
   {
      std::error_code error;
      fs::remove_all(path_, error);
      fs::create_directories(path_);
   }
   ~M4Folder()
   {
      std::error_code error;
      for (auto& entry : fs::recursive_directory_iterator(path_, error))
         fs::permissions(entry.path(), fs::perms::owner_all, fs::perm_options::add, error);
      fs::remove_all(path_, error);
   }
   const fs::path& Path() const { return path_; }
   void Write(const std::string& name, const std::string& content) const
   {
      fs::create_directories((path_ / name).parent_path());
      std::ofstream(path_ / name, std::ios::binary) << content;
   }
   std::string Content(const std::string& name) const
   {
      std::ifstream stream(path_ / name, std::ios::binary);
      return std::string((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
   }
   std::unique_ptr<IHostStorage> Storage() const
   {
      return std::unique_ptr<IHostStorage>(new HostFolderStorage(path_.u8string()));
   }

private:
   fs::path path_;
};

std::vector<unsigned char> Bytes(const std::string& text, bool terminator = true)
{
   std::vector<unsigned char> bytes(text.begin(), text.end());
   if (terminator) bytes.push_back(0);
   return bytes;
}

std::vector<unsigned char> With(unsigned char first, const std::vector<unsigned char>& rest)
{
   std::vector<unsigned char> bytes = { first };
   bytes.insert(bytes.end(), rest.begin(), rest.end());
   return bytes;
}

std::string Text(const std::vector<unsigned char>& data, size_t from = 0)
{
   std::string text;
   for (size_t i = from; i < data.size() && data[i] != 0; i++) text += static_cast<char>(data[i]);
   return text;
}

// A card with a minimal ROM : the table at #FF00 (response buffer #E800, configuration #F400)
struct Card
{
   explicit Card(const M4Folder& folder)
   {
      std::vector<unsigned char> rom(M4Board::kRomSize, 0);
      rom[0] = 1;
      rom[0x3F02] = 0x00; rom[0x3F03] = 0xE8;
      rom[0x3F04] = 0x00; rom[0x3F05] = 0xF4;
      rom[0x3F06] = 0x00; rom[0x3F07] = 0xF6;   // socket structures
      EXPECT_TRUE(m4.SetFileSetting("Rom", "test.rom", rom.data(), rom.size()));
      EXPECT_TRUE(m4.SetStorageSetting("SdCard", folder.Path().u8string(), folder.Storage()));
      m4.PowerOn();
   }
   // fd and result of C_OPEN
   std::pair<int, int> Open(unsigned char mode, const std::string& name)
   {
      const std::vector<unsigned char> out = m4.Send(M4Board::C_OPEN, With(mode, Bytes(name)));
      return out.size() >= 2 ? std::make_pair(static_cast<int>(out[0]), static_cast<int>(out[1])) : std::make_pair(-1, -1);
   }
   std::vector<std::string> Dir(const std::string& args = std::string(), int max_name = -1)
   {
      m4.Send(M4Board::C_DIRSETARGS, Bytes(args));
      std::vector<std::string> entries;
      for (int i = 0; i < 100; i++)
      {
         const std::vector<unsigned char> out = m4.Send(M4Board::C_READDIR, max_name < 0 ? std::vector<unsigned char>()
                                                                               : std::vector<unsigned char> { static_cast<unsigned char>(max_name) });
         if (out.empty()) break;
         entries.push_back(Text(out));
      }
      return entries;
   }
   M4Board m4;
};

}  // namespace

TEST(M4Board, RomPageAtItsNumberAndCommandPorts)
{
   M4Folder sd("sugarbox_m4_rom");
   Card card(sd);
   M4Board& m4 = card.m4;
   IExpansionDevice::MemoryWindow window;
   EXPECT_EQ(6, m4.RomSlot()) << "ROM 6 by default (firmware v1.0.1 and later)";
   EXPECT_FALSE(m4.GetMemoryWindow(3, window));
   m4.IoWrite(0xDF00, 6);   // ROM select (A13 = 0)
   ASSERT_TRUE(m4.GetMemoryWindow(3, window));
   EXPECT_TRUE(window.rom_dis);
   EXPECT_FALSE(window.ram_dis) << "the writes of #C000-#FFFF still go to the RAM";
   EXPECT_EQ(1, window.read[0]);
   EXPECT_FALSE(m4.GetMemoryWindow(2, window));
   m4.IoWrite(0xDF00, 7);
   EXPECT_FALSE(m4.GetMemoryWindow(3, window));
   EXPECT_TRUE(m4.SetSetting("RomSlot", "7"));
   EXPECT_TRUE(m4.GetMemoryWindow(3, window));

   // A command : bytes on #FE00, run on an OUT to #FC00 ; the size byte is not used (UniDOS leaves it at 0)
   for (unsigned char b : { 0, M4Board::C_GETPATH & 0xFF, M4Board::C_GETPATH >> 8 }) m4.IoWrite(0xFE00, b);
   m4.IoWrite(0xFC00, 0);
   const unsigned char* response = m4.Rom() + 0x2800;
   EXPECT_EQ(4, response[0]) << "size : the command and \"/\" with its 0";
   EXPECT_EQ(0x13, response[1]);
   EXPECT_EQ(0x43, response[2]);
   EXPECT_EQ('/', response[3]);

   // C_CONFIG (area at #FF04) and C_ROMWRITE write the page ; kept by a reset of the CPC, not by a power cycle
   m4.Send(M4Board::C_CONFIG, { 5, 0xAA, 0xBB });
   EXPECT_EQ(0xAA, m4.Rom()[0x3405]);
   EXPECT_EQ(0xBB, m4.Rom()[0x3406]);
   m4.Send(M4Board::C_ROMWRITE, { 0x01, 0x00, 0x01, 0x00, 0x00, 0x5A });
   EXPECT_EQ(0x5A, m4.Rom()[1]);
   m4.Reset();
   EXPECT_EQ(0xAA, m4.Rom()[0x3405]);
   m4.PowerOn();
   EXPECT_EQ(0, m4.Rom()[0x3405]);
   EXPECT_EQ(0, m4.Rom()[1]);

   // C_M4OFF : the ROM is off until the next power on
   m4.Send(M4Board::C_M4OFF, {});
   EXPECT_FALSE(m4.GetMemoryWindow(3, window));
   m4.PowerOn();
   m4.IoWrite(0xDF00, 7);
   EXPECT_TRUE(m4.GetMemoryWindow(3, window));

   // A M4ROM.BIN at the root of the card replaces the ROM at power on
   sd.Write("m4rom.bin", std::string(1, '\x02'));
   m4.PowerOn();
   EXPECT_EQ(2, m4.Rom()[0]);
}

TEST(M4Board, OpenReadWriteSeekAndClose)
{
   M4Folder sd("sugarbox_m4_files");
   sd.Write("Hello.bas", "0123456789");
   sd.Write("Games/Long name.bin", "ABC");
   Card card(sd);
   M4Board& m4 = card.m4;

   // AMSDOS descriptors : 1 to read, 2 to write ; a name without type tries .BAS
   EXPECT_EQ(std::make_pair(1, 0), card.Open(M4Board::FA_READ, "HELLO"));
   EXPECT_EQ(std::make_pair(0xFF, 20), card.Open(M4Board::FA_READ, "HELLO.BAS")) << "descriptor 1 already open";
   std::vector<unsigned char> out = m4.Send(M4Board::C_READ, { 1, 4, 0 });
   ASSERT_EQ(5u, out.size());
   EXPECT_EQ(0, out[0]);
   EXPECT_EQ("0123", std::string(out.begin() + 1, out.end()));
   EXPECT_EQ(std::vector<unsigned char>({ 4, 0, 0, 0 }), m4.Send(M4Board::C_FTELL, { 1 }));
   EXPECT_EQ(std::vector<unsigned char>({ 10, 0, 0, 0 }), m4.Send(M4Board::C_FSIZE, { 1 }));
   // C_READ2 : result 20 once the end is reached, size at +1, data at +5
   out = m4.Send(M4Board::C_READ2, { 1, 0, 8 });
   ASSERT_EQ(11u, out.size());
   EXPECT_EQ(20, out[0]);
   EXPECT_EQ(6, out[1] | (out[2] << 8));
   EXPECT_EQ("456789", std::string(out.begin() + 5, out.end()));
   EXPECT_EQ(std::vector<unsigned char>({ 1 }), m4.Send(M4Board::C_EOF, { 1 }));
   EXPECT_EQ(std::vector<unsigned char>({ 0 }), m4.Send(M4Board::C_SEEK, { 1, 2, 0, 0, 0 }));
   EXPECT_EQ(std::vector<unsigned char>({ 0 }), m4.Send(M4Board::C_EOF, { 1 }));
   EXPECT_EQ(std::vector<unsigned char>({ 0 }), m4.Send(M4Board::C_CLOSE, { 1 }));
   EXPECT_EQ(std::vector<unsigned char>({ 0xFF }), m4.Send(M4Board::C_CLOSE, { 1 })) << "not open : 255 (init_count of the ROM)";

   // Long names and 8.3 aliases, paths, missing files
   EXPECT_EQ(std::make_pair(3, 0), card.Open(M4Board::FA_READ | M4Board::FA_REALMODE, "/games/LONGNA~1.BIN"));
   EXPECT_EQ(std::make_pair(4, 0), card.Open(M4Board::FA_READ | M4Board::FA_REALMODE, "games/long name.bin"));
   EXPECT_EQ(4, card.Open(M4Board::FA_READ, "NOTHERE").second) << "FR_NO_FILE";
   EXPECT_EQ(5, card.Open(M4Board::FA_READ, "NODIR/FILE").second) << "FR_NO_PATH";
   EXPECT_EQ(4, card.Open(M4Board::FA_READ, "GAMES").second) << "a directory is not a file";

   // Writing : create, write in chunks, close
   EXPECT_EQ(std::make_pair(2, 0), card.Open(M4Board::FA_WRITE | M4Board::FA_CREATE_ALWAYS, "OUT.BIN"));
   EXPECT_EQ(std::vector<unsigned char>({ 0 }), m4.Send(M4Board::C_WRITE, With(2, Bytes("abc", false))));
   EXPECT_EQ(std::vector<unsigned char>({ 0 }), m4.Send(M4Board::C_WRITE, With(2, Bytes("de", false))));
   EXPECT_EQ(std::vector<unsigned char>({ 7 }), m4.Send(M4Board::C_WRITE, With(3, Bytes("x", false)))) << "read only descriptor";
   EXPECT_EQ(std::vector<unsigned char>({ 0 }), m4.Send(M4Board::C_CLOSE, { 2 }));
   EXPECT_EQ("abcde", sd.Content("OUT.BIN"));
   EXPECT_EQ(8, card.Open(M4Board::FA_WRITE | M4Board::FA_CREATE_NEW, "out.bin").second) << "FR_EXIST";

   // A write protected card
   m4.Card()->SetReadOnly(true);
   EXPECT_EQ(10, card.Open(M4Board::FA_WRITE | M4Board::FA_CREATE_ALWAYS, "NEW.BIN").second) << "FR_WRITE_PROTECTED";
}

TEST(M4Board, MicroSdCardImage)
{
   // An image with its FAT : the same commands as on a folder ; the last medium set is in the slot
   M4Folder sd("sugarbox_m4_image");
   sd.Write("folder.txt", "on the folder");
   const std::string image = (sd.Path() / "card.img").u8string();
   ASSERT_TRUE(FatImageStorage::Create(image, 8ull << 20));
   {
      FatImageStorage fat(image);
      IHostStorage::Handle h = fat.Open("Games/Long name.bin", IHostStorage::OpenMode::Create);
      EXPECT_EQ(IHostStorage::kNoHandle, h) << "no directory yet";
      ASSERT_TRUE(fat.MakeDirectory("Games"));
      h = fat.Open("Games/Long name.bin", IHostStorage::OpenMode::Create);
      ASSERT_NE(IHostStorage::kNoHandle, h);
      fat.Write(h, reinterpret_cast<const unsigned char*>("ABC"), 3);
      fat.Close(h);
   }
   Card card(sd);
   M4Board& m4 = card.m4;
   EXPECT_FALSE(m4.SetStorageSetting("SdImage", image, std::unique_ptr<IHostStorage>(new HostImageStorage(image))))
      << "an image is read through its FAT";
   ASSERT_TRUE(m4.SetStorageSetting("SdImage", image, std::unique_ptr<IHostStorage>(new FatImageStorage(image))));
   EXPECT_EQ(image, m4.GetSetting("SdImage"));
   EXPECT_EQ("", m4.SettingNote("SdImage"));
   EXPECT_EQ("not used : the other medium is in the microSD slot", m4.SettingNote("SdCard"));

   EXPECT_EQ(4, card.Open(M4Board::FA_READ, "FOLDER.TXT").second) << "the folder is out";
   EXPECT_EQ(std::make_pair(3, 0), card.Open(M4Board::FA_READ | M4Board::FA_REALMODE, "/games/LONGNA~1.BIN"));
   std::vector<unsigned char> out = m4.Send(M4Board::C_READ, { 3, 3, 0 });
   ASSERT_EQ(4u, out.size());
   EXPECT_EQ("ABC", std::string(out.begin() + 1, out.end()));
   EXPECT_EQ(std::vector<unsigned char>({ 0 }), m4.Send(M4Board::C_CLOSE, { 3 }));
   EXPECT_EQ(std::make_pair(2, 0), card.Open(M4Board::FA_WRITE | M4Board::FA_CREATE_ALWAYS, "Saved by the CPC.bin"));
   EXPECT_EQ(std::vector<unsigned char>({ 0 }), m4.Send(M4Board::C_WRITE, With(2, Bytes("xyz", false))));
   EXPECT_EQ(std::vector<unsigned char>({ 0 }), m4.Send(M4Board::C_CLOSE, { 2 }));
   // Its long name when it fits, else the short name of the FAT
   EXPECT_EQ(std::vector<std::string>({ ">Games           ", "SAVEDB~1.BIN   1K" }), card.Dir());

   // Removing the folder setting leaves the image ; removing the image empties the slot
   ASSERT_TRUE(m4.SetStorageSetting("SdCard", "", nullptr));
   ASSERT_NE(nullptr, m4.Card());
   ASSERT_TRUE(m4.SetStorageSetting("SdImage", "", nullptr));
   EXPECT_EQ(nullptr, m4.Card());
   {
      FatImageStorage fat(image);
      IHostStorage::Entry entry;
      ASSERT_TRUE(fat.Stat("Saved by the CPC.bin", entry));
      EXPECT_EQ(3u, entry.size);
   }
}

TEST(M4Board, DirectoryEntriesAndPaths)
{
   M4Folder sd("sugarbox_m4_dir");
   sd.Write("HELLO.BAS", std::string(1500, 'x'));
   sd.Write("a long name.txt", "x");
   sd.Write("GAMES/PROG.BAS", "x");
   Card card(sd);
   M4Board& m4 = card.m4;
   fs::permissions(sd.Path() / "HELLO.BAS", fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write,
                   fs::perm_options::remove);

   // Short form (CAT, |DIR) : "NAME    .EXT" + size ; directories '>' + 16 characters
   m4.Send(M4Board::C_DIRSETARGS, Bytes(""));
   std::vector<unsigned char> out = m4.Send(M4Board::C_READDIR, {});
   ASSERT_EQ(18u, out.size());
   EXPECT_EQ(">GAMES           ", Text(out));
   out = m4.Send(M4Board::C_READDIR, {});
   ASSERT_EQ(20u, out.size());
   EXPECT_EQ(std::string("HELLO   .") + static_cast<char>('B' | 0x80) + "AS   2K", Text(out)) << "read only : bit 7 of the type";
   EXPECT_EQ(2, out[18] | (out[19] << 8)) << "size in KB for the AMSDOS catalogue";
   EXPECT_EQ("ALONGN~1.TXT   1K", Text(m4.Send(M4Board::C_READDIR, {})));
   EXPECT_TRUE(m4.Send(M4Board::C_READDIR, {}).empty()) << "the end : response size 2";

   // Long form (|LS) and wildcards
   EXPECT_EQ(std::vector<std::string>({ ">GAMES", "HELLO.BAS", "a long name" }), card.Dir("", 11));
   EXPECT_EQ(1u, card.Dir("*.bas").size());
   EXPECT_EQ(1u, card.Dir("games").size());
   EXPECT_EQ(1u, card.Dir("games/*.BAS").size());

   // CD, GETPATH, ".." ; an unknown directory : 255
   EXPECT_EQ(std::vector<unsigned char>({ 0 }), m4.Send(M4Board::C_CD, Bytes("games")));
   EXPECT_EQ("/GAMES", Text(m4.Send(M4Board::C_GETPATH, {})));
   EXPECT_EQ(std::make_pair(1, 0), card.Open(M4Board::FA_READ, "PROG"));
   EXPECT_EQ(std::vector<unsigned char>({ 0xFF }), m4.Send(M4Board::C_CD, Bytes("nothing")));
   EXPECT_EQ(std::vector<unsigned char>({ 0 }), m4.Send(M4Board::C_CD, Bytes("..")));
   EXPECT_EQ("/", Text(m4.Send(M4Board::C_GETPATH, {})));

   // C_FSTAT : size, attributes, short and long names
   out = m4.Send(M4Board::C_FSTAT, Bytes("a long name.txt"));
   ASSERT_EQ(281u, out.size());
   EXPECT_EQ(0, out[0]);
   EXPECT_EQ(1, out[1]);
   EXPECT_EQ(0x20, out[9]);
   EXPECT_EQ("ALONGN~1.TXT", Text(out, 10));
   EXPECT_EQ("a long name.txt", Text(out, 23));
   EXPECT_EQ(0x21, m4.Send(M4Board::C_FSTAT, Bytes("hello.bas"))[9]) << "read only, archive";

   // MKDIR, REN, COPYF, ERA : result, then a text on an error
   EXPECT_EQ(std::vector<unsigned char>({ 0, 0 }), m4.Send(M4Board::C_MAKEDIR, Bytes("NEW")));
   EXPECT_TRUE(fs::is_directory(sd.Path() / "NEW"));
   out = m4.Send(M4Board::C_MAKEDIR, Bytes("new"));
   EXPECT_EQ(8, out[0]);
   EXPECT_FALSE(Text(out, 1).empty());
   EXPECT_EQ(0, m4.Send(M4Board::C_RENAME, Bytes(std::string("NEW/B.TXT\0a long name.txt", 25)))[0]);
   EXPECT_TRUE(fs::exists(sd.Path() / "NEW" / "B.TXT"));
   EXPECT_EQ(0, m4.Send(M4Board::C_COPYFILE, Bytes(std::string("new/b.txt\0C.TXT", 15)))[0]);
   EXPECT_EQ("x", sd.Content("C.TXT"));
   EXPECT_EQ(7, m4.Send(M4Board::C_ERASEFILE, Bytes("HELLO.BAS"))[0]) << "read only";
   EXPECT_EQ(0, m4.Send(M4Board::C_ERASEFILE, Bytes("*.TXT"))[0]);
   EXPECT_FALSE(fs::exists(sd.Path() / "C.TXT"));
   EXPECT_EQ(4, m4.Send(M4Board::C_ERASEFILE, Bytes("NONE.BAS"))[0]);
   EXPECT_EQ("\r\n", Text(m4.Send(M4Board::C_FREE, {})).substr(0, 2));
}

namespace
{
// A DSK image (standard, 40 tracks of 9 sectors #C1-#C9 : the DATA format), the sectors filled with #E5
struct TestDsk
{
   static constexpr size_t kTrackSize = 0x100 + 9 * 512;
   TestDsk() : data(0x100 + 40 * kTrackSize, 0xE5)
   {
      std::fill(data.begin(), data.begin() + 0x100, 0);
      const char tag[] = "MV - CPCEMU Disk-File\r\nDisk-Info\r\n";
      std::copy(tag, tag + sizeof tag - 1, data.begin());
      data[0x30] = 40;
      data[0x31] = 1;
      data[0x32] = kTrackSize & 0xFF;
      data[0x33] = kTrackSize >> 8;
      for (int t = 0; t < 40; t++)
      {
         unsigned char* track = &data[0x100 + t * kTrackSize];
         std::fill(track, track + 0x100, 0);
         const char track_tag[] = "Track-Info\r\n";
         std::copy(track_tag, track_tag + sizeof track_tag - 1, track);
         track[0x10] = static_cast<unsigned char>(t);
         track[0x14] = 2;
         track[0x15] = 9;
         for (int s = 0; s < 9; s++)
         {
            track[0x18 + 8 * s] = static_cast<unsigned char>(t);
            track[0x18 + 8 * s + 2] = static_cast<unsigned char>(0xC1 + s);
            track[0x18 + 8 * s + 3] = 2;
         }
      }
   }
   // Offset of a sector in the image
   static size_t Offset(int track, int id) { return 0x100 + track * kTrackSize + 0x100 + (id - 0xC1) * 512; }
   // Block of 1 KB : two sectors, from the start of the DATA format
   unsigned char* Block(int block) { return &data[Offset((block * 2) / 9, 0xC1 + (block * 2) % 9)]; }
   // A directory entry : user 0, "NAME    EXT", records, blocks ; and the content of the blocks
   void AddFile(int entry, const std::string& short_name, const std::string& content, std::vector<int> blocks,
                bool system = false, bool read_only = false)
   {
      unsigned char* e = &data[Offset(0, 0xC1)] + entry * 32;
      std::fill(e, e + 32, 0);
      for (int i = 0; i < 11; i++) e[1 + i] = static_cast<unsigned char>(short_name[i]);
      if (read_only) e[9] |= 0x80;
      if (system) e[10] |= 0x80;
      e[15] = static_cast<unsigned char>((content.size() + 127) / 128);
      for (size_t b = 0; b < blocks.size(); b++)
      {
         e[16 + b] = static_cast<unsigned char>(blocks[b]);
         // A block is two sectors : not always next to each other in the image (#C9 of a track, #C1 of the next)
         for (size_t i = 0; i < 1024 && b * 1024 + i < content.size(); i++)
         {
            const int logical = blocks[b] * 2 + static_cast<int>(i / 512);
            data[Offset(logical / 9, 0xC1 + logical % 9) + i % 512] = static_cast<unsigned char>(content[b * 1024 + i]);
         }
      }
   }
   std::string Bytes() const { return std::string(data.begin(), data.end()); }
   std::vector<unsigned char> data;
};

std::string RomConfigFile(const std::vector<int>& header, const std::vector<std::pair<int, int>>& flags)
{
   std::string config(32 + 32 * 33, '\0');
   for (size_t i = 0; i < header.size(); i++)
      for (int b = 0; b < 4; b++) config[i * 4 + b] = static_cast<char>(header[i] >> (8 * b));
   for (const auto& flag : flags) config[32 + flag.first * 33] = static_cast<char>(flag.second);
   return config;
}
}  // namespace

TEST(M4Board, RomSlotsAndLowerRomFromTheM4Folder)
{
   M4Folder sd("sugarbox_m4_slots");
   fs::create_directories(sd.Path() / "M4");
   Card card(sd);
   M4Board& m4 = card.m4;
   IExpansionDevice::MemoryWindow window;

   // First start with a /M4 folder : the card writes its two files, no ROM in the slots
   EXPECT_EQ(32u + 32 * 33, sd.Content("M4/romconfig.bin").size());
   EXPECT_EQ(32u * 0x4000, sd.Content("M4/romslots.bin").size());
   EXPECT_TRUE(m4.HasRomConfig());
   EXPECT_EQ(6, m4.RomSlot()) << "the setting, written as the M4 ROM number";

   // A ROM in slot 3 (|ROMUP : flag 2), the lower ROM in slot 31, the M4 ROM at 7 ; |ROMUPD
   std::string slots(32 * 0x4000, '\0');
   slots[3 * 0x4000] = 0x33;
   slots[31 * 0x4000] = 0x31;
   sd.Write("M4/romslots.bin", slots);
   sd.Write("M4/romconfig.bin", RomConfigFile({ 32, 7, 1, 0, 1, 31, 0, 0 }, { { 3, 2 }, { 31, 1 } }));
   m4.Send(M4Board::C_ROMSUPDATE, {});
   EXPECT_EQ(7, m4.RomSlot());
   ASSERT_NE(nullptr, m4.SlotRom(3));
   EXPECT_EQ(0x33, m4.SlotRom(3)[0]);
   EXPECT_EQ(nullptr, m4.SlotRom(4));
   EXPECT_EQ(1, sd.Content("M4/romconfig.bin")[32 + 3 * 33]) << "flashed : the flag written back to 1";

   // Upper ROMs : the latch selects the M4 ROM or a slot ; the lower ROM over #0000-#3FFF
   m4.IoWrite(0xDF00, 3);
   ASSERT_TRUE(m4.GetMemoryWindow(3, window));
   EXPECT_EQ(0x33, window.read[0]);
   m4.IoWrite(0xDF00, 7);
   ASSERT_TRUE(m4.GetMemoryWindow(3, window));
   EXPECT_EQ(1, window.read[0]) << "the M4 ROM";
   m4.IoWrite(0xDF00, 6);
   EXPECT_FALSE(m4.GetMemoryWindow(3, window));
   ASSERT_TRUE(m4.GetMemoryWindow(0, window));
   EXPECT_TRUE(window.rom_dis);
   EXPECT_EQ(0x31, window.read[0]);
   EXPECT_FALSE(m4.GetMemoryWindow(1, window));
   // C_ROMLOW : 0 the lower ROM of the CPC, 1 the slot again
   m4.Send(M4Board::C_ROMLOW, { 0 });
   EXPECT_FALSE(m4.GetMemoryWindow(0, window));
   m4.Send(M4Board::C_ROMLOW, { 1 });
   EXPECT_TRUE(m4.GetMemoryWindow(0, window));

   // /RESET : |ROMSOFF and |M4ROMOFF reset the CPC through the connector
   ExpansionPort port;
   int resets = 0;
   port.ConnectReset([&resets] { ++resets; });
   ASSERT_TRUE(port.Plug(&m4));
   // |ROMSOFF,3,0 : every ROM of the card off but the number 3, no reset ; until the power is cut
   m4.Send(M4Board::C_ROMSOFF, { 3, 0 });
   EXPECT_EQ(0, resets);
   m4.IoWrite(0xDF00, 7);
   EXPECT_FALSE(m4.GetMemoryWindow(3, window));
   EXPECT_FALSE(m4.GetMemoryWindow(0, window));
   m4.IoWrite(0xDF00, 3);
   EXPECT_TRUE(m4.GetMemoryWindow(3, window));
   m4.Reset();
   EXPECT_TRUE(m4.GetMemoryWindow(3, window)) << "kept by a reset";
   m4.IoWrite(0xDF00, 7);
   EXPECT_FALSE(m4.GetMemoryWindow(3, window));
   m4.PowerOn();
   m4.IoWrite(0xDF00, 7);
   EXPECT_TRUE(m4.GetMemoryWindow(3, window));
   m4.Send(M4Board::C_ROMSOFF, { 0xFF, 1 });
   EXPECT_EQ(1, resets) << "|ROMSOFF : reset";
   m4.PowerOn();
   m4.Send(M4Board::C_M4OFF, {});
   EXPECT_EQ(2, resets) << "|M4ROMOFF : reset";
   m4.IoWrite(0xDF00, 7);
   EXPECT_FALSE(m4.GetMemoryWindow(3, window));
   port.Unplug(&m4);

   // Flag 3 : the ROM removed, the flag written back to 0
   sd.Write("M4/romconfig.bin", RomConfigFile({ 32, 7, 1, 0, 0, 31, 0, 0 }, { { 3, 3 } }));
   m4.Send(M4Board::C_ROMSUPDATE, {});
   EXPECT_EQ(nullptr, m4.SlotRom(3));
   EXPECT_EQ(0, sd.Content("M4/romconfig.bin")[32 + 3 * 33]);
   EXPECT_FALSE(m4.GetMemoryWindow(0, window)) << "lower ROM replacement disabled";
}

TEST(M4Board, DskImageAsADirectory)
{
   M4Folder sd("sugarbox_m4_dsk");
   TestDsk dsk;
   std::string prog;
   for (int i = 0; i < 1280; i++) prog += static_cast<char>('A' + i % 26);
   dsk.AddFile(0, "PROG    BAS", prog, { 2, 3 });
   dsk.AddFile(1, "HIDDEN  BIN", std::string(128, 'h'), { 4 }, true);
   dsk.AddFile(2, "RO      TXT", std::string(128, 'r'), { 5 }, false, true);
   sd.Write("Games/Game.dsk", dsk.Bytes());
   Card card(sd);
   M4Board& m4 = card.m4;

   // |CD into the image, whatever the case ; its path
   EXPECT_EQ(std::vector<unsigned char>({ 0 }), m4.Send(M4Board::C_CD, Bytes("games/GAME.DSK")));
   EXPECT_TRUE(m4.InDsk());
   EXPECT_EQ("/Games/Game.dsk", Text(m4.Send(M4Board::C_GETPATH, {})));
   // Its files, the system ones hidden ; read only : bit 7 of the type
   EXPECT_EQ(std::vector<std::string>({ "PROG.BAS", "RO.TXT" }), card.Dir("", 12));
   m4.Send(M4Board::C_DIRSETARGS, Bytes(""));
   EXPECT_EQ("PROG    .BAS   2K", Text(m4.Send(M4Board::C_READDIR, {})));
   EXPECT_EQ(std::string("RO      .") + static_cast<char>('T' | 0x80) + "XT   1K", Text(m4.Send(M4Board::C_READDIR, {})));
   EXPECT_EQ(std::vector<std::string>({ "PROG.BAS" }), card.Dir("*.BAS", 12));
   // Free : 180 blocks, 2 for the directory, 4 used
   EXPECT_EQ("\r\n174K free\r\n\r\n", Text(m4.Send(M4Board::C_FREE, {})));

   // Read : "PROG" finds PROG.BAS (AMSDOS types), a system file opens
   EXPECT_EQ(std::make_pair(1, 0), card.Open(M4Board::FA_READ, "prog"));
   EXPECT_EQ(std::vector<unsigned char>({ 0, 5, 0, 0 }), m4.Send(M4Board::C_FSIZE, { 1 }));
   std::vector<unsigned char> out = m4.Send(M4Board::C_READ, { 1, 0, 8 });
   ASSERT_EQ(1281u, out.size());
   EXPECT_EQ(prog, std::string(out.begin() + 1, out.end())) << "the two blocks, across tracks 0 and 1";
   EXPECT_EQ(std::vector<unsigned char>({ 1 }), m4.Send(M4Board::C_EOF, { 1 }));
   EXPECT_EQ(std::make_pair(3, 0), card.Open(M4Board::FA_READ | M4Board::FA_REALMODE, "HIDDEN.BIN"));
   EXPECT_EQ(128u, m4.Send(M4Board::C_FSTAT, Bytes("hidden.bin"))[1]);

   // Read only : no file written, erased or renamed in the image
   EXPECT_EQ(std::make_pair(0xFF, 10), card.Open(M4Board::FA_WRITE | M4Board::FA_CREATE_ALWAYS, "NEW.BIN"));
   EXPECT_EQ(10, m4.Send(M4Board::C_ERASEFILE, Bytes("PROG.BAS"))[0]);
   EXPECT_EQ(10, m4.Send(M4Board::C_RENAME, Bytes(std::string("A.BAS\0PROG.BAS", 14)))[0]);
   // ... but copied out of it, to a path that leaves it
   EXPECT_EQ(0, m4.Send(M4Board::C_COPYFILE, Bytes(std::string("PROG.BAS\0../COPY.BAS", 21)))[0]);
   EXPECT_EQ(prog, sd.Content("Games/COPY.BAS"));

   // Sectors (the BIOS calls of the M4 ROM) : read, and written back to the image file
   out = m4.Send(M4Board::C_READSECTOR, { 0, 0xC1, 0 });
   ASSERT_EQ(513u, out.size());
   EXPECT_EQ(0, out[0]);
   EXPECT_EQ('P', out[2]) << "the directory";
   EXPECT_NE(0, m4.Send(M4Board::C_READSECTOR, { 0, 0x41, 0 })[0]) << "no such sector";
   std::vector<unsigned char> sector = { 39, 0xC9, 0 };
   sector.insert(sector.end(), 512, 0x55);
   EXPECT_EQ(std::vector<unsigned char>({ 0 }), m4.Send(M4Board::C_WRITESECTOR, sector));
   EXPECT_EQ(0x55, m4.Send(M4Board::C_READSECTOR, { 39, 0xC9, 0 })[1]);
   EXPECT_EQ(0x55, static_cast<unsigned char>(sd.Content("Games/Game.dsk")[TestDsk::Offset(39, 0xC9)]));

   // ".." leaves the image, "/" too
   EXPECT_EQ(std::vector<unsigned char>({ 0 }), m4.Send(M4Board::C_CD, Bytes("..")));
   EXPECT_FALSE(m4.InDsk());
   EXPECT_EQ("/Games", Text(m4.Send(M4Board::C_GETPATH, {})));
   EXPECT_NE(0, m4.Send(M4Board::C_READSECTOR, { 0, 0xC1, 0 })[0]) << "out of an image";
   EXPECT_EQ(std::vector<unsigned char>({ 0 }), m4.Send(M4Board::C_CD, Bytes("game.dsk")));
   EXPECT_EQ(std::vector<unsigned char>({ 0 }), m4.Send(M4Board::C_CD, Bytes("/")));
   EXPECT_EQ("/", Text(m4.Send(M4Board::C_GETPATH, {})));
   sd.Write("NOTADSK.DSK", "hello");
   EXPECT_EQ(std::vector<unsigned char>({ 0xFF }), m4.Send(M4Board::C_CD, Bytes("notadsk.dsk")));

   // |DSKX,"games/game.dsk","OUT" : one file per command (the destination first), 255 at the end
   const std::vector<unsigned char> dskx = Bytes(std::string("OUT\0games/game.dsk", 18));
   std::vector<std::string> extracted;
   for (int i = 0; i < 10; i++)
   {
      out = m4.Send(M4Board::C_DSKEXT, dskx);
      ASSERT_FALSE(out.empty());
      if (out[0] != 0) break;
      extracted.push_back(Text(out, 1));
   }
   EXPECT_EQ(std::vector<std::string>({ "PROG.BAS\r\n", "HIDDEN.BIN\r\n", "RO.TXT\r\n" }), extracted);
   EXPECT_EQ(prog, sd.Content("OUT/PROG.BAS"));
   EXPECT_EQ(std::string(128, 'h'), sd.Content("OUT/HIDDEN.BIN"));
}

TEST(M4Board, SavedStateKeepsFilesDirectoryAndSlots)
{
   M4Folder sd("sugarbox_m4_state");
   TestDsk dsk;
   dsk.AddFile(0, "PROG    BAS", std::string(128, 'p') + std::string(128, 'q'), { 2 });
   sd.Write("game.dsk", dsk.Bytes());
   sd.Write("data.bin", "0123456789");
   fs::create_directories(sd.Path() / "M4");
   std::vector<unsigned char> state;
   {
      Card card(sd);
      M4Board& m4 = card.m4;
      std::string slots(32 * 0x4000, '\0');
      slots[2 * 0x4000] = 0x22;
      sd.Write("M4/romslots.bin", slots);
      sd.Write("M4/romconfig.bin", RomConfigFile({ 32, 6, 1, 0, 0, 31, 0, 0 }, { { 2, 1 } }));
      m4.Send(M4Board::C_ROMSUPDATE, {});
      m4.Send(M4Board::C_CONFIG, { 3, 0x77 });
      m4.IoWrite(0xDF00, 2);
      EXPECT_EQ(std::make_pair(3, 0), card.Open(M4Board::FA_READ | M4Board::FA_REALMODE, "data.bin"));
      m4.Send(M4Board::C_READ, { 3, 4, 0 });
      m4.Send(M4Board::C_CD, Bytes("game.dsk"));
      EXPECT_EQ(std::make_pair(1, 0), card.Open(M4Board::FA_READ, "PROG.BAS"));
      m4.Send(M4Board::C_READ, { 1, 128, 0 });
      ASSERT_TRUE(m4.HasState());
      m4.SaveState(state);
   }
   // The flash keeps what was read, even when the files change since
   sd.Write("M4/romslots.bin", std::string(32 * 0x4000, '\0'));

   Card card(sd);
   M4Board& m4 = card.m4;
   ASSERT_TRUE(m4.LoadState(state.data(), state.size()));
   EXPECT_TRUE(m4.InDsk());
   EXPECT_EQ("/game.dsk", Text(m4.Send(M4Board::C_GETPATH, {})));
   EXPECT_EQ(0x77, m4.Rom()[0x3403]);
   IExpansionDevice::MemoryWindow window;
   ASSERT_TRUE(m4.GetMemoryWindow(3, window));
   EXPECT_EQ(0x22, window.read[0]) << "the slot 2, latched";
   // The files go on where they were
   std::vector<unsigned char> out = m4.Send(M4Board::C_READ, { 1, 1, 0 });
   ASSERT_EQ(2u, out.size());
   EXPECT_EQ('q', out[1]);
   out = m4.Send(M4Board::C_READ, { 3, 2, 0 });
   ASSERT_EQ(3u, out.size());
   EXPECT_EQ('4', out[1]);
   EXPECT_FALSE(m4.LoadState(state.data(), 10)) << "a cut state is refused";
}

std::vector<unsigned char> NmiRomFile()
{
   std::ifstream stream(TestWorkspace::Fixture("ROM/M4NMI.BIN"), std::ios::binary);
   return std::vector<unsigned char>((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
}

TEST(M4Board, HackMenuSnoopsTheRegistersAndMapsItsRomOnTheNmi)
{
   M4Folder sd("sugarbox_m4_hack");
   Card c(sd);
   const std::vector<unsigned char> nmi = NmiRomFile();
   ASSERT_GT(nmi.size(), 0x200u);
   EXPECT_TRUE(c.m4.SetFileSetting("NmiRom", "M4NMI.BIN", nmi.data(), nmi.size()));
   ExpansionPort port;
   ASSERT_TRUE(port.Plug(&c.m4));
   ASSERT_TRUE(c.m4.HasNmiRom());
   auto sna = [&](unsigned int offset) { return c.m4.NmiRom()[M4Board::kSnaHeader + offset]; };

   // Gate Array : border, pen 2 and its ink, RMR ; RAM configuration
   c.m4.IoWrite(0x7F00, 0x10);
   c.m4.IoWrite(0x7F00, 0x54);
   c.m4.IoWrite(0x7F00, 0x02);
   c.m4.IoWrite(0x7F00, 0x4B);
   c.m4.IoWrite(0x7F00, 0x8D);
   c.m4.IoWrite(0x7F00, 0xC4);
   EXPECT_EQ(0x14, sna(M4Board::kSnaPalette + 16));
   EXPECT_EQ(0x0B, sna(M4Board::kSnaPalette + 2));
   EXPECT_EQ(2, sna(M4Board::kSnaGaPen));
   EXPECT_EQ(0x8D, sna(M4Board::kSnaRmr));
   EXPECT_EQ(4, sna(M4Board::kSnaRamConfig));
   // CRTC, ROM select
   c.m4.IoWrite(0xBC00, 1);
   c.m4.IoWrite(0xBD00, 40);
   c.m4.IoWrite(0xBC00, 12);
   c.m4.IoWrite(0xBD00, 0x30);
   c.m4.IoWrite(0xDF00, 7);
   EXPECT_EQ(40, sna(M4Board::kSnaCrtc + 1));
   EXPECT_EQ(0x30, sna(M4Board::kSnaCrtc + 12));
   EXPECT_EQ(12, sna(M4Board::kSnaCrtcSelect));
   EXPECT_EQ(7, sna(M4Board::kSnaRomSelect));
   // PSG through the PPI : port C written, then bit set / reset of the control port
   c.m4.IoWrite(0xF400, 7);
   c.m4.IoWrite(0xF600, 0xC0);
   c.m4.IoWrite(0xF600, 0x00);
   c.m4.IoWrite(0xF400, 0x3F);
   c.m4.IoWrite(0xF600, 0x80);
   c.m4.IoWrite(0xF600, 0x00);
   EXPECT_EQ(0x3F, sna(M4Board::kSnaPsg + 7));
   c.m4.IoWrite(0xF400, 8);
   c.m4.IoWrite(0xF700, 0x0D);   // bit 6 set
   c.m4.IoWrite(0xF700, 0x0F);   // bit 7 set : address
   c.m4.IoWrite(0xF700, 0x0E);   // bit 7 reset
   c.m4.IoWrite(0xF700, 0x0C);   // bit 6 reset : inactive
   EXPECT_EQ(8, sna(M4Board::kSnaPsgSelect));
   c.m4.IoWrite(0xF400, 0x0A);
   c.m4.IoWrite(0xF700, 0x0F);   // bit 7 set : data
   c.m4.IoWrite(0xF700, 0x0E);
   EXPECT_EQ(0x0A, sna(M4Board::kSnaPsg + 8));
   EXPECT_EQ(0x00, sna(M4Board::kSnaPpi + 2));
   // The AY latch follows the port A while BDIR / BC1 select it : a port A written during the strobe is taken
   c.m4.IoWrite(0xF600, 0x80);
   c.m4.IoWrite(0xF400, 0x0B);
   c.m4.IoWrite(0xF600, 0x00);
   EXPECT_EQ(0x0B, sna(M4Board::kSnaPsg + 8));

   // HACK : /NMI pulled, the ROM mapped on the NMI response only
   IExpansionDevice::MemoryWindow window;
   EXPECT_TRUE(c.m4.PressButton("Hack"));
   EXPECT_FALSE(c.m4.NmiMapped());
   EXPECT_FALSE(c.m4.GetMemoryWindow(0, window));
   c.m4.NmiAcknowledge();
   ASSERT_TRUE(c.m4.NmiMapped());
   EXPECT_FALSE(c.m4.PressButton("Hack")) << "ignored while the menu runs";
   EXPECT_TRUE(fs::is_directory(sd.Path() / "M4")) << "the folder of the firmware, for /m4/tmp1.bin";
   EXPECT_EQ(c.m4.RomSlot(), c.m4.NmiRom()[0]);
   ASSERT_TRUE(c.m4.GetMemoryWindow(0, window));
   EXPECT_TRUE(window.rom_dis);
   EXPECT_TRUE(window.ram_dis);
   EXPECT_FALSE(window.ram_dis_on_writes) << "the pushes of the NMI response go to the RAM";
   EXPECT_EQ(0xC3, window.read[0x66]) << "JP main";

   // Frozen while the menu runs : its own OUTs are not kept
   c.m4.IoWrite(0xBC00, 1);
   c.m4.IoWrite(0xBD00, 80);
   c.m4.IoWrite(0x7F00, 0x82);
   EXPECT_EQ(40, sna(M4Board::kSnaCrtc + 1));
   EXPECT_EQ(0x8D, sna(M4Board::kSnaRmr));
   EXPECT_TRUE(c.m4.NmiMapped()) << "a RMR write before C_NMIOFF keeps the ROM";

   // C_ROMWRITE : the NMI ROM (bank 255) and the M4 ROM at #FFF0 (A0-A13)
   c.m4.Send(M4Board::C_ROMWRITE, { 0x11, 0x01, 0x02, 0x00, 0xFF, 0x12, 0x34 });
   EXPECT_EQ(0x12, c.m4.NmiRom()[0x111]);
   EXPECT_EQ(0x34, c.m4.NmiRom()[0x112]);
   c.m4.Send(M4Board::C_ROMWRITE, { 0xF0, 0xFF, 0x01, 0x00, 0x00, 0xED });
   EXPECT_EQ(0xED, c.m4.Rom()[0x3FF0]);

   // C_RAMDISOFF : the ROM stays over the lower ROM only ; C_NMIOFF : unmapped by the next RMR write
   c.m4.Send(M4Board::C_RAMDISOFF, {});
   window = IExpansionDevice::MemoryWindow();
   ASSERT_TRUE(c.m4.GetMemoryWindow(0, window));
   EXPECT_TRUE(window.rom_dis);
   EXPECT_FALSE(window.ram_dis);
   c.m4.Send(M4Board::C_NMIOFF, {});
   EXPECT_TRUE(c.m4.NmiMapped());
   c.m4.IoWrite(0xBC00, 2);   // not a RMR write
   EXPECT_TRUE(c.m4.NmiMapped());
   c.m4.IoWrite(0x7F00, 0x89);
   EXPECT_FALSE(c.m4.NmiMapped());
   window = IExpansionDevice::MemoryWindow();
   EXPECT_FALSE(c.m4.GetMemoryWindow(0, window));
   // Snooping again
   c.m4.IoWrite(0x7F00, 0x8E);
   EXPECT_EQ(0x8E, sna(M4Board::kSnaRmr));

   // /RESET unmaps the ROM
   EXPECT_TRUE(c.m4.PressButton("Hack"));
   c.m4.NmiAcknowledge();
   EXPECT_TRUE(c.m4.NmiMapped());
   c.m4.Reset();
   EXPECT_FALSE(c.m4.NmiMapped());

   // Without NMI ROM : the button does nothing
   EXPECT_TRUE(c.m4.SetFileSetting("NmiRom", "", nullptr, 0));
   EXPECT_FALSE(c.m4.PressButton("Hack"));
   port.Unplug(&c.m4);
}

TEST(M4Board, Write2AndCopyFile2OfTheHackMenu)
{
   M4Folder sd("sugarbox_m4_write2");
   sd.Write("M4/src.bin", "0123456789");
   Card c(sd);
   // C_WRITE2 : fd, size (2 bytes), data
   const std::pair<int, int> fd = c.Open(M4Board::FA_CREATE_ALWAYS | M4Board::FA_WRITE | M4Board::FA_REALMODE, "/M4/w2.bin");
   ASSERT_EQ(0, fd.second);
   EXPECT_EQ(std::vector<unsigned char>({ 0 }),
             c.m4.Send(M4Board::C_WRITE2, { static_cast<unsigned char>(fd.first), 3, 0, 'a', 'b', 'c' }));
   c.m4.Send(M4Board::C_CLOSE, { static_cast<unsigned char>(fd.first) });
   EXPECT_EQ("abc", sd.Content("M4/w2.bin"));
   // C_COPYFILE2 : destination first
   std::vector<unsigned char> names = Bytes("copy.bin");
   const std::vector<unsigned char> source = Bytes("/m4/src.bin");
   names.insert(names.end(), source.begin(), source.end());
   const std::vector<unsigned char> out = c.m4.Send(M4Board::C_COPYFILE2, names);
   ASSERT_FALSE(out.empty());
   EXPECT_EQ(0, out[0]);
   EXPECT_EQ("0123456789", sd.Content("copy.bin"));
}

namespace
{
class M4CslHost : public ICslHost
{
public:
   void RequestScreenshot(const fs::path&) override {}
};

std::vector<unsigned char> M4Rom()
{
   std::ifstream stream(TestWorkspace::Fixture("ROM/M4ROM.BIN"), std::ios::binary);
   return std::vector<unsigned char>((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
}

struct M4Machine
{
   explicit M4Machine(const M4Folder& sd)
   {
      display.Init(false);
      display.Show(false);
      machine->SetDirectories(&directories);
      machine->SetLog(&log);
      machine->SetConfigurationManager(&conf);
      machine->Init(&display, &sound);
      machine->GetMem()->Initialisation();
      machine->LoadConfiguration("6128", TestWorkspace::Fixture("TestConf.ini").c_str());
      machine->Reinit();
      machine->SetFixedSpeed(true);
      machine->SetSpeedLimit(EmulatorEngine::E_FULL);
      Motherboard* board = machine->GetMotherboard();
      EXPECT_TRUE(board->SetExpansionChain({ "m4" }));
      const std::vector<unsigned char> rom = M4Rom();
      EXPECT_EQ(M4Board::kRomSize, rom.size());
      EXPECT_TRUE(board->GetM4Board()->SetFileSetting("Rom", "M4ROM.BIN", rom.data(), rom.size()));
      const std::vector<unsigned char> nmi = NmiRomFile();
      EXPECT_TRUE(board->GetM4Board()->SetFileSetting("NmiRom", "M4NMI.BIN", nmi.data(), nmi.size()));
      EXPECT_TRUE(machine->SetDeviceSetting("m4", "SdCard", sd.Path().u8string()));
      machine->OnOff();
   }
   bool Type(const std::string& script)
   {
      M4CslHost host;
      CslScript csl(machine.get(), &host);
      const bool ok = csl.RunText("csl_version 1.5\nkey_delay 80000 160000 400000\n" + script, "m4.csl");
      EXPECT_TRUE(ok) << csl.Error().ToString();
      return ok;
   }
   std::unique_ptr<EmulatorEngine> machine = std::make_unique<EmulatorEngine>();
   CDisplay display;
   DirectoriesImp directories;
   Log log;
   SoundFactory sound;
   ConfigurationManager conf;
};
}  // namespace

TEST(M4Board, M4RomRunsSavesAndChangesDirectory)
{
   M4Folder sd("sugarbox_m4_rom_sd");
   sd.Write("HELLO.BAS", "10 POKE &4000,42\r\n");
   sd.Write("games/prog.bas", "10 POKE &4001,7\r\n");
   M4Machine m(sd);
   ASSERT_TRUE(m.Type("wait 3000000\n"
                      "key_output 'RUN\"HELLO\"\\(RET)'\nwait 3000000\n"
                      "key_output '|CD,\"GAMES\"\\(RET)'\nwait 2000000\n"
                      "key_output 'RUN\"PROG\"\\(RET)'\nwait 3000000\n"
                      "key_output 'SAVE\"OUT\"\\(RET)'\nwait 3000000\n"));
   EXPECT_EQ(42, m.machine->GetMem()->Get(0x4000)) << "RUN from the card (the M4 ROM in place of the cassette)";
   EXPECT_EQ(7, m.machine->GetMem()->Get(0x4001)) << "RUN in a directory of the card (|CD)";
   // SAVE : a BASIC file with its AMSDOS header (type 0 : BASIC), in the current directory
   const std::string saved = sd.Content("games/OUT");
   ASSERT_GT(saved.size(), 128u);
   EXPECT_EQ(std::string("OUT        "), saved.substr(1, 11));
   EXPECT_EQ(0, saved[18]);
}

TEST(M4Board, M4RomRunsAndSavesOnACardImage)
{
   M4Folder sd("sugarbox_m4_rom_image");
   const std::string image = (sd.Path() / "card.img").u8string();
   ASSERT_TRUE(FatImageStorage::Create(image, 32ull << 20));
   {
      FatImageStorage fat(image);
      const std::string program = "10 POKE &4000,42\r\n";
      IHostStorage::Handle h = fat.Open("HELLO.BAS", IHostStorage::OpenMode::Create);
      ASSERT_NE(IHostStorage::kNoHandle, h);
      fat.Write(h, reinterpret_cast<const unsigned char*>(program.data()), static_cast<int>(program.size()));
      fat.Close(h);
   }
   M4Machine m(sd);
   ASSERT_TRUE(m.machine->SetDeviceSetting("m4", "SdImage", image));
   m.machine->OnOff();   // the M4 ROM of the card read at power on
   ASSERT_TRUE(m.Type("wait 3000000\n"
                      "key_output 'RUN\"HELLO\"\\(RET)'\nwait 3000000\n"
                      "key_output 'SAVE\"OUT\"\\(RET)'\nwait 3000000\n"));
   EXPECT_EQ(42, m.machine->GetMem()->Get(0x4000)) << "RUN from the image";
   ASSERT_TRUE(m.machine->SetDeviceSetting("m4", "SdImage", ""));
   FatImageStorage fat(image);
   IHostStorage::Entry entry;
   ASSERT_TRUE(fat.Stat("OUT", entry)) << "SAVE into the FAT of the image";
   EXPECT_GT(entry.size, 128u);
}

TEST(M4Board, M4RomRunsFromADskImageAndResetsTheCpcOnM4RomOff)
{
   M4Folder sd("sugarbox_m4_rom_dsk");
   TestDsk dsk;
   // An ASCII BASIC file, ended by #1A, as AMSDOS saves it
   std::string prog = "10 POKE &4002,9\r\n";
   prog.resize(128, '\x1A');
   dsk.AddFile(0, "PROG    BAS", prog, { 2 });
   sd.Write("GAME.DSK", dsk.Bytes());
   M4Machine m(sd);
   ASSERT_TRUE(m.Type("wait 3000000\n"
                      "key_output '|CD,\"GAME.DSK\"\\(RET)'\nwait 2000000\n"
                      "key_output 'RUN\"PROG\"\\(RET)'\nwait 3000000\n"));
   EXPECT_EQ(9, m.machine->GetMem()->Get(0x4002)) << "RUN from the DSK image entered with |CD";

   // |M4ROMOFF : the M4 ROM off and the CPC reset by the card ; the firmware writes its jumpblock again
   M4Board* m4 = m.machine->GetMotherboard()->GetM4Board();
   ASSERT_TRUE(m.Type("key_output 'POKE &BB00,0\\(RET)'\nwait 1000000\n"));
   EXPECT_EQ(0, m.machine->GetMem()->Get(0xBB00));
   ASSERT_TRUE(m.Type("key_output '|M4ROMOFF\\(RET)'\nwait 3000000\n"));
   EXPECT_FALSE(m4->RomEnabled());
   EXPECT_EQ(0xCF, m.machine->GetMem()->Get(0xBB00)) << "KM INITIALISE (RST 1) : the firmware started again";
}

TEST(M4Board, HackMenuFreezesSavesASnapshotAndResumes)
{
   M4Folder sd("sugarbox_m4_hack_machine");
   M4Machine m(sd);
   M4Board* m4 = m.machine->GetMotherboard()->GetM4Board();
   Memory* memory = m.machine->GetMem();
   // A program that runs as a game does : DI, both ROMs off (RMR #8D), a counter at &4000. The menu returns through a
   // jumper at #FFF0 that selects the ROM of the program : with the upper ROM enabled (a BASIC program), the rest of
   // the jumper would be read from that ROM.
   // F3 DI ; 01 8D 7F LD BC,#7F8D ; ED 49 OUT (C),C ; 21 00 40 LD HL,#4000 ; 34 INC (HL) ; 18 FD JR -3
   ASSERT_TRUE(m.Type("wait 3000000\n"
                      "key_output '10 MODE 1:BORDER 3:INK 1,6:FOR I=0 TO 11:READ A:POKE &8000+I,A:NEXT:CALL &8000\\(RET)'\n"
                      "key_output '20 DATA &F3,1,&8D,&7F,&ED,&49,&21,0,&40,&34,&18,&FD\\(RET)'\n"
                      "key_output 'RUN\\(RET)'\nwait 2000000\n"));
   const unsigned char running = memory->Get(0x4000);
   ASSERT_TRUE(m.Type("wait 1000\n"));
   ASSERT_NE(running, memory->Get(0x4000)) << "the program runs";

   // HACK : the menu runs, the program is frozen, its RAM kept in /m4/tmp1.bin
   ASSERT_TRUE(m.machine->PressDeviceButton("m4", "Hack"));
   ASSERT_TRUE(m.Type("wait 3000000\n"));
   ASSERT_TRUE(m4->NmiMapped());
   const unsigned char frozen = memory->Get(0x4000);
   ASSERT_TRUE(m.Type("wait 1000000\n"));
   EXPECT_EQ(frozen, memory->Get(0x4000)) << "frozen while the menu runs";
   const std::string temp = sd.Content("M4/tmp1.bin");
   ASSERT_GE(temp.size(), 0x100u + 0x10000u);
   EXPECT_EQ("MV - SNA", temp.substr(0, 8));
   EXPECT_EQ(frozen, static_cast<unsigned char>(temp[0x100 + 0x4000])) << "the RAM of the program";
   EXPECT_EQ(40, temp[0x43 + 1]) << "CRTC R1 of MODE 1";
   EXPECT_EQ(0x8D, static_cast<unsigned char>(temp[0x40])) << "RMR of the program";

   // (S)ave snapshot : a name, RETURN ; the menu takes a key held through its check (every 15 frames)
   ASSERT_TRUE(m.Type("key_delay 400000 400000\nkey_output 'S'\nwait 1000000\n"
                      "key_delay 80000 160000 400000\nkey_output 'HACK.SNA\\(RET)'\nwait 8000000\n"));
   std::string snapshot;
   for (const auto& entry : fs::directory_iterator(sd.Path()))
      if (entry.path().extension() == ".SNA" || entry.path().extension() == ".sna") snapshot = entry.path().filename().u8string();
   ASSERT_FALSE(snapshot.empty()) << "the snapshot written on the card";
   const std::string sna = sd.Content(snapshot);
   ASSERT_GE(sna.size(), 0x100u + 0x10000u);
   EXPECT_EQ("MV - SNA", sna.substr(0, 8));
   EXPECT_EQ(40, sna[0x43 + 1]);
   EXPECT_EQ(frozen, static_cast<unsigned char>(sna[0x100 + 0x4000]));
   const unsigned short pc = static_cast<unsigned char>(sna[0x23]) | (static_cast<unsigned char>(sna[0x24]) << 8);
   EXPECT_TRUE(pc >= 0x8009 && pc <= 0x800A) << "the PC in the loop of the program : " << pc;
   EXPECT_EQ(0, sna[0x1B]) << "IFF : DI";
   EXPECT_EQ(1, sna[0x25]) << "IM 1, found by the menu (EI, HALT : #0038 of the NMI ROM returns 1)";

   // RETURN after "Success!", then (R)esume : the program runs again, the NMI ROM gone, its registers back
   ASSERT_TRUE(m.Type("key_output '\\(RET)'\nwait 1000000\nkey_delay 400000 400000\nkey_output 'R'\nwait 3000000\n"));
   EXPECT_FALSE(m4->NmiMapped());
   const unsigned char resumed = memory->Get(0x4000);

   ASSERT_TRUE(m.Type("wait 200000\n"));
   EXPECT_NE(resumed, memory->Get(0x4000)) << "the program runs again";
   EXPECT_EQ(40, m.machine->GetCRTC()->registers_list_[1]);

   // The snapshot of the menu loads and runs
   const std::string path = (sd.Path() / snapshot).u8string();
   ASSERT_TRUE(m.machine->LoadSnapshotNow(path.c_str()));
   const unsigned char loaded = memory->Get(0x4000);
   ASSERT_TRUE(m.Type("wait 1000\n"));
   EXPECT_NE(loaded, memory->Get(0x4000)) << "the program runs from the snapshot";
}

namespace
{
// A server of the host on 127.0.0.1 : one connection after the other, each given to 'handle' (blocking socket loop of
// the test thread)
class LocalServer
{
public:
   explicit LocalServer(std::function<void(HostNetwork&, HostNetwork::Socket)> handle) : handle_(std::move(handle))
   {
      listen_ = net_.OpenTcp();
      EXPECT_TRUE(net_.Bind(listen_, 0x7F000001, 0));
      EXPECT_TRUE(net_.Listen(listen_));
      port_ = net_.LocalPort(listen_);
      thread_ = std::thread([this]() {
         while (!stop_)
         {
            uint32_t ip = 0;
            uint16_t port = 0;
            const HostNetwork::Socket client = net_.Accept(listen_, ip, port);
            if (client == HostNetwork::kNoSocket)
            {
               std::this_thread::sleep_for(std::chrono::milliseconds(1));
               continue;
            }
            handle_(net_, client);
            net_.Close(client);
         }
      });
   }
   ~LocalServer()
   {
      stop_ = true;
      thread_.join();
      net_.Close(listen_);
   }
   uint16_t Port() const { return port_; }
   std::atomic<bool> stop_ { false };

private:
   HostNetwork net_;
   HostNetwork::Socket listen_ = HostNetwork::kNoSocket;
   uint16_t port_ = 0;
   std::function<void(HostNetwork&, HostNetwork::Socket)> handle_;
   std::thread thread_;
};

// Bytes from a non-blocking socket until 'done' says so (or 3 s)
std::string ReceiveUntil(HostNetwork& net, HostNetwork::Socket socket, const std::function<bool(const std::string&)>& done,
                         bool* closed = nullptr)
{
   std::string text;
   const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
   unsigned char buffer[1024];
   while (std::chrono::steady_clock::now() < end && !done(text))
   {
      const int n = net.Receive(socket, buffer, sizeof buffer);
      if (n > 0) text.append(reinterpret_cast<char*>(buffer), static_cast<size_t>(n));
      else if (n < 0)
      {
         if (closed != nullptr) *closed = true;
         break;
      }
      else std::this_thread::sleep_for(std::chrono::milliseconds(1));
   }
   return text;
}

void SendAll(HostNetwork& net, HostNetwork::Socket socket, const std::string& text)
{
   size_t sent = 0;
   const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
   while (sent < text.size() && std::chrono::steady_clock::now() < end)
   {
      const int n = net.Send(socket, reinterpret_cast<const unsigned char*>(text.data()) + sent, static_cast<int>(text.size() - sent));
      if (n < 0) return;
      sent += static_cast<size_t>(n);
      if (n == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
   }
}

// The clock of the card until 'done' (3 s at most)
bool TickUntil(M4Board& m4, const std::function<bool()>& done)
{
   const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
   while (std::chrono::steady_clock::now() < end)
   {
      m4.Tick();
      if (done()) return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
   }
   return false;
}

// HTTP/1.0 server : the files of 'files', 404 for the others ; the request checked against the one of the ESP of the
// M4 (ESPFIRM.BIN v2.0.8)
std::function<void(HostNetwork&, HostNetwork::Socket)> HttpFiles(std::map<std::string, std::string> files)
{
   return [files](HostNetwork& net, HostNetwork::Socket client) {
      const std::string request = ReceiveUntil(net, client, [](const std::string& t) { return t.find("\r\n\r\n") != std::string::npos; });
      const size_t space = request.find(' ');
      const std::string path = request.substr(space + 1, request.find(' ', space + 1) - space - 1);
      EXPECT_EQ("GET " + path + " HTTP/1.0\r\nHost: 127.0.0.1\r\nUser-Agent: m4\r\n\r\n", request);
      const auto found = files.find(path);
      if (found == files.end())
      {
         SendAll(net, client, "HTTP/1.0 404 Not Found\r\n\r\n");
         return;
      }
      SendAll(net, client, "HTTP/1.0 200 OK\r\nContent-Length: " + std::to_string(found->second.size()) + "\r\n\r\n" + found->second);
   };
}

std::vector<unsigned char> Ip(uint32_t ip)
{
   return { static_cast<unsigned char>(ip), static_cast<unsigned char>(ip >> 8), static_cast<unsigned char>(ip >> 16),
            static_cast<unsigned char>(ip >> 24) };
}
}  // namespace

TEST(M4Board, NetworkOffByTheSetting)
{
   M4Folder sd("sugarbox_m4_net_off");
   Card c(sd);
   std::vector<unsigned char> stat = c.m4.Send(M4Board::C_NETSTAT, {});
   ASSERT_FALSE(stat.empty());
   EXPECT_EQ(0, stat.back()) << "idle";
   EXPECT_EQ("Idle.\r\n", Text(stat));
   EXPECT_EQ(std::vector<unsigned char>({ 0xFF }), c.m4.Send(M4Board::C_NETSOCKET, { 0, 1, 6 }));
   EXPECT_EQ(std::vector<unsigned char>({ 31 }), c.m4.Send(M4Board::C_NETRSSI, {}));
   const std::vector<unsigned char> get = c.m4.Send(M4Board::C_HTTPGET, Bytes("127.0.0.1:1/x"));
   EXPECT_EQ("Error occurred.\r\n", Text(get));

   ASSERT_TRUE(c.m4.SetSetting("Network", "1"));
   stat = c.m4.Send(M4Board::C_NETSTAT, {});
   EXPECT_EQ(5, stat.back()) << "connected";
   EXPECT_EQ(0u, Text(stat).find("Got IP ")) << "the text of the firmware";
   // WiFi power off : idle again
   c.m4.Send(M4Board::C_WIFIPOW, { 0 });
   EXPECT_EQ(0, c.m4.Send(M4Board::C_NETSTAT, {}).back());
   c.m4.Send(M4Board::C_WIFIPOW, { 1 });
   EXPECT_EQ(5, c.m4.Send(M4Board::C_NETSTAT, {}).back());
}

TEST(M4Board, NetworkTcpClient)
{
   // Echo server : what it receives, back in upper case, then it closes
   LocalServer server([](HostNetwork& net, HostNetwork::Socket client) {
      std::string text = ReceiveUntil(net, client, [](const std::string& t) { return t.size() >= 5; });
      for (char& ch : text) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
      SendAll(net, client, text);
   });
   M4Folder sd("sugarbox_m4_net_client");
   Card c(sd);
   ASSERT_TRUE(c.m4.SetSetting("Network", "1"));
   const std::vector<unsigned char> socket = c.m4.Send(M4Board::C_NETSOCKET, { 0, 1, 6 });
   ASSERT_EQ(1u, socket.size());
   ASSERT_EQ(1, socket[0]);
   const unsigned char* info = c.m4.SockInfo(1);
   ASSERT_NE(nullptr, info);

   std::vector<unsigned char> connect = { 1 };
   const std::vector<unsigned char> ip = Ip(0x7F000001);
   connect.insert(connect.end(), ip.begin(), ip.end());
   connect.push_back(static_cast<unsigned char>(server.Port()));
   connect.push_back(static_cast<unsigned char>(server.Port() >> 8));
   EXPECT_EQ(std::vector<unsigned char>({ 0 }), c.m4.Send(M4Board::C_NETCONNECT, connect));
   ASSERT_TRUE(TickUntil(c.m4, [&] { return info[0] != M4Board::kSockConnecting; }));
   EXPECT_EQ(M4Board::kSockIdle, info[0]) << "connected";

   EXPECT_EQ(std::vector<unsigned char>({ 0 }), c.m4.Send(M4Board::C_NETSEND, { 1, 5, 0, 'h', 'e', 'l', 'l', 'o' }));
   // The server answers then closes : status 3 at once, the 5 bytes still waiting in the card (firmware 0x0800C332)
   ASSERT_TRUE(TickUntil(c.m4, [&] { return info[0] == M4Board::kSockRemoteClosed; })) << "the server closed";
   EXPECT_EQ(5, info[2] | (info[3] << 8)) << "received waiting in the card";
   EXPECT_EQ(5, info[1]) << "last command : receive";
   const std::vector<unsigned char> received = c.m4.Send(M4Board::C_NETRECV, { 1, 0, 8 });
   ASSERT_EQ(8u, received.size());
   EXPECT_EQ(0, received[0]);
   EXPECT_EQ(5, received[1] | (received[2] << 8));
   EXPECT_EQ("HELLO", std::string(received.begin() + 3, received.end()));
   EXPECT_EQ(0, info[2] | (info[3] << 8));
   c.m4.Send(M4Board::C_NETCLOSE, { 1 });
   EXPECT_EQ(0, info[0]);
}

TEST(M4Board, NetworkTcpServerAndLookup)
{
   M4Folder sd("sugarbox_m4_net_server");
   Card c(sd);
   ASSERT_TRUE(c.m4.SetSetting("Network", "1"));
   // A free port of the host
   HostNetwork net;
   HostNetwork::Socket probe = net.OpenTcp();
   ASSERT_TRUE(net.Bind(probe, 0x7F000001, 0));
   const uint16_t port = net.LocalPort(probe);
   net.Close(probe);

   ASSERT_EQ(std::vector<unsigned char>({ 1 }), c.m4.Send(M4Board::C_NETSOCKET, { 0, 1, 6 }));
   EXPECT_EQ(std::vector<unsigned char>({ 0 }),
             c.m4.Send(M4Board::C_NETBIND, { 1, 0, 0, 0, 0, static_cast<unsigned char>(port), static_cast<unsigned char>(port >> 8) }));
   EXPECT_EQ(std::vector<unsigned char>({ 0 }), c.m4.Send(M4Board::C_NETLISTEN, { 1 }));
   EXPECT_EQ(std::vector<unsigned char>({ 0 }), c.m4.Send(M4Board::C_NETACCEPT, { 1 }));
   const unsigned char* info = c.m4.SockInfo(1);
   EXPECT_EQ(M4Board::kSockAccepting, info[0]);

   // A client of the host
   HostNetwork::Socket client = net.OpenTcp();
   ASSERT_TRUE(net.Connect(client, 0x7F000001, port));
   ASSERT_TRUE(TickUntil(c.m4, [&] { return info[0] != M4Board::kSockAccepting; }));
   EXPECT_EQ(M4Board::kSockIdle, info[0]);
   EXPECT_EQ(127, info[7]) << "the address of the client, its first number at +7 (tcpserv.s)";
   EXPECT_EQ(1, info[4]);
   SendAll(net, client, "ping");
   ASSERT_TRUE(TickUntil(c.m4, [&] { return info[2] == 4; }));
   const std::vector<unsigned char> received = c.m4.Send(M4Board::C_NETRECV, { 1, 0x00, 0x08 });
   EXPECT_EQ("ping", std::string(received.begin() + 3, received.end()));
   c.m4.Send(M4Board::C_NETSEND, { 1, 4, 0, 'p', 'o', 'n', 'g' });
   EXPECT_EQ(M4Board::kSockSending, info[0]) << "sent from the clock of the card";
   ASSERT_TRUE(TickUntil(c.m4, [&] { return info[0] == M4Board::kSockIdle; }));
   EXPECT_EQ("pong", ReceiveUntil(net, client, [](const std::string& t) { return t.size() >= 4; }));
   net.Close(client);
   c.m4.Send(M4Board::C_NETCLOSE, { 1 });

   // Host name lookup : socket 0
   EXPECT_EQ(std::vector<unsigned char>({ 1 }), c.m4.Send(M4Board::C_NETHOSTIP, Bytes("localhost")));
   const unsigned char* lookup = c.m4.SockInfo(0);
   EXPECT_EQ(M4Board::kSockLookup, lookup[0]);
   ASSERT_TRUE(TickUntil(c.m4, [&] { return lookup[0] != M4Board::kSockLookup; }));
   EXPECT_EQ(0, lookup[0]);
   EXPECT_EQ(Ip(0x7F000001), std::vector<unsigned char>(lookup + 4, lookup + 8));
}

TEST(M4Board, NetworkHttpGetAndHttpMem)
{
   LocalServer server(HttpFiles({ { "/hello.txt", "hello world" }, { "/dir/prog.bas", "10 PRINT 1\r\n" } }));
   M4Folder sd("sugarbox_m4_net_http");
   Card c(sd);
   ASSERT_TRUE(c.m4.SetSetting("Network", "1"));
   const std::string host = "127.0.0.1:" + std::to_string(server.Port());

   std::string message = Text(c.m4.Send(M4Board::C_HTTPGET, Bytes(host + "/hello.txt")));
   EXPECT_EQ("Downloaded in 1 s\r\n", message) << "1 s at least";
   EXPECT_EQ("hello world", sd.Content("hello.txt"));
   // http://, '>' name, '@' silent
   message = Text(c.m4.Send(M4Board::C_HTTPGET, Bytes("@http://" + host + "/dir/prog.bas>other.bas")));
   EXPECT_EQ(std::vector<unsigned char>({ 0, 0 }), c.m4.Send(M4Board::C_HTTPGET, Bytes("@" + host + "/hello.txt")))
      << "silent : 0, then the error code";
   EXPECT_EQ("10 PRINT 1\r\n", sd.Content("other.bas"));
   message = Text(c.m4.Send(M4Board::C_HTTPGET, Bytes(host + "/missing.txt")));
   EXPECT_EQ("Error occurred.\r\n", message);
   EXPECT_FALSE(fs::exists(sd.Path() / "missing.txt"));

   // |HTTPMEM : 5 bytes from offset 2, then read from the buffer
   std::vector<unsigned char> mem = { 5, 0 };
   const std::vector<unsigned char> url = Bytes(host + "/hello.txt, offset=0x2");
   mem.insert(mem.end(), url.begin(), url.end());
   const std::vector<unsigned char> size = c.m4.Send(M4Board::C_HTTPGETMEM, mem);
   ASSERT_EQ(2u, size.size());
   EXPECT_EQ(5, size[0] | (size[1] << 8));
   const std::vector<unsigned char> copy = c.m4.Send(M4Board::C_COPYBUF, { 0, 0, 5, 0 });
   EXPECT_EQ("llo w", std::string(copy.begin(), copy.end()));
}

TEST(M4Board, NetworkConfigurationOfNetset)
{
   M4Folder sd("sugarbox_m4_net_config");
   Card c(sd);
   c.m4.Send(M4Board::C_SETNETWORK, Bytes("name=CPC6128, ssid=NETGEAR, pw=12345678, dhcp=0, ip=10.0.0.37, tz=1"));
   const std::string file = sd.Content("M4/config.txt");
   EXPECT_EQ("ssid=NETGEAR\r\npw=12345678\r\nname=CPC6128\r\ndhcp=0\r\nip=10.0.0.37\r\nnm=0.0.0.0\r\ngw=0.0.0.0\r\n"
             "dns1=0.0.0.0\r\ndns2=0.0.0.0\r\ntz=1\r\nntp=ntp.inet.tele.dk\r\n", file) << "the lines of the firmware";
   std::vector<unsigned char> config = c.m4.Send(M4Board::C_GETNETWORK, {});
   ASSERT_EQ(196u, config.size());
   EXPECT_EQ("CPC6128", Text(config, 0));
   EXPECT_EQ("NETGEAR", Text(config, 16));
   EXPECT_EQ("12345678", Text(config, 48));
   EXPECT_EQ(std::vector<unsigned char>({ 10, 0, 0, 37 }), std::vector<unsigned char>(config.begin() + 112, config.begin() + 116))
      << "first number first : disp_ip of |NETSTAT";
   EXPECT_EQ(1, config[136]);
   // Read again at power on
   Card again(sd);
   config = again.m4.Send(M4Board::C_GETNETWORK, {});
   EXPECT_EQ("NETGEAR", Text(config, 16));
}

TEST(M4Board, HttpGetFromBasicAndRun)
{
   LocalServer server(HttpFiles({ { "/prog.bas", "10 POKE &4003,77\r\n" } }));
   M4Folder sd("sugarbox_m4_net_basic");
   M4Machine m(sd);
   ASSERT_TRUE(m.machine->SetDeviceSetting("m4", "Network", "1"));
   const std::string url = "127.0.0.1:" + std::to_string(server.Port()) + "/prog.bas";
   ASSERT_TRUE(m.Type("wait 3000000\nkey_output '|HTTPGET,\"" + url + "\"\\(RET)'\nwait 3000000\n"
                      "key_output 'RUN\"PROG\"\\(RET)'\nwait 3000000\n"));
   EXPECT_EQ("10 POKE &4003,77\r\n", sd.Content("prog.bas"));
   EXPECT_EQ(77, m.machine->GetMem()->Get(0x4003)) << "the program downloaded and run";
}
