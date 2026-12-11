#include "gtest/gtest.h"

#include "FatImageStorage.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/wait.h>
#endif

// FatImageStorage : the files of the FAT of a raw image (FAT12 / FAT16 / FAT32, Microsoft FATGEN 1.03), read and
// written as the firmware of the CH376 or of the M4 Board does on a real medium.

namespace fs = std::filesystem;

namespace
{
class TempImage
{
public:
   explicit TempImage(const char* name) : path_(fs::temp_directory_path() / name)
   {
      std::error_code error;
      fs::remove(path_, error);
   }
   ~TempImage()
   {
      std::error_code error;
      fs::remove(path_, error);
   }
   std::string Path() const { return path_.u8string(); }
   std::vector<unsigned char> Bytes() const
   {
      std::ifstream stream(path_, std::ios::binary);
      std::vector<unsigned char> bytes(static_cast<size_t>(fs::file_size(path_)));
      stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
      return bytes;
   }

private:
   fs::path path_;
};

void Put16(std::vector<unsigned char>& d, size_t at, unsigned int v) { d[at] = v & 0xFF; d[at + 1] = (v >> 8) & 0xFF; }
void Put32(std::vector<unsigned char>& d, size_t at, uint32_t v) { for (int i = 0; i < 4; i++) d[at + i] = (v >> (8 * i)) & 0xFF; }

unsigned char Checksum(const char* short_name)
{
   unsigned char sum = 0;
   for (int i = 0; i < 11; i++) sum = static_cast<unsigned char>(((sum & 1) << 7) + (sum >> 1) + static_cast<unsigned char>(short_name[i]));
   return sum;
}

std::string Pattern(size_t size, int seed)
{
   std::string s(size, '\0');
   for (size_t i = 0; i < size; i++) s[i] = static_cast<char>((i * 7 + seed) & 0xFF);
   return s;
}

bool WriteFile(IHostStorage& storage, const std::string& path, const std::string& content)
{
   const IHostStorage::Handle handle = storage.Open(path, IHostStorage::OpenMode::Create);
   if (handle == IHostStorage::kNoHandle) return false;
   const bool ok = storage.Write(handle, reinterpret_cast<const unsigned char*>(content.data()), static_cast<int>(content.size()))
                   == static_cast<int>(content.size());
   return storage.Close(handle) && ok;
}

std::string ReadFile(IHostStorage& storage, const std::string& path)
{
   const IHostStorage::Handle handle = storage.Open(path, IHostStorage::OpenMode::Read);
   if (handle == IHostStorage::kNoHandle) return "<none>";
   std::string content(static_cast<size_t>(storage.Size(handle)), '\0');
   const int read = storage.Read(handle, reinterpret_cast<unsigned char*>(&content[0]), static_cast<int>(content.size()));
   storage.Close(handle);
   if (read != static_cast<int>(content.size())) return "<short>";
   return content;
}

std::vector<std::string> Names(IHostStorage& storage, const std::string& dir)
{
   std::vector<IHostStorage::Entry> entries;
   std::vector<std::string> names;
   if (!storage.List(dir, entries)) return { "<none>" };
   for (const auto& e : entries) names.push_back(e.name);
   return names;
}
}  // namespace

