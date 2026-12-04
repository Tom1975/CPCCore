#include "gtest/gtest.h"

#include "TestUtils.h"
#include "Albireo.h"
#include "Ch376.h"
#include "CslScript.h"
#include "Motherboard.h"
#include "RomBoard.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

// Albireo (Albireo.h) and its CH376 (Ch376.h) : the parallel interface and the file commands of the datasheets
// (WCH CH376 Datasheet I / II), on host folders ; then UniDOS and its Albireo node on a 6128.

namespace fs = std::filesystem;

namespace
{

class TempFolder
{
public:
   explicit TempFolder(const char* name) : path_(fs::temp_directory_path() / name)
   {
      std::error_code error;
      fs::permissions(path_, fs::perms::owner_all, fs::perm_options::add, error);
      fs::remove_all(path_, error);
      fs::create_directories(path_);
   }
   ~TempFolder()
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

// What a driver on the CPC does with the two ports
class Driver
{
public:
   explicit Driver(Ch376& chip) : chip_(chip) {}
   void Cmd(unsigned char command) { chip_.WriteCommand(command); }
   void Data(std::initializer_list<unsigned char> bytes) { for (unsigned char b : bytes) chip_.WriteData(b); }
   unsigned char Read() { return chip_.ReadData(); }
   void Name(const std::string& name)
   {
      Cmd(Ch376::CMD_SET_FILE_NAME);
      for (char c : name) chip_.WriteData(static_cast<unsigned char>(c));
      chip_.WriteData(0);
   }
   // Waits for INT# (as UniDOS polls bit 7 of the status port), then GET_STATUS
   unsigned char Wait()
   {
      for (int us = 0; us < 100000 && (chip_.ReadStatus() & Ch376::kStatusIntHigh); us++)
         chip_.Tick1us();
      Cmd(Ch376::CMD_GET_STATUS);
      return Read();
   }
   unsigned char Run(unsigned char command) { Cmd(command); return Wait(); }
   unsigned char Open(const std::string& name) { Name(name); return Run(Ch376::CMD_FILE_OPEN); }
   std::vector<unsigned char> UsbData()
   {
      Cmd(Ch376::CMD_RD_USB_DATA0);
      std::vector<unsigned char> data(Read());
      for (auto& b : data) b = Read();
      return data;
   }
   std::string ReadFile(uint16_t count)
   {
      std::string content;
      Cmd(Ch376::CMD_BYTE_READ);
      Data({ static_cast<unsigned char>(count & 0xFF), static_cast<unsigned char>(count >> 8) });
      chunks_.clear();
      while (Wait() == Ch376::USB_INT_DISK_READ)
      {
         const std::vector<unsigned char> data = UsbData();
         chunks_.push_back(data.size());
         content.append(data.begin(), data.end());
         Cmd(Ch376::CMD_BYTE_RD_GO);
      }
      return content;
   }
   unsigned char WriteFile(const std::string& content)
   {
      Cmd(Ch376::CMD_BYTE_WRITE);
      Data({ static_cast<unsigned char>(content.size() & 0xFF), static_cast<unsigned char>(content.size() >> 8) });
      size_t at = 0;
      unsigned char status;
      while ((status = Wait()) == Ch376::USB_INT_DISK_WRITE)
      {
         Cmd(Ch376::CMD_WR_REQ_DATA);
         const unsigned char length = Read();
         for (int i = 0; i < length; i++) chip_.WriteData(static_cast<unsigned char>(content[at++]));
         Cmd(Ch376::CMD_BYTE_WR_GO);
      }
      return status;
   }
   unsigned char Close(bool update) { Cmd(Ch376::CMD_FILE_CLOSE); Data({ static_cast<unsigned char>(update) }); return Wait(); }
   std::vector<size_t> chunks_;

private:
   Ch376& chip_;
};

// A CH376 in SD card mode on 'folder'
struct SdChip
{
   explicit SdChip(const TempFolder& folder) : drive(chip)
   {
      chip.SetMedium(Ch376::kSdCard, folder.Storage());
      drive.Cmd(Ch376::CMD_SET_USB_MODE);
      drive.Data({ 0x03 });
      EXPECT_EQ(Ch376::CMD_RET_SUCCESS, drive.Read());
      EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_DISK_MOUNT));
   }
   Ch376 chip;
   Driver drive;
};

