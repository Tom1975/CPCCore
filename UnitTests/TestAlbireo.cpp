#include "gtest/gtest.h"

#include "TestUtils.h"
#include "Albireo.h"
#include "Ch376.h"
#include "FatImageStorage.h"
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

namespace
{
// The 64-byte blocks of DISK_READ (count sectors from lba) ; the last status
unsigned char DiskRead(Driver& drive, uint32_t lba, unsigned char count, std::string& data)
{
   drive.Cmd(Ch376::CMD_DISK_READ);
   drive.Data({ static_cast<unsigned char>(lba), static_cast<unsigned char>(lba >> 8), static_cast<unsigned char>(lba >> 16),
                static_cast<unsigned char>(lba >> 24), count });
   unsigned char status;
   while ((status = drive.Wait()) == Ch376::USB_INT_DISK_READ)
   {
      const std::vector<unsigned char> block = drive.UsbData();
      EXPECT_EQ(64u, block.size());
      data.append(block.begin(), block.end());
      drive.Cmd(Ch376::CMD_DISK_RD_GO);
   }
   return status;
}

unsigned char DiskWrite(Ch376& chip, Driver& drive, uint32_t lba, const std::string& data)
{
   drive.Cmd(Ch376::CMD_DISK_WRITE);
   drive.Data({ static_cast<unsigned char>(lba), static_cast<unsigned char>(lba >> 8), static_cast<unsigned char>(lba >> 16),
                static_cast<unsigned char>(lba >> 24), static_cast<unsigned char>(data.size() / 512) });
   unsigned char status;
   size_t at = 0;
   while ((status = drive.Wait()) == Ch376::USB_INT_DISK_WRITE)
   {
      drive.Cmd(Ch376::CMD_WR_HOST_DATA);
      chip.WriteData(64);
      for (int i = 0; i < 64; i++) chip.WriteData(static_cast<unsigned char>(data[at++]));
      drive.Cmd(Ch376::CMD_DISK_WR_GO);
   }
   return status;
}

std::string Sectors(int count, char first)
{
   std::string data;
   for (int s = 0; s < count; s++) data += std::string(512, static_cast<char>(first + s));
   return data;
}
}  // namespace

TEST(Ch376, PhysicalSectorsOfAnImageInUsbHostMode)
{
   TempFolder folder("sugarbox_ch376_image");
   folder.Write("key.img", Sectors(64, 'A'));
   Ch376 chip;
   Driver drive(chip);
   chip.SetMedium(Ch376::kUsb, std::unique_ptr<IHostStorage>(new HostImageStorage((folder.Path() / "key.img").u8string())));
   drive.Cmd(Ch376::CMD_SET_USB_MODE);
   drive.Data({ 0x06 });
   EXPECT_EQ(Ch376::CMD_RET_SUCCESS, drive.Read());
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_DISK_CONNECT));
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_DISK_MOUNT)) << "an image mounts (its FAT is the driver's)";
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_DISK_CAPACITY));
   EXPECT_EQ(std::vector<unsigned char>({ 64, 0, 0, 0 }), drive.UsbData());
   EXPECT_EQ(Ch376::ERR_DISK_DISCON, drive.Open("FILE.TXT")) << "no file level on an image";

   // DISK_READ : 8 blocks of 64 bytes per sector, an interrupt each, then USB_INT_SUCCESS
   std::string data;
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, DiskRead(drive, 3, 2, data));
   EXPECT_EQ(Sectors(2, 'D'), data);
   data.clear();
   EXPECT_EQ(Ch376::USB_INT_DISK_ERR, DiskRead(drive, 64, 1, data)) << "past the end of the image";
   // DISK_WRITE : a block asked for by each USB_INT_DISK_WRITE, given by WR_HOST_DATA
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, DiskWrite(chip, drive, 5, Sectors(2, 'a')));
   EXPECT_EQ(Sectors(2, 'a'), folder.Content("key.img").substr(5 * 512, 1024));
   EXPECT_EQ(Sectors(1, 'H'), folder.Content("key.img").substr(7 * 512, 512)) << "the next sector untouched";
   // RD_GO / WR_GO out of an operation
   EXPECT_EQ(Ch376::USB_INT_DISK_ERR, drive.Run(Ch376::CMD_DISK_RD_GO));
   // A protected key
   chip.GetMedium(Ch376::kUsb)->SetReadOnly(true);
   EXPECT_EQ(Ch376::USB_INT_DISK_ERR, DiskWrite(chip, drive, 0, Sectors(1, 'z')));
   EXPECT_EQ('A', folder.Content("key.img")[0]);

   // SD card mode : the sector commands are not supported (DS1 §5.37)
   chip.SetMedium(Ch376::kSdCard, std::unique_ptr<IHostStorage>(new HostImageStorage((folder.Path() / "key.img").u8string())));
   drive.Cmd(Ch376::CMD_SET_USB_MODE);
   drive.Data({ 0x03 });
   EXPECT_EQ(Ch376::CMD_RET_SUCCESS, drive.Read());
   data.clear();
   EXPECT_EQ(Ch376::USB_INT_DISK_ERR, DiskRead(drive, 0, 1, data));
}