// An image made byte by byte here (not by FatImageStorage::Create) : FAT12 on the whole image, 1 sector per cluster
TEST(FatImageStorage, ReadsAFat12ImageBuiltByHand)
{
   // 2880 sectors (a 1.44 MB floppy) : 1 reserved, 2 FAT of 9 sectors, 224 root entries (14 sectors), data at 33
   std::vector<unsigned char> d(2880 * 512, 0);
   d[0] = 0xEB; d[1] = 0x3C; d[2] = 0x90;
   Put16(d, 11, 512); d[13] = 1; Put16(d, 14, 1); d[16] = 2; Put16(d, 17, 224); Put16(d, 19, 2880); d[21] = 0xF0;
   Put16(d, 22, 9);
   d[510] = 0x55; d[511] = 0xAA;
   // FAT : HELLO.TXT in clusters 2 -> 3, LONGNA~1.TXT in 4, DIR in 5 ; 12-bit entries
   const unsigned int fat[] = { 0xFF0, 0xFFF, 3, 0xFFF, 0xFFF, 0xFFF };
   for (int copy = 0; copy < 2; copy++)
      for (unsigned int c = 0; c < 6; c++)
      {
         const size_t at = 512 + copy * 9 * 512 + c + c / 2;
         if (c & 1) { d[at] = static_cast<unsigned char>((d[at] & 0x0F) | ((fat[c] & 0x0F) << 4)); d[at + 1] = static_cast<unsigned char>(fat[c] >> 4); }
         else { d[at] = static_cast<unsigned char>(fat[c] & 0xFF); d[at + 1] = static_cast<unsigned char>((d[at + 1] & 0xF0) | (fat[c] >> 8)); }
      }
   const size_t root = 19 * 512, data = 33 * 512;
   // Volume label, HELLO.TXT (600 bytes, read only), "Long name.txt" (its long entry, then LONGNA~1TXT), DIR
   memcpy(&d[root], "MYKEY      ", 11); d[root + 11] = 0x08;
   memcpy(&d[root + 32], "HELLO   TXT", 11); d[root + 32 + 11] = 0x21; Put16(d, root + 32 + 26, 2); Put32(d, root + 32 + 28, 600);
   Put16(d, root + 32 + 24, ((2024 - 1980) << 9) | (5 << 5) | 17); Put16(d, root + 32 + 22, (13 << 11) | (30 << 5));
   const size_t lfn = root + 64;
   const char16_t long_name[] = u"Long name.txt";
   d[lfn] = 0x41; d[lfn + 11] = 0x0F; d[lfn + 13] = Checksum("LONGNA~1TXT");
   const int offsets[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
   for (int i = 0; i < 13; i++) Put16(d, lfn + offsets[i], long_name[i]);
   memcpy(&d[root + 96], "LONGNA~1TXT", 11); d[root + 96 + 11] = 0x20; Put16(d, root + 96 + 26, 4); Put32(d, root + 96 + 28, 5);
   memcpy(&d[root + 128], "DIR        ", 11); d[root + 128 + 11] = 0x10; Put16(d, root + 128 + 26, 5);
   // A deleted entry : not seen
   memcpy(&d[root + 160], "\xE5" "ONE    TXT", 11); d[root + 160 + 11] = 0x20;
   // Contents ; DIR : ".", "..", A.BIN (empty)
   for (int i = 0; i < 600; i++) d[data + i] = static_cast<unsigned char>('a' + i % 26);
   memcpy(&d[data + 2 * 512], "hello", 5);
   const size_t dir = data + 3 * 512;
   memcpy(&d[dir], ".          ", 11); d[dir + 11] = 0x10; Put16(d, dir + 26, 5);
   memcpy(&d[dir + 32], "..         ", 11); d[dir + 32 + 11] = 0x10;
   memcpy(&d[dir + 64], "A       BIN", 11); d[dir + 64 + 11] = 0x20;

   TempImage image("sugarbox_fat12_hand.img");
   std::ofstream(image.Path(), std::ios::binary).write(reinterpret_cast<const char*>(d.data()), static_cast<std::streamsize>(d.size()));
   FatImageStorage storage(image.Path());
   ASSERT_TRUE(storage.IsValid());
   ASSERT_TRUE(storage.HasFiles());
   EXPECT_TRUE(storage.HasSectors());
   EXPECT_EQ(12, storage.FatType());

   std::vector<IHostStorage::Entry> entries;
   ASSERT_TRUE(storage.List("", entries));
   ASSERT_EQ(3u, entries.size()) << "no volume label, no deleted entry";
   EXPECT_EQ("HELLO.TXT", entries[0].name);
   EXPECT_EQ("HELLO   TXT", entries[0].short_name);
   EXPECT_TRUE(entries[0].read_only);
   EXPECT_EQ(600u, entries[0].size);
   EXPECT_EQ("Long name.txt", entries[1].name) << "the long name";
   EXPECT_EQ("LONGNA~1TXT", entries[1].short_name);
   EXPECT_TRUE(entries[2].directory);
   EXPECT_EQ(std::vector<std::string>({ "A.BIN" }), Names(storage, "dir")) << "\".\" and \"..\" not listed, any case";

   std::string expected(600, '\0');
   for (int i = 0; i < 600; i++) expected[i] = static_cast<char>('a' + i % 26);
   EXPECT_EQ(expected, ReadFile(storage, "/hello.txt")) << "across the two clusters of its chain";
   EXPECT_EQ("hello", ReadFile(storage, "LONG NAME.TXT"));
   EXPECT_EQ("hello", ReadFile(storage, "longna~1.txt")) << "by its short name too";
   EXPECT_EQ("<none>", ReadFile(storage, "ONE.TXT"));
   EXPECT_EQ(IHostStorage::kNoHandle, storage.Open("HELLO.TXT", IHostStorage::OpenMode::ReadWrite)) << "read only";

   // Sectors of a file on the medium
   const IHostStorage::Handle handle = storage.Open("HELLO.TXT", IHostStorage::OpenMode::Read);
   uint64_t lba = 0;
   unsigned int contiguous = 0;
   ASSERT_TRUE(storage.FileExtent(handle, 0, lba, contiguous));
   EXPECT_EQ(33u, lba);
   EXPECT_EQ(2u, contiguous) << "clusters 2 and 3 follow each other";
   ASSERT_TRUE(storage.FileExtent(handle, 1, lba, contiguous));
   EXPECT_EQ(34u, lba);
   EXPECT_FALSE(storage.FileExtent(handle, 2, lba, contiguous)) << "past its chain";
   storage.Close(handle);
   EXPECT_EQ(2847u * 512, storage.TotalSpace());
   EXPECT_EQ((2847u - 4) * 512, storage.FreeSpace());
}

// Writes on the three types, read back by a new instance (the image itself)
class FatImageWrite : public ::testing::TestWithParam<int>
{
};

TEST_P(FatImageWrite, FilesDirectoriesAndTheFat)
{
   const int type = GetParam();
   TempImage image(("sugarbox_fat" + std::to_string(type) + ".img").c_str());
   const uint64_t size = type == 12 ? 2ull << 20 : type == 16 ? 32ull << 20 : 40ull << 20;
   ASSERT_TRUE(FatImageStorage::Create(image.Path(), size, type != 12, type));
   const uint64_t free_at_start = FatImageStorage(image.Path()).FreeSpace();
   {
      FatImageStorage storage(image.Path());
      ASSERT_EQ(type, storage.FatType());
      EXPECT_EQ(std::vector<std::string>(), Names(storage, ""));
      ASSERT_TRUE(WriteFile(storage, "README.TXT", Pattern(3000, 1)));
      ASSERT_TRUE(WriteFile(storage, "Un nom long.txt", "long"));
      ASSERT_TRUE(storage.MakeDirectory("SUB"));
      EXPECT_FALSE(storage.MakeDirectory("sub")) << "exists";
      // Enough entries for the directory to grow (16 entries a cluster of 512 bytes)
      for (int i = 0; i < 40; i++) ASSERT_TRUE(WriteFile(storage, "SUB/F" + std::to_string(i) + ".BIN", std::string(i, 'x')));
      ASSERT_TRUE(storage.Rename("README.TXT", "sub/Read2.txt"));
      ASSERT_TRUE(storage.Rename("SUB", "SUB2")) << "a directory";
      // Append and resize
      IHostStorage::Handle h = storage.Open("LOG.TXT", IHostStorage::OpenMode::Append);
      ASSERT_NE(IHostStorage::kNoHandle, h);
      storage.Write(h, reinterpret_cast<const unsigned char*>("abc"), 3);
      storage.Close(h);
      h = storage.Open("LOG.TXT", IHostStorage::OpenMode::Append);
      storage.Write(h, reinterpret_cast<const unsigned char*>("def"), 3);
      EXPECT_TRUE(storage.Resize(h, 2000));
      storage.Close(h);
      h = storage.Open("CUT.BIN", IHostStorage::OpenMode::Create);
      storage.Write(h, reinterpret_cast<const unsigned char*>(Pattern(5000, 3).data()), 5000);
      EXPECT_TRUE(storage.Resize(h, 700));
      storage.Close(h);
      EXPECT_TRUE(storage.SetFileReadOnly("CUT.BIN", true));
   }
   FatImageStorage storage(image.Path());
   // SUB2 takes the free entry README.TXT left (the first free one), LOG.TXT the one of SUB
   EXPECT_EQ(std::vector<std::string>({ "SUB2", "Un nom long.txt", "LOG.TXT", "CUT.BIN" }), Names(storage, "/"));
   EXPECT_EQ(Pattern(3000, 1), ReadFile(storage, "SUB2/READ2.TXT"));
   EXPECT_EQ("long", ReadFile(storage, "un nom long.TXT"));
   EXPECT_EQ(std::string(39, 'x'), ReadFile(storage, "sub2/f39.bin"));
   EXPECT_EQ(41u, Names(storage, "SUB2").size());
   EXPECT_EQ("abcdef" + std::string(1994, '\0'), ReadFile(storage, "LOG.TXT"));
   EXPECT_EQ(Pattern(700, 3), ReadFile(storage, "CUT.BIN"));
   IHostStorage::Entry entry;
   ASSERT_TRUE(storage.Stat("CUT.BIN", entry));
   EXPECT_TRUE(entry.read_only);
   std::vector<IHostStorage::Entry> entries;
   ASSERT_TRUE(storage.List("", entries));
   EXPECT_EQ("UNNOML~1TXT", entries[1].short_name) << "the short name of a long name";
   EXPECT_EQ("READ2   TXT", [&] {
      std::vector<IHostStorage::Entry> e;
      storage.List("SUB2", e);
      return e.back().short_name;
   }()) << "a valid 8.3 name in mixed case : its long name and the upper case short name";

   // The ".." of a moved directory
   ASSERT_TRUE(storage.MakeDirectory("SUB2/INNER"));
   ASSERT_TRUE(storage.Rename("SUB2/INNER", "INNER"));
   EXPECT_TRUE(storage.Stat("INNER", entry) && entry.directory);
   EXPECT_FALSE(storage.Rename("SUB2", "SUB2/X")) << "a directory into itself";

   // Removing everything gives the space back
   EXPECT_FALSE(storage.Remove("SUB2")) << "not empty";
   std::vector<IHostStorage::Entry> files;
   storage.List("SUB2", files);
   for (const auto& f : files) EXPECT_TRUE(storage.Remove("SUB2/" + f.name)) << f.name;
   EXPECT_TRUE(storage.Remove("SUB2"));
   EXPECT_TRUE(storage.Remove("INNER"));
   EXPECT_TRUE(storage.Remove("Un nom long.txt"));
   EXPECT_TRUE(storage.Remove("LOG.TXT"));
   EXPECT_TRUE(storage.Remove("CUT.BIN"));
   EXPECT_EQ(std::vector<std::string>(), Names(storage, ""));
   EXPECT_EQ(free_at_start, storage.FreeSpace());

   // The two FATs are the same
   const std::vector<unsigned char> bytes = image.Bytes();
   const size_t volume = type == 12 ? 0 : 2048 * 512;
   const unsigned int reserved = bytes[volume + 14] | (bytes[volume + 15] << 8);
   const uint32_t fat_size = type == 32 ? (bytes[volume + 36] | (bytes[volume + 37] << 8) | (bytes[volume + 38] << 16))
                                        : (bytes[volume + 22] | (bytes[volume + 23] << 8));
   const size_t fat1 = volume + reserved * 512, fat2 = fat1 + fat_size * 512;
   EXPECT_TRUE(std::equal(bytes.begin() + fat1, bytes.begin() + fat2, bytes.begin() + fat2));
}

INSTANTIATE_TEST_SUITE_P(Types, FatImageWrite, ::testing::Values(12, 16, 32));

TEST(FatImageStorage, ImageWithoutFatAndSectorWritesOfTheCpc)
{
   TempImage image("sugarbox_fat_none.img");
   std::ofstream(image.Path(), std::ios::binary) << std::string(64 * 512, 'z');
   {
      FatImageStorage storage(image.Path());
      ASSERT_TRUE(storage.IsValid());
      EXPECT_FALSE(storage.HasFiles()) << "sectors only";
      EXPECT_EQ(IHostStorage::kNoHandle, storage.Open("A", IHostStorage::OpenMode::Read));
   }
   // The CPC formats it by sectors (a driver of its own) : the files appear
   TempImage model("sugarbox_fat_model.img");
   ASSERT_TRUE(FatImageStorage::Create(model.Path(), 64 * 512, false, 12));
   {
      FatImageStorage source(model.Path());
      ASSERT_TRUE(WriteFile(source, "A.TXT", "from the cpc"));
   }
   const std::vector<unsigned char> bytes = model.Bytes();
   FatImageStorage storage(image.Path());
   ASSERT_TRUE(storage.WriteSectors(0, 64, bytes.data()));
   EXPECT_TRUE(storage.HasFiles());
   EXPECT_EQ("from the cpc", ReadFile(storage, "A.TXT"));
}

// ---------------------------------------------------------------------------------------------------------------------
// Cross check with dosfstools and mtools (skipped without them) : images made by mkfs.fat and filled by mtools read
// here, then written here and checked by fsck.fat and read back by mtools

#ifndef _WIN32
namespace
{
bool HasTools()
{
   return std::system("command -v mkfs.fat >/dev/null 2>&1 && command -v fsck.fat >/dev/null 2>&1 && "
                      "command -v mcopy >/dev/null 2>&1") == 0;
}

// Output and status of a shell command
int Shell(const std::string& command, std::string& output)
{
   output.clear();
   FILE* pipe = popen(("MTOOLS_SKIP_CHECK=1 " + command + " 2>&1").c_str(), "r");
   if (pipe == nullptr) return -1;
   char buffer[512];
   size_t n;
   while ((n = fread(buffer, 1, sizeof buffer, pipe)) > 0) output.append(buffer, n);
   const int status = pclose(pipe);
   return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

std::string HostFile(const std::string& name, const std::string& content)
{
   const std::string path = (fs::temp_directory_path() / name).u8string();
   std::ofstream(path, std::ios::binary) << content;
   return path;
}
}  // namespace

class FatCrossCheck : public ::testing::TestWithParam<int>
{
};

TEST_P(FatCrossCheck, WithMkfsFsckAndMtools)
{
   if (!HasTools()) GTEST_SKIP() << "dosfstools / mtools not installed";
   const int type = GetParam();
   TempImage image(("sugarbox_cross" + std::to_string(type) + ".img").c_str());
   const std::string size_kb = type == 12 ? "2048" : type == 16 ? "32768" : "40960";
   std::string out;
   ASSERT_EQ(0, Shell("mkfs.fat -C -F " + std::to_string(type) + " -s 1 '" + image.Path() + "' " + size_kb, out)) << out;
   const std::string img = "-i '" + image.Path() + "'";

   // Filled by mtools : a long name, a subdirectory, a fragmented file (a hole left by a removed one)
   const std::string a = HostFile("sugarbox_a.bin", Pattern(3000, 1)), b = HostFile("sugarbox_b.bin", Pattern(2000, 2));
   const std::string c = HostFile("sugarbox_c.bin", Pattern(9000, 3)), t = HostFile("sugarbox_t.txt", "mtools text");
   ASSERT_EQ(0, Shell("mcopy " + img + " '" + a + "' ::A.BIN && mcopy " + img + " '" + b + "' ::B.BIN && mdel " + img
                         + " ::A.BIN && mcopy " + img + " '" + c + "' ::FRAG.BIN && mmd " + img + " ::Sub && mcopy " + img
                         + " '" + t + "' '::Sub/A long text name.txt'",
                      out)) << out;
   {
      FatImageStorage storage(image.Path());
      ASSERT_EQ(type, storage.FatType());
      EXPECT_EQ(Pattern(2000, 2), ReadFile(storage, "B.BIN"));
      EXPECT_EQ(Pattern(9000, 3), ReadFile(storage, "FRAG.BIN")) << "a chain with a break";
      EXPECT_EQ("mtools text", ReadFile(storage, "SUB/a long text name.txt"));
      std::vector<IHostStorage::Entry> entries;
      ASSERT_TRUE(storage.List("Sub", entries));
      ASSERT_EQ(1u, entries.size());
      EXPECT_EQ("A long text name.txt", entries[0].name);
      EXPECT_EQ("ALONGT~1TXT", entries[0].short_name) << "the short name mtools gave";
      // FRAG.BIN : on FAT12 / FAT16 the 6 sectors of the hole of A.BIN, then a break (on FAT32 mtools starts from the
      // free cluster hint of FSInfo : one run)
      const IHostStorage::Handle h = storage.Open("FRAG.BIN", IHostStorage::OpenMode::Read);
      uint64_t lba = 0;
      unsigned int contiguous = 0;
      ASSERT_TRUE(storage.FileExtent(h, 0, lba, contiguous));
      EXPECT_EQ(type == 32 ? 18u : 6u, contiguous);
      storage.Close(h);

      // Written here
      ASSERT_TRUE(WriteFile(storage, "Written by Sugarbox.txt", Pattern(5000, 4)));
      ASSERT_TRUE(storage.MakeDirectory("NEWDIR"));
      for (int i = 0; i < 20; i++) ASSERT_TRUE(WriteFile(storage, "NEWDIR/File number " + std::to_string(i) + ".dat", std::string(100 * i, 'q')));
      ASSERT_TRUE(storage.Rename("B.BIN", "NEWDIR/Moved.bin"));
      ASSERT_TRUE(storage.Remove("FRAG.BIN"));
      ASSERT_TRUE(WriteFile(storage, "AFTER.BIN", Pattern(20000, 5))) << "into the clusters freed";
      IHostStorage::Handle w = storage.Open("AFTER.BIN", IHostStorage::OpenMode::ReadWrite);
      ASSERT_TRUE(storage.Resize(w, 1234));
      storage.Close(w);
   }
   // fsck.fat : no error, nothing to change (-n : read only)
   EXPECT_EQ(0, Shell("fsck.fat -n -v '" + image.Path() + "'", out)) << out;
   EXPECT_EQ(std::string::npos, out.find("differ")) << out;
   // mtools reads it back
   ASSERT_EQ(0, Shell("mtype " + img + " '::Written by Sugarbox.txt'", out)) << out;
   EXPECT_EQ(Pattern(5000, 4), out);
   ASSERT_EQ(0, Shell("mtype " + img + " '::NEWDIR/File number 19.dat'", out)) << out;
   EXPECT_EQ(std::string(1900, 'q'), out);
   ASSERT_EQ(0, Shell("mtype " + img + " ::NEWDIR/moved.bin", out)) << out;
   EXPECT_EQ(Pattern(2000, 2), out);
   ASSERT_EQ(0, Shell("mtype " + img + " ::AFTER.BIN", out)) << out;
   EXPECT_EQ(Pattern(1234, 5), out);
   EXPECT_NE(0, Shell("mtype " + img + " ::FRAG.BIN", out)) << "removed";
}

TEST_P(FatCrossCheck, ImagesMadeHereAreValid)
{
   if (!HasTools()) GTEST_SKIP() << "dosfstools / mtools not installed";
   const int type = GetParam();
   // A superfloppy for fsck.fat (a whole volume) ; the same with a partition read by mtools at its offset
   TempImage image(("sugarbox_made" + std::to_string(type) + ".img").c_str());
   TempImage parted(("sugarbox_made_p" + std::to_string(type) + ".img").c_str());
   const uint64_t size = type == 12 ? 2ull << 20 : type == 16 ? 32ull << 20 : 40ull << 20;
   ASSERT_TRUE(FatImageStorage::Create(image.Path(), size, false, type));
   ASSERT_TRUE(FatImageStorage::Create(parted.Path(), size, true, type));
   for (const TempImage* which : { &image, &parted })
   {
      FatImageStorage storage(which->Path());
      ASSERT_TRUE(WriteFile(storage, "README.TXT", "made here"));
      ASSERT_TRUE(storage.MakeDirectory("Long directory name"));
      ASSERT_TRUE(WriteFile(storage, "Long directory name/x.bin", Pattern(4000, 6)));
   }
   std::string out;
   EXPECT_EQ(0, Shell("fsck.fat -n -v '" + image.Path() + "'", out)) << out;
   EXPECT_NE(std::string::npos, out.find(std::to_string(type) + " bit entries")) << out;
   for (const std::string img : { "-i '" + image.Path() + "'", "-i '" + parted.Path() + "@@1M'" })
   {
      ASSERT_EQ(0, Shell("mtype " + img + " ::README.TXT", out)) << out;
      EXPECT_EQ("made here", out);
      ASSERT_EQ(0, Shell("mtype " + img + " '::Long directory name/x.bin'", out)) << out;
      EXPECT_EQ(Pattern(4000, 6), out);
   }
}

INSTANTIATE_TEST_SUITE_P(Types, FatCrossCheck, ::testing::Values(12, 16, 32));
#endif