std::string Name11(const std::vector<unsigned char>& entry) { return std::string(entry.begin(), entry.begin() + 11); }

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------
// Parallel interface

TEST(Ch376, InterfaceCommandsAndStatusPort)
{
   Ch376 chip;
   Driver drive(chip);
   // After reset : no interrupt, not busy, the data port reads 00H (DS1 §5.5)
   EXPECT_EQ(Ch376::kStatusIntHigh, chip.ReadStatus());
   EXPECT_EQ(0x00, drive.Read());
   drive.Cmd(Ch376::CMD_CHECK_EXIST);
   drive.Data({ 0x57 });
   EXPECT_EQ(0xA8, drive.Read()) << "bitwise NOT of the input (DS1 §5.5)";
   drive.Cmd(Ch376::CMD_GET_IC_VER);
   EXPECT_EQ(0x40, drive.Read() & 0xC0) << "bit 7 = 0, bit 6 = 1 (DS1 §5.1)";
   drive.Cmd(Ch376::CMD_SET_USB_MODE);
   drive.Data({ 0x08 });
   EXPECT_EQ(Ch376::CMD_RET_ABORT, drive.Read());

   // A command with an interrupt : busy, then INT# low until GET_STATUS (DS1 §5.10, §6.2)
   drive.Cmd(Ch376::CMD_SET_USB_MODE);
   drive.Data({ 0x03 });
   EXPECT_EQ(Ch376::CMD_RET_SUCCESS, drive.Read());
   drive.Cmd(Ch376::CMD_DISK_MOUNT);
   EXPECT_EQ(Ch376::kStatusIntHigh | Ch376::kStatusBusy, chip.ReadStatus());
   for (int i = 0; i < 10000 && chip.Busy(); i++) chip.Tick1us();
   EXPECT_EQ(0x00, chip.ReadStatus()) << "INT# low, not busy";
   EXPECT_TRUE(chip.IntActive());
   drive.Cmd(Ch376::CMD_GET_STATUS);
   EXPECT_EQ(Ch376::USB_INT_DISK_ERR, drive.Read()) << "no SD card";
   EXPECT_EQ(Ch376::kStatusIntHigh, chip.ReadStatus());

   // RESET_ALL : busy, back to mode 0, no interrupt
   drive.Cmd(Ch376::CMD_RESET_ALL);
   EXPECT_TRUE(chip.Busy());
   EXPECT_EQ(0, chip.Mode());
   for (int i = 0; i < 2000; i++) chip.Tick1us();
   EXPECT_EQ(Ch376::kStatusIntHigh, chip.ReadStatus());
}

TEST(Ch376, MediaFollowTheMode)
{
   TempFolder sd("sugarbox_ch376_sd"), usb("sugarbox_ch376_usb");
   sd.Write("SD.TXT", "sd");
   usb.Write("USB.TXT", "usb");
   Ch376 chip;
   Driver drive(chip);
   chip.SetMedium(Ch376::kSdCard, sd.Storage());

   // USB host mode without a key
   drive.Cmd(Ch376::CMD_SET_USB_MODE);
   drive.Data({ 0x06 });
   EXPECT_EQ(Ch376::CMD_RET_SUCCESS, drive.Read());
   EXPECT_EQ(Ch376::USB_INT_DISCONNECT, drive.Run(Ch376::CMD_DISK_CONNECT));
   EXPECT_EQ(Ch376::USB_INT_DISCONNECT, drive.Run(Ch376::CMD_DISK_MOUNT));
   drive.Cmd(Ch376::CMD_TEST_CONNECT);
   EXPECT_EQ(Ch376::USB_INT_DISCONNECT, drive.Read());
   // A key plugged in an enabled host mode : USB_INT_CONNECT (DS1 §5.9)
   chip.SetMedium(Ch376::kUsb, usb.Storage());
   EXPECT_TRUE(chip.IntActive());
   drive.Cmd(Ch376::CMD_GET_STATUS);
   EXPECT_EQ(Ch376::USB_INT_CONNECT, drive.Read());
   drive.Cmd(Ch376::CMD_TEST_CONNECT);
   EXPECT_EQ(Ch376::USB_INT_CONNECT, drive.Read()) << "connected, not initialised";
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_DISK_MOUNT));
   EXPECT_EQ(36u, drive.UsbData().size()) << "inquiry data (DS1 §5.17)";
   drive.Cmd(Ch376::CMD_TEST_CONNECT);
   EXPECT_EQ(Ch376::USB_INT_USB_READY, drive.Read());
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Open("/USB.TXT"));
   EXPECT_EQ(Ch376::ERR_MISS_FILE, drive.Open("/SD.TXT"));

   // SD card mode : the other medium
   drive.Cmd(Ch376::CMD_SET_USB_MODE);
   drive.Data({ 0x03 });
   drive.Read();
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_DISK_MOUNT));
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Open("/SD.TXT"));
   // Unplugging the USB key in SD mode : no event
   chip.SetMedium(Ch376::kUsb, nullptr);
   EXPECT_FALSE(chip.IntActive());
   // Removing the SD card closes what was open
   chip.SetMedium(Ch376::kSdCard, nullptr);
   EXPECT_EQ(Ch376::ERR_DISK_DISCON, drive.Open("/SD.TXT"));
}