TEST(Ch376, FileSectorsOnAFolderInUsbHostMode)
{
   TempFolder folder("sugarbox_ch376_secfile");
   folder.Write("DATA.BIN", Sectors(2, 'p') + std::string(476, 'r'));   // 1500 bytes
   Ch376 chip;
   Driver drive(chip);
   chip.SetMedium(Ch376::kUsb, folder.Storage());
   drive.Cmd(Ch376::CMD_SET_USB_MODE);
   drive.Data({ 0x06 });
   EXPECT_EQ(Ch376::CMD_RET_SUCCESS, drive.Read());
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_DISK_MOUNT));
   ASSERT_EQ(Ch376::USB_INT_SUCCESS, drive.Open("/DATA.BIN"));

   // SEC_READ : sectors allowed (3 : up to the end) and their LBA ; DISK_READ reads them
   drive.Cmd(Ch376::CMD_SEC_READ);
   drive.Data({ 5 });
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Wait());
   std::vector<unsigned char> info = drive.UsbData();
   ASSERT_EQ(8u, info.size());
   EXPECT_EQ(3, info[0]);
   const uint32_t lba = info[4] | (info[5] << 8) | (info[6] << 16) | (static_cast<uint32_t>(info[7]) << 24);
   std::string data;
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, DiskRead(drive, lba, 3, data));
   EXPECT_EQ(Sectors(2, 'p') + std::string(476, 'r') + std::string(36, '\0'), data);
   drive.Cmd(Ch376::CMD_SEC_READ);
   drive.Data({ 1 });
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Wait());
   EXPECT_EQ(0, drive.UsbData()[0]) << "at the end of the file";
   // SEC_LOCATE : the LBA of a sector of the file
   drive.Cmd(Ch376::CMD_SEC_LOCATE);
   drive.Data({ 1, 0, 0, 0 });
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Wait());
   info = drive.UsbData();
   EXPECT_EQ(lba + 1, info[0] | (info[1] << 8) | (info[2] << 16) | (static_cast<uint32_t>(info[3]) << 24));
   data.clear();
   EXPECT_EQ(Ch376::USB_INT_DISK_ERR, DiskRead(drive, lba + 0x800, 1, data)) << "a sector of no open file";
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Close(false));

   // SEC_WRITE on a new file : 2 sectors, written by DISK_WRITE, the length refreshed by SEC_WRITE 0
   drive.Name("/NEW.BIN");
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_FILE_CREATE));
   drive.Cmd(Ch376::CMD_SEC_WRITE);
   drive.Data({ 2 });
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Wait());
   info = drive.UsbData();
   EXPECT_EQ(2, info[0]);
   const uint32_t new_lba = info[4] | (info[5] << 8) | (info[6] << 16) | (static_cast<uint32_t>(info[7]) << 24);
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, DiskWrite(chip, drive, new_lba, Sectors(2, 'w')));
   drive.Cmd(Ch376::CMD_SEC_WRITE);
   drive.Data({ 0 });
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Wait());
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Close(false));
   EXPECT_EQ(Sectors(2, 'w'), folder.Content("NEW.BIN"));

   // SD card mode : not supported
   SdChip sd(folder);
   ASSERT_EQ(Ch376::USB_INT_SUCCESS, sd.drive.Open("/DATA.BIN"));
   sd.drive.Cmd(Ch376::CMD_SEC_READ);
   sd.drive.Data({ 1 });
   EXPECT_EQ(Ch376::USB_INT_DISK_ERR, sd.drive.Wait());
}

namespace
{
std::string ReadImageFile(const fs::path& image, const std::string& name)
{
   FatImageStorage storage(image.u8string());
   const IHostStorage::Handle handle = storage.Open(name, IHostStorage::OpenMode::Read);
   if (handle == IHostStorage::kNoHandle) return "<none>";
   std::string content(static_cast<size_t>(storage.Size(handle)), '\0');
   storage.Read(handle, reinterpret_cast<unsigned char*>(&content[0]), static_cast<int>(content.size()));
   storage.Close(handle);
   return content;
}

void WriteImageFile(const fs::path& image, const std::string& name, const std::string& content)
{
   FatImageStorage storage(image.u8string());
   const IHostStorage::Handle handle = storage.Open(name, IHostStorage::OpenMode::Create);
   ASSERT_NE(IHostStorage::kNoHandle, handle);
   storage.Write(handle, reinterpret_cast<const unsigned char*>(content.data()), static_cast<int>(content.size()));
   storage.Close(handle);
}

uint32_t Lba(const std::vector<unsigned char>& info, size_t at)
{
   return info[at] | (info[at + 1] << 8) | (info[at + 2] << 16) | (static_cast<uint32_t>(info[at + 3]) << 24);
}
}  // namespace

