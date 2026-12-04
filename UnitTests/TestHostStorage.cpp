#include "gtest/gtest.h"

#include "TestUtils.h"
#include "HostStorage.h"
#include "Motherboard.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

// Storage of the host seen by a device (HostStorage.h) : a folder at the file level, an image at the sector level, and
// the Folder / Image settings the engine turns into a medium (docs/PERIPHERALS.md in SugarboxV2, "Host storage").

namespace fs = std::filesystem;

namespace
{

// A fresh folder in the temporary directory, removed with the object
class TempFolder
{
public:
   explicit TempFolder(const char* name) : path_(fs::temp_directory_path() / name)
   {
      fs::remove_all(path_);
      fs::create_directories(path_);
   }
   ~TempFolder() { std::error_code error; fs::remove_all(path_, error); }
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

private:
   fs::path path_;
};

std::string ReadAll(IHostStorage& storage, IHostStorage::Handle handle)
{
   std::string content;
   unsigned char buffer[7];
   int read = 0;
   while ((read = storage.Read(handle, buffer, sizeof buffer)) > 0)
      content.append(reinterpret_cast<char*>(buffer), read);
   return content;
}

// A device with a medium of each kind, as a card with an SD slot would be
class StorageCard : public IExpansionDevice
{
public:
   const char* Id() const override { return "storage_card"; }
   const char* Name() const override { return "Storage card"; }
   const char* Description() const override { return "test"; }
   int IoRanges(const IoRange** ranges) const override { *ranges = nullptr; return 0; }
   void PowerOn() override {}
   int Settings(const Setting** settings) const override
   {
      static const Setting kSettings[] = {
         { "Folder", "SD card (folder)", Setting::Type::Folder, "", "", 0, 0, nullptr, nullptr },
         { "Image", "SD card (image)", Setting::Type::Image, "", "", 0, 0, nullptr, "*.img" },
      };
      *settings = kSettings;
      return 2;
   }
   std::string GetSetting(const std::string& key) const override { return key == "Folder" ? folder_path_ : image_path_; }
   bool SetStorageSetting(const std::string& key, const std::string& path, std::unique_ptr<IHostStorage> storage) override
   {
      if (key == "Folder") { folder_path_ = path; folder_ = std::move(storage); return true; }
      if (key == "Image") { image_path_ = path; image_ = std::move(storage); return true; }
      return false;
   }
   std::string folder_path_, image_path_;
   std::unique_ptr<IHostStorage> folder_, image_;
};

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------
// Folder

TEST(HostFolderStorage, ListsAndFindsNamesWhateverTheCase)
{
   TempFolder temp("sugarbox_storage_list");
   temp.Write("README.txt", "hello");
   temp.Write("Games/Batman.dsk", "dsk");
   HostFolderStorage storage(temp.Path().u8string());
   ASSERT_TRUE(storage.IsValid());
   EXPECT_TRUE(storage.HasFiles());
   EXPECT_FALSE(storage.HasSectors());

   std::vector<IHostStorage::Entry> entries;
   ASSERT_TRUE(storage.List("", entries));
   ASSERT_EQ(2u, entries.size());
   EXPECT_EQ("Games", entries[0].name);
   EXPECT_TRUE(entries[0].directory);
   EXPECT_EQ("README.txt", entries[1].name);
   EXPECT_EQ(5u, entries[1].size);
   EXPECT_GT(entries[1].modified, 1600000000) << "seconds since 1970";
   ASSERT_TRUE(storage.List("/GAMES/", entries));
   ASSERT_EQ(1u, entries.size());
   EXPECT_EQ("Batman.dsk", entries[0].name);

   IHostStorage::Entry entry;
   EXPECT_TRUE(storage.Stat("games\\BATMAN.DSK", entry));
   EXPECT_EQ(3u, entry.size);
   EXPECT_FALSE(storage.Stat("games/robin.dsk", entry));
   EXPECT_FALSE(storage.List("readme.txt", entries)) << "not a directory";
}

TEST(HostFolderStorage, NothingOutsideTheFolder)
{
   TempFolder outside("sugarbox_storage_outside");
   outside.Write("secret.txt", "secret");
   TempFolder temp("sugarbox_storage_inside");
   temp.Write("a/b.txt", "b");
   HostFolderStorage storage(temp.Path().u8string());

   IHostStorage::Entry entry;
   EXPECT_FALSE(storage.Stat("../sugarbox_storage_outside/secret.txt", entry));
   EXPECT_FALSE(storage.Stat("a/../../sugarbox_storage_outside/secret.txt", entry));
   EXPECT_EQ(IHostStorage::kNoHandle, storage.Open("../sugarbox_storage_outside/secret.txt", IHostStorage::OpenMode::Read));
   EXPECT_EQ(IHostStorage::kNoHandle, storage.Open("../new.txt", IHostStorage::OpenMode::Create));
   EXPECT_FALSE(storage.MakeDirectory(".."));
   EXPECT_FALSE(storage.Remove("")) << "not the root";
   // An absolute path is a path of the medium
   EXPECT_FALSE(storage.Stat((outside.Path() / "secret.txt").u8string(), entry));
   EXPECT_TRUE(storage.Stat("/a/b.txt", entry));

   // A link that leaves the folder is neither listed nor followed (when the host lets us make one)
   std::error_code error;
   fs::create_directory_symlink(outside.Path(), temp.Path() / "link", error);
   if (!error)
   {
      std::vector<IHostStorage::Entry> entries;
      ASSERT_TRUE(storage.List("", entries));
      for (const auto& e : entries) EXPECT_NE("link", e.name);
      EXPECT_FALSE(storage.Stat("link/secret.txt", entry));
      EXPECT_EQ(IHostStorage::kNoHandle, storage.Open("link/secret.txt", IHostStorage::OpenMode::Read));
   }
}

TEST(HostFolderStorage, ReadWriteSeekAppend)
{
   TempFolder temp("sugarbox_storage_rw");
   temp.Write("DATA.BIN", "0123456789");
   HostFolderStorage storage(temp.Path().u8string());

   IHostStorage::Handle handle = storage.Open("data.bin", IHostStorage::OpenMode::Read);
   ASSERT_NE(IHostStorage::kNoHandle, handle);
   EXPECT_EQ(10u, storage.Size(handle));
   EXPECT_EQ("0123456789", ReadAll(storage, handle));
   EXPECT_TRUE(storage.Seek(handle, 4));
   unsigned char two[2];
   EXPECT_EQ(2, storage.Read(handle, two, 2));
   EXPECT_EQ('4', two[0]);
   EXPECT_EQ(6u, storage.Tell(handle));
   EXPECT_EQ(-1, storage.Write(handle, two, 2)) << "opened for reading";
   EXPECT_TRUE(storage.Close(handle));
   EXPECT_FALSE(storage.Close(handle));

   // Existing file : writes at the position, reads go on after them
   handle = storage.Open("DATA.BIN", IHostStorage::OpenMode::ReadWrite);
   ASSERT_TRUE(storage.Seek(handle, 2));
   const unsigned char ab[] = { 'A', 'B' };
   EXPECT_EQ(2, storage.Write(handle, ab, 2));
   EXPECT_EQ(1, storage.Read(handle, two, 1));
   EXPECT_EQ('4', two[0]);
   storage.Close(handle);
   EXPECT_EQ("01AB456789", temp.Content("DATA.BIN"));

   // New file, emptied file, append
   handle = storage.Open("NEW.TXT", IHostStorage::OpenMode::Create);
   ASSERT_NE(IHostStorage::kNoHandle, handle);
   EXPECT_EQ(3, storage.Write(handle, reinterpret_cast<const unsigned char*>("abc"), 3));
   storage.Close(handle);
   handle = storage.Open("new.txt", IHostStorage::OpenMode::Append);
   EXPECT_EQ(2, storage.Write(handle, reinterpret_cast<const unsigned char*>("de"), 2));
   storage.Close(handle);
   EXPECT_EQ("abcde", temp.Content("NEW.TXT")) << "the existing name is kept, whatever the case asked";
   handle = storage.Open("new.txt", IHostStorage::OpenMode::Create);
   storage.Close(handle);
   EXPECT_EQ("", temp.Content("NEW.TXT"));
   EXPECT_EQ(IHostStorage::kNoHandle, storage.Open("missing.txt", IHostStorage::OpenMode::Read));
   EXPECT_EQ(IHostStorage::kNoHandle, storage.Open("nodir/new.txt", IHostStorage::OpenMode::Create));
}

TEST(HostFolderStorage, DirectoriesRenameRemoveAndReadOnly)
{
   TempFolder temp("sugarbox_storage_dirs");
   temp.Write("old.txt", "x");
   HostFolderStorage storage(temp.Path().u8string());
   EXPECT_TRUE(storage.MakeDirectory("SUB"));
   EXPECT_FALSE(storage.MakeDirectory("sub")) << "exists";
   EXPECT_TRUE(storage.Rename("OLD.TXT", "sub/new.txt"));
   EXPECT_EQ("x", temp.Content("SUB/new.txt"));
   temp.Write("other.txt", "y");
   EXPECT_FALSE(storage.Rename("other.txt", "SUB/NEW.TXT")) << "an existing file is not replaced";
   EXPECT_FALSE(storage.Remove("sub")) << "not empty";
   EXPECT_TRUE(storage.Remove("sub/new.txt"));
   EXPECT_TRUE(storage.Remove("sub"));
   EXPECT_GT(storage.TotalSpace(), 0u);

   storage.SetReadOnly(true);
   EXPECT_EQ(IHostStorage::kNoHandle, storage.Open("other.txt", IHostStorage::OpenMode::ReadWrite));
   EXPECT_EQ(IHostStorage::kNoHandle, storage.Open("x.txt", IHostStorage::OpenMode::Create));
   EXPECT_FALSE(storage.MakeDirectory("d"));
   EXPECT_FALSE(storage.Remove("other.txt"));
   EXPECT_FALSE(storage.Rename("other.txt", "z.txt"));
   IHostStorage::Handle handle = storage.Open("other.txt", IHostStorage::OpenMode::Read);
   EXPECT_NE(IHostStorage::kNoHandle, handle);
   storage.CloseAll();
   EXPECT_FALSE(storage.Close(handle));
}

TEST(HostFolderStorage, OpenFilesAreLimited)
{
   TempFolder temp("sugarbox_storage_limit");
   temp.Write("f.txt", "f");
   HostFolderStorage storage(temp.Path().u8string());
   for (int i = 0; i < HostFolderStorage::kMaxOpenFiles; i++)
      EXPECT_EQ(i, storage.Open("f.txt", IHostStorage::OpenMode::Read));
   EXPECT_EQ(IHostStorage::kNoHandle, storage.Open("f.txt", IHostStorage::OpenMode::Read));
   storage.Close(3);
   EXPECT_EQ(3, storage.Open("f.txt", IHostStorage::OpenMode::Read)) << "the free handle is taken again";
   EXPECT_FALSE(HostFolderStorage((temp.Path() / "f.txt").u8string()).IsValid()) << "a file is not a folder";
}

// ---------------------------------------------------------------------------------------------------------------------
// Image

TEST(HostImageStorage, SectorsOfTheImage)
{
   TempFolder temp("sugarbox_storage_image");
   std::string image(4 * IHostStorage::kSectorSize + 100, '\0');   // the last partial sector is not part of the medium
   for (size_t i = 0; i < image.size(); i++) image[i] = static_cast<char>(i / IHostStorage::kSectorSize);
   temp.Write("sd.img", image);
   HostImageStorage storage((temp.Path() / "sd.img").u8string());
   ASSERT_TRUE(storage.IsValid());
   EXPECT_FALSE(storage.HasFiles());
   EXPECT_EQ(4u, storage.SectorCount());

   std::vector<unsigned char> sectors(2 * IHostStorage::kSectorSize);
   ASSERT_TRUE(storage.ReadSectors(2, 2, sectors.data()));
   EXPECT_EQ(2, sectors[0]);
   EXPECT_EQ(3, sectors[IHostStorage::kSectorSize]);
   EXPECT_FALSE(storage.ReadSectors(3, 2, sectors.data())) << "past the end";
   EXPECT_FALSE(storage.ReadSectors(4, 1, sectors.data()));

   std::fill(sectors.begin(), sectors.end(), 0xE5);
   ASSERT_TRUE(storage.WriteSectors(1, 1, sectors.data()));
   EXPECT_EQ(static_cast<char>(0xE5), temp.Content("sd.img")[IHostStorage::kSectorSize]);
   EXPECT_EQ(static_cast<char>(2), temp.Content("sd.img")[2 * IHostStorage::kSectorSize]);
   storage.SetReadOnly(true);
   EXPECT_FALSE(storage.WriteSectors(1, 1, sectors.data()));

   EXPECT_FALSE(HostImageStorage((temp.Path() / "missing.img").u8string()).IsValid());
   temp.Write("tiny.img", "abc");
   EXPECT_FALSE(HostImageStorage((temp.Path() / "tiny.img").u8string()).IsValid()) << "less than a sector";
}

// ---------------------------------------------------------------------------------------------------------------------
// Settings of a device

TEST(HostStorage, FolderAndImageSettingsGiveTheDeviceAMedium)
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
   Motherboard* board = machine->GetMotherboard();
   std::string error;
   ASSERT_TRUE(board->AddDefinedDevice(std::unique_ptr<IExpansionDevice>(new StorageCard()), error)) << error;
   StorageCard* card = static_cast<StorageCard*>(board->FindExpansionDevice("storage_card"));