// ---------------------------------------------------------------------------------------------------------------------
// Names and directories

TEST(Ch376, ShortNamesOfTheHostNames)
{
   std::vector<std::string> taken;
   EXPECT_EQ("README  TXT", Ch376::ShortName("README.TXT", taken));
   EXPECT_EQ("README  TXT", Ch376::ShortName("readme.txt", taken)) << "a valid 8.3 name in upper case";
   EXPECT_EQ("MAKEFILE   ", Ch376::ShortName("Makefile", taken));
   EXPECT_EQ("LONGNA~1TXT", Ch376::ShortName("Long name file.txt", taken));
   EXPECT_EQ("ARCHIV~1GZ ", Ch376::ShortName("archive.tar.gz", taken));
   EXPECT_EQ("GITIGN~1   ", Ch376::ShortName(".gitignore", taken));
   EXPECT_EQ("A_B~1   C  ", Ch376::ShortName("a+b.c", taken)) << "'+' is not a short name character";
   taken = { "README  TXT", "LONGNA~1TXT" };
   EXPECT_EQ("README~1TXT", Ch376::ShortName("ReadMe.txt", taken)) << "taken : an alias";
   EXPECT_EQ("LONGNA~2TXT", Ch376::ShortName("Long name 2.txt", taken));
   for (int i = 1; i <= 9; i++) taken.push_back("LONGNA~" + std::to_string(i) + "TXT");
   EXPECT_EQ("LONGN~10TXT", Ch376::ShortName("Long name 3.txt", taken)) << "the basis is cut for a longer tail";
}

TEST(Ch376, OpenFilesAndDirectoriesStepByStep)
{
   TempFolder sd("sugarbox_ch376_open");
   sd.Write("YEAR2004/MONTH05.NEW/ADC.TXT", "adc");
   sd.Write("TODAY1.TXT", "today");
   SdChip m(sd);
   Driver& drive = m.drive;

   // DS1 §5.18 : the root, a file of the root, a path opened level by level
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Open("")) << "file system initialised";
   EXPECT_EQ(Ch376::ERR_OPEN_DIR, drive.Open("/"));
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Open("/TODAY1.TXT"));
   drive.Cmd(Ch376::CMD_READ_VAR32);
   drive.Data({ 0x68 });
   EXPECT_EQ(5, drive.Read()) << "GET_FILE_SIZE";
   EXPECT_EQ(Ch376::ERR_OPEN_DIR, drive.Open("/YEAR2004"));
   drive.Cmd(Ch376::CMD_READ_VAR32);
   drive.Data({ 0x68 });
   EXPECT_EQ(0xFF, drive.Read()) << "a directory : length 0FFFFFFFFH";
   EXPECT_EQ(Ch376::ERR_OPEN_DIR, drive.Open("MONTH05.NEW"));
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Open("ADC.TXT"));
   EXPECT_EQ("adc", drive.ReadFile(100));
   EXPECT_EQ(Ch376::ERR_MISS_FILE, drive.Open("TODAY1.TXT")) << "not in the current directory";
   EXPECT_EQ(Ch376::ERR_MISS_FILE, drive.Open("/today1.txt")) << "names are upper case (DS1 §5.15)";
   EXPECT_EQ(Ch376::ERR_OPEN_DIR, drive.Open("/YEAR2004"));
   EXPECT_EQ(Ch376::ERR_OPEN_DIR, drive.Open("..")) << "the parent";
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Open("TODAY1.TXT"));
}