TEST(Ch376, FileCommandsAndSectorsOnAFatImage)
{
   // A USB key image with its FAT (FAT16 on a partition) : the file commands read and write the FAT of the image,
   // the sector commands give the sectors of the image
   TempFolder folder("sugarbox_ch376_fat");
   const fs::path image = folder.Path() / "key.img";
   ASSERT_TRUE(FatImageStorage::Create(image.u8string(), 32u << 20, true, 16));
   const std::string data = Sectors(2, 'p') + std::string(476, 'r');   // 1500 bytes
   WriteImageFile(image, "DATA.BIN", data);
   WriteImageFile(image, "Long name.txt", "long");
   Ch376 chip;
   Driver drive(chip);
   chip.SetMedium(Ch376::kUsb, std::unique_ptr<IHostStorage>(new FatImageStorage(image.u8string())));
   drive.Cmd(Ch376::CMD_SET_USB_MODE);
   drive.Data({ 0x06 });
   EXPECT_EQ(Ch376::CMD_RET_SUCCESS, drive.Read());
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_DISK_CONNECT));
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_DISK_MOUNT));

   // Files : read, by the short name of the image
   ASSERT_EQ(Ch376::USB_INT_SUCCESS, drive.Open("/DATA.BIN"));
   EXPECT_EQ(data, drive.ReadFile(2000));
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Close(false));
   ASSERT_EQ(Ch376::USB_INT_SUCCESS, drive.Open("/LONGNA~1.TXT"));
   EXPECT_EQ("long", drive.ReadFile(100));
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Close(false));

   // SEC_READ : the LBA of the image, DISK_READ reads the file there
   ASSERT_EQ(Ch376::USB_INT_SUCCESS, drive.Open("/DATA.BIN"));
   drive.Cmd(Ch376::CMD_SEC_READ);
   drive.Data({ 5 });
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Wait());
   std::vector<unsigned char> info = drive.UsbData();
   ASSERT_EQ(8u, info.size());
   EXPECT_EQ(3, info[0]);
   const uint32_t lba = Lba(info, 4);
   EXPECT_GT(lba, 2048u) << "in the partition";
   std::string sectors;
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, DiskRead(drive, lba, 3, sectors));
   EXPECT_EQ(data, sectors.substr(0, data.size()));
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Close(false));

   // BYTE_WRITE : a new file in the FAT of the image
   drive.Name("/NEW.TXT");
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_FILE_CREATE));
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.WriteFile("written by the CPC"));
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Close(true));

   // SEC_WRITE : clusters allocated, written by DISK_WRITE at their LBA, the length set by SEC_WRITE 0
   drive.Name("/SECT.BIN");
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_FILE_CREATE));
   drive.Cmd(Ch376::CMD_SEC_WRITE);
   drive.Data({ 2 });
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Wait());
   info = drive.UsbData();
   EXPECT_EQ(2, info[0]);
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, DiskWrite(chip, drive, Lba(info, 4), Sectors(2, 'w')));
   drive.Cmd(Ch376::CMD_SEC_WRITE);
   drive.Data({ 0 });
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Wait());
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Close(true));
   chip.SetMedium(Ch376::kUsb, nullptr);

   EXPECT_EQ("written by the CPC", ReadImageFile(image, "NEW.TXT"));
   EXPECT_EQ(Sectors(2, 'w'), ReadImageFile(image, "SECT.BIN"));
   EXPECT_EQ(data, ReadImageFile(image, "DATA.BIN"));
}