   TempFolder temp("sugarbox_storage_settings");
   temp.Write("sd/HELLO.BAS", "10 PRINT");
   temp.Write("sd.img", std::string(1024, 'x'));

   ASSERT_TRUE(machine->SetDeviceSetting("storage_card", "Folder", (temp.Path() / "sd").u8string()));
   ASSERT_NE(nullptr, card->folder_);
   IHostStorage::Entry entry;
   EXPECT_TRUE(card->folder_->Stat("hello.bas", entry));
   ASSERT_TRUE(machine->SetDeviceSetting("storage_card", "Image", (temp.Path() / "sd.img").u8string()));
   ASSERT_NE(nullptr, card->image_);
   EXPECT_EQ(2u, card->image_->SectorCount());

   // A medium that cannot be opened removes the previous one ; "" removes it
   EXPECT_FALSE(machine->SetDeviceSetting("storage_card", "Folder", (temp.Path() / "missing").u8string()));
   EXPECT_EQ(nullptr, card->folder_);
   EXPECT_EQ("", card->GetSetting("Folder"));
   EXPECT_FALSE(machine->SetDeviceSetting("storage_card", "Image", (temp.Path() / "sd").u8string())) << "a folder is not an image";
   EXPECT_EQ(nullptr, card->image_);
   ASSERT_TRUE(machine->SetDeviceSetting("storage_card", "Folder", (temp.Path() / "sd").u8string()));
   EXPECT_TRUE(machine->SetDeviceSetting("storage_card", "Folder", ""));
   EXPECT_EQ(nullptr, card->folder_);

   // Relative : to the base directory of the emulator
   const fs::path base = fs::u8path(dirImp.GetBaseDirectory());
   const fs::path relative = "sugarbox_storage_relative";
   fs::create_directories(base / relative);
   EXPECT_TRUE(machine->SetDeviceSetting("storage_card", "Folder", relative.u8string()));
   EXPECT_NE(nullptr, card->folder_);
   EXPECT_EQ(relative.u8string(), card->GetSetting("Folder")) << "the setting keeps what the user gave";
   card->folder_.reset();
   fs::remove_all(base / relative);
   delete machine;
}