TEST(Ch376, EnumerationWithAWildcard)
{
   TempFolder sd("sugarbox_ch376_enum");
   sd.Write("USB.TXT", "1");
   sd.Write("USB1234", "22");
   sd.Write("XUSB", "3");
   sd.Write("SUB/INNER.BIN", "4");
   SdChip m(sd);
   Driver& drive = m.drive;

   auto list = [&drive](const std::string& pattern) {
      std::vector<std::string> names;
      drive.Name(pattern);
      unsigned char status = drive.Run(Ch376::CMD_FILE_OPEN);
      while (status == Ch376::USB_INT_DISK_READ)
      {
         const std::vector<unsigned char> entry = drive.UsbData();
         EXPECT_EQ(32u, entry.size());
         names.push_back(Name11(entry));
         status = drive.Run(Ch376::CMD_FILE_ENUM_GO);
      }
      EXPECT_EQ(Ch376::ERR_MISS_FILE, status) << "end of the enumeration (DS1 §5.19)";
      return names;
   };
   EXPECT_EQ((std::vector<std::string>{ "SUB        ", "USB     TXT", "USB1234    ", "XUSB       " }), list("/*"));
   EXPECT_EQ((std::vector<std::string>{ "USB     TXT", "USB1234    " }), list("/USB*"));
   EXPECT_EQ(Ch376::ERR_OPEN_DIR, drive.Open("/SUB"));
   EXPECT_EQ((std::vector<std::string>{ ".          ", "..         ", "INNER   BIN" }), list("*"))
      << "a subdirectory starts with . and ..";

   // FAT_DIR_INFO : attribute, length
   drive.Name("/USB1*");
   ASSERT_EQ(Ch376::USB_INT_DISK_READ, drive.Run(Ch376::CMD_FILE_OPEN));
   const std::vector<unsigned char> entry = drive.UsbData();
   EXPECT_EQ(0x20, entry[0x0B]) << "archive";
   EXPECT_EQ(2, entry[0x1C]);
   drive.Name("/SU*");
   ASSERT_EQ(Ch376::USB_INT_DISK_READ, drive.Run(Ch376::CMD_FILE_OPEN));
   EXPECT_EQ(0x10, drive.UsbData()[0x0B]) << "directory";
}

// ---------------------------------------------------------------------------------------------------------------------
// Bytes

TEST(Ch376, ByteReadInRoundsAndLocate)
{
   TempFolder sd("sugarbox_ch376_read");
   std::string content;
   for (int i = 0; i < 600; i++) content += static_cast<char>('A' + i % 26);
   sd.Write("DATA.BIN", content);
   SdChip m(sd);
   Driver& drive = m.drive;
   ASSERT_EQ(Ch376::USB_INT_SUCCESS, drive.Open("/DATA.BIN"));
   EXPECT_EQ(content.substr(0, 300), drive.ReadFile(300));
   EXPECT_EQ((std::vector<size_t>{ 255, 45 }), drive.chunks_) << "rounds of USB_INT_DISK_READ (DS1 §5.27)";
   EXPECT_EQ(content.substr(300), drive.ReadFile(1000)) << "up to the end of the file";

   // BYTE_LOCATE : the LBA of the pointer, 0FFFFFFFFH at the end (DS1 §5.25)
   drive.Cmd(Ch376::CMD_BYTE_LOCATE);
   drive.Data({ 158, 0, 0, 0 });
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Wait());
   std::vector<unsigned char> lba = drive.UsbData();
   ASSERT_EQ(4u, lba.size());
   EXPECT_NE(0xFF, lba[3]);
   EXPECT_EQ(content.substr(158, 2), drive.ReadFile(2));
   drive.Cmd(Ch376::CMD_BYTE_LOCATE);
   drive.Data({ 0xFF, 0xFF, 0xFF, 0xFF });
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Wait());
   lba = drive.UsbData();
   EXPECT_EQ((std::vector<unsigned char>{ 0xFF, 0xFF, 0xFF, 0xFF }), lba);
   EXPECT_EQ("", drive.ReadFile(10));
   EXPECT_TRUE(drive.chunks_.empty()) << "at the end : USB_INT_SUCCESS at once";
}