TEST(Albireo, UsbPortTakesAFolderOrAnImage)
{
   TempFolder folder("sugarbox_albireo_usbimage");
   folder.Write("key.img", Sectors(4, 'k'));
   Albireo card;
   card.PowerOn();
   const std::string image = (folder.Path() / "key.img").u8string();
   EXPECT_FALSE(card.SetStorageSetting("UsbImage", image, folder.Storage())) << "a folder is not an image";
   EXPECT_FALSE(card.SetStorageSetting("UsbKey", image, std::unique_ptr<IHostStorage>(new HostImageStorage(image))));
   ASSERT_TRUE(card.SetStorageSetting("UsbKey", folder.Path().u8string(), folder.Storage()));
   ASSERT_TRUE(card.SetStorageSetting("UsbImage", image, std::unique_ptr<IHostStorage>(new HostImageStorage(image))));
   EXPECT_TRUE(card.Chip().GetMedium(Ch376::kUsb)->HasSectors()) << "the last one set is in the port";
   EXPECT_FALSE(card.SettingNote("UsbKey").empty());
   EXPECT_EQ("no FAT : sectors only", card.SettingNote("UsbImage"));
   EXPECT_FALSE(card.SetStorageSetting("SdImage", image, std::unique_ptr<IHostStorage>(new FatImageStorage(image))))
      << "the SD card mode has the file commands only : an image without a FAT is refused";
   // Removing the folder setting leaves the image in the port
   ASSERT_TRUE(card.SetStorageSetting("UsbKey", "", nullptr));
   ASSERT_NE(nullptr, card.Chip().GetMedium(Ch376::kUsb));
   ASSERT_TRUE(card.SetStorageSetting("UsbImage", "", nullptr));
   EXPECT_EQ(nullptr, card.Chip().GetMedium(Ch376::kUsb));
}

TEST(Albireo, SavedStateOpensTheFileAgain)
{
   TempFolder folder("sugarbox_albireo_state");
   folder.Write("HELLO.TXT", "0123456789");
   std::vector<unsigned char> state;
   {
      Albireo card;
      card.PowerOn();
      ASSERT_TRUE(card.SetStorageSetting("SdCard", folder.Path().u8string(), folder.Storage()));
      Driver drive(card.Chip());
      drive.Cmd(Ch376::CMD_SET_USB_MODE);
      drive.Data({ 0x03 });
      drive.Read();
      EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_DISK_MOUNT));
      ASSERT_EQ(Ch376::USB_INT_SUCCESS, drive.Open("/HELLO.TXT"));
      EXPECT_EQ("0123", drive.ReadFile(4));
      ASSERT_TRUE(card.HasState());
      card.SaveState(state);
   }
   Albireo card;
   card.PowerOn();
   ASSERT_TRUE(card.SetStorageSetting("SdCard", folder.Path().u8string(), folder.Storage()));
   ASSERT_TRUE(card.LoadState(state.data(), state.size()));
   EXPECT_EQ(3, card.Chip().Mode());
   Driver drive(card.Chip());
   EXPECT_EQ("456", drive.ReadFile(3)) << "the file open again, at its position";
   EXPECT_FALSE(card.LoadState(state.data(), state.size() / 2)) << "a cut state is refused";
   EXPECT_EQ("789", drive.ReadFile(3)) << "and the card keeps its state";
}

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
      : UniDosMachine("SdCard", sd.Path().u8string(), "UsbKey", usb.Path().u8string())
   {
   }
   UniDosMachine(const char* sd_key, const std::string& sd, const char* usb_key, const std::string& usb)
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
      EXPECT_TRUE(machine->SetDeviceSetting("albireo", sd_key, sd));
      EXPECT_TRUE(machine->SetDeviceSetting("albireo", usb_key, usb));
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

TEST(Albireo, UniDosOnCardAndKeyImages)
{
   // The microSD card and the USB key as images with their FAT (FAT32 and FAT16)
   TempFolder folder("sugarbox_albireo_images");
   const fs::path sd = folder.Path() / "sd.img", usb = folder.Path() / "usb.img";
   ASSERT_TRUE(FatImageStorage::Create(sd.u8string(), 40u << 20, true, 32));
   ASSERT_TRUE(FatImageStorage::Create(usb.u8string(), 16u << 20, false, 16));
   WriteImageFile(sd, "HELLO.BAS", "10 POKE &4000,42\r\n");
   WriteImageFile(usb, "prog.bas", "10 POKE &4001,7\r\n");
   UniDosMachine m("SdImage", sd.u8string(), "UsbImage", usb.u8string());
   ASSERT_TRUE(m.Type("wait 3000000\n"
                      "key_output 'RUN\"SD:HELLO\"\\(RET)'\nwait 3000000\n"
                      "key_output 'RUN\"UMS:PROG\"\\(RET)'\nwait 3000000\n"
                      "key_output 'SAVE\"SD:OUT\"\\(RET)'\nwait 3000000\n"));
   EXPECT_EQ(42, m.machine->GetMem()->Get(0x4000)) << "RUN from the card image";
   EXPECT_EQ(7, m.machine->GetMem()->Get(0x4001)) << "RUN from the key image (a long name in lower case)";
   const std::string saved = ReadImageFile(sd, "OUT.BAS");
   ASSERT_GT(saved.size(), 128u) << "SAVE into the FAT of the image";
   EXPECT_EQ(std::string("OUT     BAS"), saved.substr(1, 11));
}

// ---------------------------------------------------------------------------------------------------------------------
// USB mouse in the USB port : the transactions of the CH376 (DS2 §1, §2) and the HID mouse (UsbMouse.h)

