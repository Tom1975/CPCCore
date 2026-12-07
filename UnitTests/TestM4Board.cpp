#include "gtest/gtest.h"

#include "TestUtils.h"
#include "CslScript.h"
#include "ExpansionPort.h"
#include "M4Board.h"
#include "Motherboard.h"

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