TEST(Ch376, CreateWriteAndTheLengthOfTheDirectory)
{
   TempFolder sd("sugarbox_ch376_write");
   SdChip m(sd);
   Driver& drive = m.drive;
   std::string content(400, 'x');
   content[0] = 'S';

   drive.Name("/NEW.BIN");
   ASSERT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_FILE_CREATE));
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.WriteFile(content));
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Close(true));
   EXPECT_EQ(content, sd.Content("NEW.BIN"));

   // Appended without updating the length : the directory keeps the old one (DS1 §5.22, §5.29)
   ASSERT_EQ(Ch376::USB_INT_SUCCESS, drive.Open("/NEW.BIN"));
   drive.Cmd(Ch376::CMD_BYTE_LOCATE);
   drive.Data({ 0xFF, 0xFF, 0xFF, 0xFF });
   drive.Wait();
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.WriteFile("tail"));
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Close(false));
   EXPECT_EQ(content, sd.Content("NEW.BIN"));
   // Updated by a write of 0 bytes
   ASSERT_EQ(Ch376::USB_INT_SUCCESS, drive.Open("/NEW.BIN"));
   drive.Cmd(Ch376::CMD_BYTE_LOCATE);
   drive.Data({ 0xFF, 0xFF, 0xFF, 0xFF });
   drive.Wait();
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.WriteFile("tail"));
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.WriteFile(""));
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Close(false));
   EXPECT_EQ(content + "tail", sd.Content("NEW.BIN"));
   // SET_FILE_SIZE, then FILE_CLOSE with the update
   ASSERT_EQ(Ch376::USB_INT_SUCCESS, drive.Open("/NEW.BIN"));
   drive.Cmd(Ch376::CMD_WRITE_VAR32);
   drive.Data({ 0x68, 3, 0, 0, 0 });
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Close(true));
   EXPECT_EQ("Sxx", sd.Content("NEW.BIN"));

   // FILE_CREATE on an existing file empties it ; on a directory : ERR_FOUND_NAME
   drive.Name("/NEW.BIN");
   ASSERT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_FILE_CREATE));
   drive.Close(true);
   EXPECT_EQ("", sd.Content("NEW.BIN"));
   drive.Name("/DIR");
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_DIR_CREATE));
   EXPECT_TRUE(fs::is_directory(sd.Path() / "DIR"));
   drive.Name("/DIR");
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_DIR_CREATE)) << "an existing directory is opened";
   drive.Name("/DIR");
   EXPECT_EQ(Ch376::ERR_FOUND_NAME, drive.Run(Ch376::CMD_FILE_CREATE));
   drive.Name("/NEW.BIN");
   EXPECT_EQ(Ch376::ERR_FOUND_NAME, drive.Run(Ch376::CMD_DIR_CREATE)) << "a file of that name";
}

TEST(Ch376, EraseFilesAndDirectories)
{
   TempFolder sd("sugarbox_ch376_erase");
   sd.Write("A.TXT", "a");
   sd.Write("B.TXT", "b");
   sd.Write("EMPTY/.keep", "");
   fs::remove(sd.Path() / "EMPTY" / ".keep");
   SdChip m(sd);
   Driver& drive = m.drive;
   // By name, the file not open (DS1 §5.21)
   drive.Name("/A.TXT");
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_FILE_ERASE));
   EXPECT_FALSE(fs::exists(sd.Path() / "A.TXT"));
   drive.Name("/A.TXT");
   EXPECT_EQ(Ch376::ERR_MISS_FILE, drive.Run(Ch376::CMD_FILE_ERASE));
   // The opened file
   ASSERT_EQ(Ch376::USB_INT_SUCCESS, drive.Open("/B.TXT"));
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_FILE_ERASE));
   EXPECT_FALSE(fs::exists(sd.Path() / "B.TXT"));
   // A directory opened first
   ASSERT_EQ(Ch376::ERR_OPEN_DIR, drive.Open("/EMPTY"));
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_FILE_ERASE));
   EXPECT_FALSE(fs::exists(sd.Path() / "EMPTY"));
}