namespace
{
constexpr unsigned char kIn1 = 0x19;    // IN, endpoint 1
constexpr unsigned char kIn0 = 0x09;    // IN, endpoint 0
constexpr unsigned char kOut0 = 0x01;
constexpr unsigned char kSetup = 0x0D;

using Bytes = std::vector<unsigned char>;

void HostData(Driver& drive, const Bytes& data)
{
   drive.Cmd(Ch376::CMD_WR_HOST_DATA);
   drive.Data({ static_cast<unsigned char>(data.size()) });
   for (unsigned char b : data) drive.Data({ b });
}

unsigned char UsbToken(Driver& drive, unsigned char sync, unsigned char attribute)
{
   drive.Cmd(Ch376::CMD_ISSUE_TKN_X);
   drive.Data({ sync, attribute });
   return drive.Wait();
}

void SetMode(Driver& drive, unsigned char mode)
{
   drive.Cmd(Ch376::CMD_SET_USB_MODE);
   drive.Data({ mode });
   EXPECT_EQ(Ch376::CMD_RET_SUCCESS, drive.Read());
}

// A control read through ISSUE_TKN_X (DS2 §2.2) : SETUP, IN DATA1 / DATA0... until a short packet, empty OUT DATA1
Bytes ControlRead(Driver& drive, const Bytes& setup)
{
   HostData(drive, setup);
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, UsbToken(drive, 0x00, kSetup));
   Bytes data;
   unsigned char sync = 0x80;
   while (true)
   {
      EXPECT_EQ(Ch376::USB_INT_SUCCESS, UsbToken(drive, sync, kIn0));
      const Bytes packet = drive.UsbData();
      data.insert(data.end(), packet.begin(), packet.end());
      sync ^= 0x80;
      if (packet.size() < 8) break;
   }
   HostData(drive, {});
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, UsbToken(drive, 0x40, kOut0));
   return data;
}

// A control request without data : SETUP, empty IN DATA1
unsigned char ControlNoData(Driver& drive, const Bytes& setup)
{
   HostData(drive, setup);
   const unsigned char status = UsbToken(drive, 0x00, kSetup);
   if (status != Ch376::USB_INT_SUCCESS) return status;
   return UsbToken(drive, 0x80, kIn0);
}
}  // namespace

TEST(Albireo, UsbMouseWithTheBasicDriverOfTheManual)
{
   // The driver of the Albireo programmer's manual (PulkoMandy), port by port
   Albireo card;
   card.PowerOn();
   ASSERT_TRUE(card.SetSetting("UsbPort", "Mouse"));
   EXPECT_EQ("Mouse", card.GetSetting("UsbPort"));
   UsbMouse& mouse = card.Mouse();
   auto out = [&](unsigned short port, unsigned char value) { card.IoWrite(port, value); };
   auto in = [&](unsigned short port) { unsigned char v = 0; card.IoRead(port, v); return v; };
   auto wait = [&]() {
      for (int us = 0; us < 200000 && (in(0xFE81) & Ch376::kStatusIntHigh); us++) card.Chip().Tick1us();
      out(0xFE81, Ch376::CMD_GET_STATUS);
      return in(0xFE80);
   };
   out(0xFE81, Ch376::CMD_RESET_ALL);
   for (int us = 0; us < 2000; us++) card.Chip().Tick1us();
   out(0xFE81, Ch376::CMD_CHECK_EXIST);
   out(0xFE80, 0x55);
   EXPECT_EQ(0xAA, in(0xFE80));
   for (int i = 0; i < 2; i++)
   {
      out(0xFE81, Ch376::CMD_SET_USB_MODE);
      out(0xFE80, 0x07);
      EXPECT_EQ(Ch376::CMD_RET_SUCCESS, in(0xFE80));
   }
   out(0xFE81, Ch376::CMD_WRITE_VAR8);   // the "low speed" poke of the manual
   out(0xFE80, 0x17);
   out(0xFE80, 0xD8);
   out(0xFE81, Ch376::CMD_SET_ADDRESS);
   out(0xFE80, 0x01);
   in(0xFE80);
   out(0xFE81, Ch376::CMD_SET_USB_ADDR);
   out(0xFE80, 0x01);
   out(0xFE81, Ch376::CMD_SET_CONFIG);
   out(0xFE80, 0x01);
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, wait());
   EXPECT_EQ(1, mouse.Address());
   EXPECT_EQ(1, mouse.Configuration());

   // SET_PROTOCOL boot, its SETUP only
   out(0xFE81, Ch376::CMD_WR_HOST_DATA);
   for (unsigned char b : { 0x08, 0x21, 0x0B, 0, 0, 0, 0, 0, 0 }) out(0xFE80, b);
   out(0xFE81, Ch376::CMD_ISSUE_TKN_X);
   out(0xFE80, 0x80);
   out(0xFE80, kSetup);
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, wait());
   EXPECT_TRUE(mouse.BootProtocol());

   unsigned char token = 0;
   auto read_mouse = [&]() {
      out(0xFE81, Ch376::CMD_ISSUE_TKN_X);
      out(0xFE80, token);
      out(0xFE80, kIn1);
      token ^= 0x80;
   };
   auto report = [&]() {
      out(0xFE81, Ch376::CMD_RD_USB_DATA0);
      Bytes data(in(0xFE80));
      for (auto& b : data) b = in(0xFE80);
      return data;
   };
   // Nothing moved : the mouse answers NAK, the CH376 tries again (SET_RETRY 8FH) without an interrupt
   read_mouse();
   for (int us = 0; us < 50000; us++) card.Chip().Tick1us();
   EXPECT_TRUE(card.Chip().RetryingNak());
   EXPECT_NE(0, in(0xFE81) & Ch376::kStatusIntHigh);
   mouse.HostMove(5, -3);
   mouse.HostButtons(IHostMouse::kLeftButton);
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, wait()) << "the next frame";
   EXPECT_EQ((Bytes{ 0x01, 0x05, 0xFD }), report()) << "boot report : buttons, X, Y";

   // More than a report carries : the rest in the next one
   mouse.HostMove(200, 0);
   read_mouse();
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, wait());
   EXPECT_EQ((Bytes{ 0x01, 127, 0 }), report());
   read_mouse();
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, wait());
   EXPECT_EQ((Bytes{ 0x01, 73, 0 }), report());
   // A toggle the driver did not follow : the packet is DATA1, DATA0 was expected
   mouse.HostButtons(0);
   token = 0x00;
   read_mouse();
   EXPECT_EQ(0x2B, wait()) << "bit 4 low and the PID DATA1";
   EXPECT_EQ((Bytes{ 0x00, 0, 0 }), report());
}

TEST(Ch376, NakRetriesAsSetRetrySays)
{
   UsbMouse mouse;
   Ch376 chip;
   chip.SetUsbDevice(&mouse);
   Driver drive(chip);
   SetMode(drive, 0x07);
   SetMode(drive, 0x06);
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_AUTO_SETUP));
   EXPECT_EQ(1, mouse.Address());
   EXPECT_EQ(1, chip.UsbAddress()) << "AUTO_SETUP addresses the device";
   EXPECT_EQ(1, mouse.Configuration());

   // Bit 7 low : the NAK is the status
   drive.Cmd(Ch376::CMD_WRITE_VAR8);
   drive.Data({ 0x25, 0x0F });
   drive.Cmd(Ch376::CMD_READ_VAR8);
   drive.Data({ 0x25 });
   EXPECT_EQ(0x0F, drive.Read());
   EXPECT_EQ(Ch376::USB_INT_FAIL_NAK, UsbToken(drive, 0x00, kIn1));

   // 11b : about 3 seconds of retries, then the NAK
   drive.Cmd(Ch376::CMD_WRITE_VAR8);
   drive.Data({ 0x25, 0xCF });
   drive.Cmd(Ch376::CMD_ISSUE_TKN_X);
   drive.Data({ 0x00, kIn1 });
   int us = 0;
   while (us < 4000000 && (chip.ReadStatus() & Ch376::kStatusIntHigh))
   {
      chip.Tick1us();
      us++;
   }
   EXPECT_GE(us, 2990000);
   EXPECT_LE(us, 3010000);
   drive.Cmd(Ch376::CMD_GET_STATUS);
   EXPECT_EQ(Ch376::USB_INT_FAIL_NAK, drive.Read());

   // 10b (8FH, the default) : for ever ; ABORT_NAK ends it without an interrupt
   drive.Cmd(Ch376::CMD_WRITE_VAR8);
   drive.Data({ 0x25, 0x8F });
   drive.Cmd(Ch376::CMD_ISSUE_TKN_X);
   drive.Data({ 0x00, kIn1 });
   for (int i = 0; i < 5000000; i++) chip.Tick1us();
   EXPECT_TRUE(chip.RetryingNak());
   drive.Cmd(Ch376::CMD_ABORT_NAK);
   EXPECT_FALSE(chip.RetryingNak());
   mouse.HostMove(1, 0);
   for (int i = 0; i < 5000; i++) chip.Tick1us();
   EXPECT_NE(0, chip.ReadStatus() & Ch376::kStatusIntHigh);

   // To another address : nobody answers ; endpoint 2 does not exist : STALL
   drive.Cmd(Ch376::CMD_SET_USB_ADDR);
   drive.Data({ 0x05 });
   EXPECT_EQ(Ch376::USB_INT_FAIL_TIMEOUT, UsbToken(drive, 0x00, kIn1));
   drive.Cmd(Ch376::CMD_SET_USB_ADDR);
   drive.Data({ 0x01 });
   EXPECT_EQ(Ch376::USB_INT_FAIL_STALL, UsbToken(drive, 0x00, 0x29));
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, UsbToken(drive, 0x00, kIn1)) << "the movement waiting";

   // Unplugged : USB_INT_DISCONNECT, raised at once in an enabled host mode
   chip.SetUsbDevice(nullptr);
   EXPECT_TRUE(chip.IntActive());
   EXPECT_EQ(Ch376::USB_INT_DISCONNECT, drive.Wait());
   EXPECT_EQ(Ch376::USB_INT_DISCONNECT, UsbToken(drive, 0x00, kIn1));
}