TEST(Ch376, DirectoryInformationRenamesProtectsAndDates)
{
   TempFolder sd("sugarbox_ch376_info");
   sd.Write("OLD.TXT", "hello");
   SdChip m(sd);
   Driver& drive = m.drive;
   ASSERT_EQ(Ch376::USB_INT_SUCCESS, drive.Open("/OLD.TXT"));
   drive.Cmd(Ch376::CMD_DIR_INFO_READ);
   drive.Data({ 0xFF });
   ASSERT_EQ(Ch376::USB_INT_SUCCESS, drive.Wait());
   const std::vector<unsigned char> entry = drive.UsbData();
   ASSERT_EQ(32u, entry.size());
   EXPECT_EQ("OLD     TXT", Name11(entry));
   EXPECT_EQ(5, entry[0x1C]);

   // DS1 §5.24 : DIR_INFO_READ, WR_OFS_DATA, DIR_INFO_SAVE (as UniDOS renames, protects and dates)
   drive.Cmd(Ch376::CMD_DIR_INFO_READ);
   drive.Data({ 0xFF });
   drive.Wait();
   drive.Cmd(Ch376::CMD_WR_OFS_DATA);
   drive.Data({ 0x00, 11, 'N', 'E', 'W', ' ', ' ', ' ', ' ', ' ', 'B', 'A', 'S' });
   drive.Cmd(Ch376::CMD_WR_OFS_DATA);
   drive.Data({ 0x0B, 1, 0x21 });
   // 14 August 1985, 12:30:00
   const unsigned int date = (5 << 9) | (8 << 5) | 14, time = (12 << 11) | (30 << 5);
   drive.Cmd(Ch376::CMD_WR_OFS_DATA);
   drive.Data({ 0x16, 4, static_cast<unsigned char>(time & 0xFF), static_cast<unsigned char>(time >> 8),
                static_cast<unsigned char>(date & 0xFF), static_cast<unsigned char>(date >> 8) });
   ASSERT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_DIR_INFO_SAVE));
   EXPECT_FALSE(fs::exists(sd.Path() / "OLD.TXT"));
   ASSERT_TRUE(fs::exists(sd.Path() / "NEW.BAS"));
   EXPECT_EQ(fs::perms::none, fs::status(sd.Path() / "NEW.BAS").permissions() & fs::perms::owner_write);
   EXPECT_EQ("hello", drive.ReadFile(10)) << "the file stays open under its new name";

   drive.Close(false);
   ASSERT_EQ(Ch376::USB_INT_SUCCESS, drive.Open("/NEW.BAS"));
   drive.Cmd(Ch376::CMD_DIR_INFO_READ);
   drive.Data({ 0xFF });
   drive.Wait();
   const std::vector<unsigned char> saved = drive.UsbData();
   EXPECT_EQ(0x21, saved[0x0B]);
   EXPECT_EQ(date, static_cast<unsigned int>(saved[0x18] | (saved[0x19] << 8)));
   EXPECT_EQ(time, static_cast<unsigned int>(saved[0x16] | (saved[0x17] << 8)));
   EXPECT_EQ(Ch376::USB_INT_DISK_ERR, drive.WriteFile("x")) << "protected";
}

// ---------------------------------------------------------------------------------------------------------------------
// The card

TEST(Albireo, PortsJumpersAndReset)
{
   Albireo card;
   card.PowerOn();
   unsigned char data = 0;
   // #FE81 : command / status, #FE80 : data ; nothing elsewhere (full decode)
   card.IoWrite(0xFE81, Ch376::CMD_CHECK_EXIST);
   card.IoWrite(0xFE80, 0x55);
   ASSERT_TRUE(card.IoRead(0xFE80, data));
   EXPECT_EQ(0xAA, data);
   ASSERT_TRUE(card.IoRead(0xFE81, data));
   EXPECT_EQ(Ch376::kStatusIntHigh, data);
   EXPECT_FALSE(card.IoRead(0xFE82, data));
   EXPECT_FALSE(card.IoRead(0xFE40, data));
   // JP2 / JP3 : #FE40
   ASSERT_TRUE(card.SetSetting("Address", "#FE40"));
   EXPECT_FALSE(card.IoRead(0xFE80, data));
   card.IoWrite(0xFE41, Ch376::CMD_CHECK_EXIST);
   card.IoWrite(0xFE40, 0x0F);
   ASSERT_TRUE(card.IoRead(0xFE40, data));
   EXPECT_EQ(0xF0, data);
   EXPECT_FALSE(card.SetSetting("Address", "#FE00"));

   // S2 : the reset of the CPC resets the CH376, or not
   card.IoWrite(0xFE41, Ch376::CMD_SET_USB_MODE);
   card.IoWrite(0xFE40, 0x03);
   EXPECT_EQ(3, card.Chip().Mode());
   ASSERT_TRUE(card.SetSetting("ResetWithCpc", "0"));
   card.Reset();
   EXPECT_EQ(3, card.Chip().Mode());
   ASSERT_TRUE(card.SetSetting("ResetWithCpc", "1"));
   card.Reset();
   EXPECT_EQ(0, card.Chip().Mode());
   // A µs every 4 ticks of the 4 MHz clock
   EXPECT_EQ(4u, card.Tick());
}

TEST(RomBoard, AmsdosHeaderOfARomFileIsSkipped)
{
   RomBoard board;
   std::vector<unsigned char> file(128 + 16384, 0);
   const char name[] = "TESTROM ROM";
   memcpy(&file[1], name, 11);
   file[18] = 2;
   unsigned int sum = 0;
   for (int i = 0; i < 67; i++) sum += file[i];
   file[67] = sum & 0xFF;
   file[68] = (sum >> 8) & 0xFF;
   file[128] = 0x01;      // ROM type, then the version
   file[129] = 0x42;
   ASSERT_TRUE(board.SetFileSetting("Socket_5", "test.rom", file.data(), file.size()));
   EXPECT_EQ(0x01, board.Rom(5)[0]);
   EXPECT_EQ(0x42, board.Rom(5)[1]);
}

// ---------------------------------------------------------------------------------------------------------------------
// UniDOS and its Albireo node on a 6128 (ROM 7 : UniDOS, ROM 6 : node ALBIREO)

namespace
{
class CslHost : public ICslHost
{
public:
   void RequestScreenshot(const fs::path&) override {}
};

std::vector<unsigned char> ReadRom(const char* name)
{
   std::ifstream stream(TestWorkspace::Fixture(std::string("ROM/") + name), std::ios::binary);
   return std::vector<unsigned char>((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
}

struct UniDosMachine
{
   UniDosMachine(const TempFolder& sd, const TempFolder& usb)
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
      EXPECT_TRUE(board->SetExpansionChain({ "rom_board", "albireo" }));
      const std::vector<unsigned char> unidos = ReadRom("UNIDOS.ROM"), node = ReadRom("ALBIREO.ROM");
      EXPECT_TRUE(board->GetRomBoard()->SetFileSetting("Socket_7", "UNIDOS.ROM", unidos.data(), unidos.size()));
      EXPECT_TRUE(board->GetRomBoard()->SetFileSetting("Socket_6", "ALBIREO.ROM", node.data(), node.size()));
      EXPECT_TRUE(machine->SetDeviceSetting("albireo", "SdCard", sd.Path().u8string()));
      EXPECT_TRUE(machine->SetDeviceSetting("albireo", "UsbKey", usb.Path().u8string()));
      machine->OnOff();
   }
   bool Type(const std::string& script)
   {
      CslHost host;
      CslScript csl(machine.get(), &host);
      const bool ok = csl.RunText("csl_version 1.5\nkey_delay 80000 160000 400000\n" + script, "albireo.csl");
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

TEST(Albireo, UniDosRunsAndSavesOnTheHostFolders)
{
   TempFolder sd("sugarbox_albireo_sd"), usb("sugarbox_albireo_usb");
   sd.Write("HELLO.BAS", "10 POKE &4000,42\r\n");
   usb.Write("prog.bas", "10 POKE &4001,7\r\n");
   UniDosMachine m(sd, usb);
   ASSERT_TRUE(m.Type("wait 3000000\n"
                      "key_output 'RUN\"SD:HELLO\"\\(RET)'\nwait 3000000\n"
                      "key_output 'RUN\"UMS:PROG\"\\(RET)'\nwait 3000000\n"
                      "key_output 'SAVE\"SD:OUT\"\\(RET)'\nwait 3000000\n"));
   EXPECT_EQ(42, m.machine->GetMem()->Get(0x4000)) << "RUN from the microSD card";
   EXPECT_EQ(7, m.machine->GetMem()->Get(0x4001)) << "RUN from the USB key (a lower case host name)";
   // SAVE : a BASIC file with its AMSDOS header (type 0 : BASIC)
   const std::string saved = sd.Content("OUT.BAS");
   ASSERT_GT(saved.size(), 128u);
   EXPECT_EQ(std::string("OUT     BAS"), saved.substr(1, 11));
   EXPECT_EQ(0, saved[18]);
   EXPECT_TRUE(fs::exists(sd.Path() / "!UNIDOS!.NVM")) << "UniDOS keeps its settings on the card";
}