TEST(Ch376, ControlTransfersOfTheFirmwareAndOfTheDriver)
{
   UsbMouse mouse;
   Ch376 chip;
   TempFolder folder("sugarbox_albireo_usb_key");
   chip.SetMedium(Ch376::kUsb, folder.Storage());
   Driver drive(chip);
   SetMode(drive, 0x05);
   // A key : its files ; its bus protocol is not modelled
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_DISK_MOUNT));
   EXPECT_EQ(Ch376::USB_INT_FAIL_TIMEOUT, UsbToken(drive, 0x00, kIn0));

   chip.SetUsbDevice(&mouse);
   EXPECT_EQ(Ch376::USB_INT_CONNECT, drive.Wait());
   drive.Cmd(Ch376::CMD_TEST_CONNECT);
   EXPECT_EQ(Ch376::USB_INT_CONNECT, drive.Read());
   drive.Cmd(Ch376::CMD_READ_VAR8);
   drive.Data({ 0x07 });
   EXPECT_EQ(0x10, drive.Read()) << "GET_DEV_RATE : low speed";
   EXPECT_EQ(Ch376::USB_INT_DISK_ERR, drive.Run(Ch376::CMD_DISK_MOUNT)) << "not a mass storage";
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_DISK_CONNECT));

   // GET_DESCR : device, configuration
   drive.Cmd(Ch376::CMD_GET_DESCR);
   drive.Data({ 0x01 });
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Wait());
   const Bytes device = drive.UsbData();
   ASSERT_EQ(18u, device.size());
   EXPECT_EQ(0x01, device[1]);
   EXPECT_EQ(8, device[7]) << "bMaxPacketSize0";
   drive.Cmd(Ch376::CMD_GET_DESCR);
   drive.Data({ 0x02 });
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Wait());
   const Bytes config = drive.UsbData();
   ASSERT_EQ(34u, config.size());
   EXPECT_EQ((Bytes{ 0x09, 0x04, 0x00, 0x00, 0x01, 0x03, 0x01, 0x02, 0x00 }), Bytes(config.begin() + 9, config.begin() + 18))
      << "HID, boot, mouse";
   EXPECT_EQ((Bytes{ 0x07, 0x05, 0x81, 0x03, 0x04, 0x00, 0x0A }), Bytes(config.begin() + 27, config.end()));

   // SET_ADDRESS waits for its status stage ; SET_CONFIG of a configuration that does not exist : STALL
   drive.Cmd(Ch376::CMD_SET_ADDRESS);
   drive.Data({ 0x22 });
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Wait());
   EXPECT_EQ(0x22, mouse.Address());
   drive.Cmd(Ch376::CMD_TEST_CONNECT);
   EXPECT_EQ(Ch376::USB_INT_USB_READY, drive.Read());
   drive.Cmd(Ch376::CMD_SET_USB_ADDR);
   drive.Data({ 0x22 });
   drive.Cmd(Ch376::CMD_SET_CONFIG);
   drive.Data({ 0x02 });
   EXPECT_EQ(Ch376::USB_INT_FAIL_STALL, drive.Wait());
   EXPECT_EQ(Ch376::USB_INT_FAIL_STALL, UsbToken(drive, 0x00, kIn1)) << "not configured";
   drive.Cmd(Ch376::CMD_SET_CONFIG);
   drive.Data({ 0x01 });
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Wait());

   // The report descriptor by hand : 52 bytes, in 7 packets
   const Bytes report = ControlRead(drive, { 0x81, 0x06, 0x00, 0x22, 0x00, 0x00, 0x34, 0x00 });
   ASSERT_EQ(52u, report.size());
   EXPECT_EQ((Bytes{ 0x05, 0x01, 0x09, 0x02 }), Bytes(report.begin(), report.begin() + 4)) << "a mouse";
   EXPECT_EQ((Bytes{ 0x01 }), ControlRead(drive, { 0xA1, 0x03, 0, 0, 0, 0, 1, 0 })) << "report protocol after reset";
   EXPECT_EQ(Ch376::USB_INT_FAIL_STALL, ControlNoData(drive, { 0x21, 0x09, 0x00, 0x02, 0, 0, 0, 0 }))
      << "no output report";
   EXPECT_EQ(Ch376::USB_INT_FAIL_STALL, UsbToken(drive, 0x80, kIn0)) << "stalled until the next SETUP";

   // Report protocol : buttons, X, Y, wheel ; SET_IDLE 100 ms : the report comes again without a change
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, ControlNoData(drive, { 0x21, 0x0A, 0x00, 25, 0, 0, 0, 0 }));
   EXPECT_EQ(25, mouse.IdleRate());
   mouse.HostMove(-2, 7);
   mouse.HostWheel(1);
   mouse.HostButtons(IHostMouse::kRightButton | IHostMouse::kMiddleButton);
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, UsbToken(drive, 0x00, kIn1));
   EXPECT_EQ((Bytes{ 0x06, 0xFE, 7, 1 }), drive.UsbData());
   drive.Cmd(Ch376::CMD_ISSUE_TKN_X);
   drive.Data({ 0x80, kIn1 });
   int us = 0;
   while (us < 200000 && (chip.ReadStatus() & Ch376::kStatusIntHigh))
   {
      chip.Tick1us();
      us++;
   }
   EXPECT_GE(us, 98000);
   EXPECT_LE(us, 102000);
   drive.Cmd(Ch376::CMD_GET_STATUS);
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Read());
   EXPECT_EQ((Bytes{ 0x06, 0, 0, 0 }), drive.UsbData());

   // CLR_STALL : the endpoint starts again at DATA0
   drive.Cmd(Ch376::CMD_CLR_STALL);
   drive.Data({ 0x81 });
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Wait());
   mouse.HostButtons(0);
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, UsbToken(drive, 0x00, kIn1));

   // The mouse out of the port : the key is back
   chip.SetUsbDevice(nullptr);
   EXPECT_EQ(Ch376::USB_INT_CONNECT, drive.Wait());
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_DISK_MOUNT));
}

TEST(Albireo, UsbMouseSettingAndSavedState)
{
   TempFolder folder("sugarbox_albireo_mouse_state");
   Albireo card;
   card.PowerOn();
   ASSERT_TRUE(card.SetStorageSetting("UsbKey", folder.Path().u8string(), folder.Storage()));
   EXPECT_EQ(nullptr, card.PluggedMouse());
   ASSERT_TRUE(card.SetSetting("UsbPort", "Mouse"));
   EXPECT_EQ(&card.Mouse(), card.PluggedMouse());
   EXPECT_EQ("not used : the mouse is in the USB port", card.SettingNote("UsbKey"));
   EXPECT_FALSE(card.SetSetting("UsbPort", "Keyboard"));

   // Saved while the CH376 retries an IN after a NAK, the second report due (DATA1)
   Driver drive(card.Chip());
   SetMode(drive, 0x06);
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive.Run(Ch376::CMD_AUTO_SETUP));
   card.Mouse().HostMove(1, 1);
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, UsbToken(drive, 0x00, kIn1));
   drive.Cmd(Ch376::CMD_ISSUE_TKN_X);
   drive.Data({ 0x80, kIn1 });
   for (int i = 0; i < 3000; i++) card.Chip().Tick1us();
   ASSERT_TRUE(card.Chip().RetryingNak());
   std::vector<unsigned char> state;
   card.SaveState(state);

   Albireo other;
   other.PowerOn();
   ASSERT_TRUE(other.SetSetting("UsbPort", "Mouse"));
   ASSERT_TRUE(other.LoadState(state.data(), state.size()));
   EXPECT_TRUE(other.Chip().RetryingNak());
   EXPECT_EQ(1, other.Mouse().Address());
   EXPECT_EQ(1, other.Mouse().Configuration());
   other.Mouse().HostMove(0, -4);
   Driver drive2(other.Chip());
   EXPECT_EQ(Ch376::USB_INT_SUCCESS, drive2.Wait()) << "DATA1 as expected";
   EXPECT_EQ((Bytes{ 0x00, 0, 0xFC, 0 }), drive2.UsbData());

   // In a card with its key in the port, the mouse state is left : the retries stop
   Albireo keyed;
   keyed.PowerOn();
   ASSERT_TRUE(keyed.LoadState(state.data(), state.size()));
   EXPECT_FALSE(keyed.Chip().RetryingNak());

   ASSERT_TRUE(card.SetSetting("UsbPort", "Storage"));
   EXPECT_EQ(nullptr, card.PluggedMouse());
   EXPECT_EQ("", card.SettingNote("UsbKey"));
}
