
#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#define _CRT_NONSTDC_NO_DEPRECATE
#endif

#ifdef _WIN32
#include <filesystem>
namespace fs = std::filesystem;
#elif __MORPHOS__
// fs does not exist there

#elif __circle__
#include <filesystem>
// fs does not exist there
namespace fs = std::filesystem;
#else
// fs does not exist there
#include <filesystem>
// Only for C++17 !
namespace fs = std::filesystem;
#endif

#include <iostream>

#include "gtest/gtest.h"

#include "TestWorkspace.h"
#include "MediaContainer.h"
#include "DiskGen.h"
#include "FormatTypeRAW.h"

/////////////////////////////////////////////////////////////
/// Helper functions
bool TestMedia(const char* path_to_test)
{
   DiskGen disk_gen;
   DskTypeManager m_DiskTypeManager;
   disk_gen.Init(&m_DiskTypeManager);
   DataContainer inserted_media(&m_DiskTypeManager);
   inserted_media.Clear();

   const std::string resolved = TestWorkspace::Fixture(path_to_test);
   path_to_test = resolved.c_str();
   fs::path path(path_to_test);
   inserted_media.AddSourceFile(path.generic_string().c_str());

   std::vector<IDisk*> disk_list = disk_gen.CreateDisk(&inserted_media);

   DiskBuilder disk_builder;
   IDisk* d1;
   disk_builder.LoadDisk(path_to_test, d1);
   return (disk_list.size() == 1 && disk_list[0]->CompareToDisk(d1, true) == 0);
}

/////////////////////////////////////////////////////////////
// Test that a regular RAW kryoflux, and the same dump zipped are equal one loaded.
TEST(MediaContainer, test_zipped_kryoflux)
{
   DiskGen disk_gen;
   DskTypeManager m_DiskTypeManager;
   disk_gen.Init(&m_DiskTypeManager);
   DataContainer inserted_media(&m_DiskTypeManager);

   inserted_media.Clear();

   fs::path path(TestWorkspace::Fixture("res/After Burner.zip"));
   inserted_media.AddSourceFile(path.generic_string().c_str());

   std::vector<IDisk*> disk_list = disk_gen.CreateDisk(&inserted_media);

   DiskBuilder disk_builder;
   IDisk* d1;
   ASSERT_EQ(0, disk_builder.LoadDisk(TestWorkspace::Fixture("res/After Burner/track00.0.raw").c_str(), d1));

   ASSERT_EQ(1, disk_list.size());
   
   ASSERT_EQ(true, (disk_list[0]->CompareToDisk(d1, true)==0));

}

/////////////////////////////////////////////////////////////
// Test a CTRaw is correctly loaded
TEST(MediaContainer, test_media_ctraw)
{
   ASSERT_EQ(true, TestMedia("res/1942.raw"));
}

// Test a DSK is correctly loaded
TEST(MediaContainer, test_media_dsk)
{
   ASSERT_EQ(true, TestMedia("res/DEATHSWORD128K.DSK"));
}

// Test a EDSK is correctly loaded
TEST(MediaContainer, test_media_edsk)
{
   ASSERT_EQ(true, TestMedia("res/Airwolf (1985)(Elite)[cr XOR][t +3 XOR].dsk"));
}

// Test a HFEis correctly loaded
TEST(MediaContainer, test_media_hfe)
{
   ASSERT_EQ(true, TestMedia("res/30YMD double sides 1 and 2.hfe"));
}

// Test a IPF is correctly loaded
TEST(MediaContainer, test_media_ipf)
{
   ASSERT_EQ(true, TestMedia("res/After Burner (UK) (1988) [Activision SEGA] (Pre-release).ipf"));
}

// Test a SCP is correctly loaded
TEST(MediaContainer, test_media_scp)
{
   ASSERT_EQ(true, TestMedia("res/The Demo [A].scp"));
}

// Test a Kryoflux RAW is correctly loaded
TEST(MediaContainer, test_media_kryoflux)
{
   ASSERT_EQ(true, TestMedia("res/After Burner/track00.0.raw"));
}

/////////////////////////////////////////////////////////////
// 
/*
TEST(MediaContainer_Directory, test_directory)
{
   MediaContainer container;

   // Add a simple source file
   // Check that only one file is available
   //ASSERT_EQ(true, CompareDisks(&d1, &d2, "res/necro.sfw"));
   FAIL();
}

TEST(MediaContainer_MultipleDirectory, test_multiple_directories)
{
   MediaContainer container;

   // Add a simple source file
   // Check that only one file is available
   //ASSERT_EQ(true, CompareDisks(&d1, &d2, "res/necro.sfw"));
   FAIL();
}

TEST(MediaContainer_Single_Zipped, test_single_zip)
{
   MediaContainer container;

   // Add a simple source file
   // Check that only one file is available
   //ASSERT_EQ(true, CompareDisks(&d1, &d2, "res/necro.sfw"));
   FAIL();
}

TEST(MediaContainer_Multiple_Zipped, test_multiple_zip)
{
   MediaContainer container;

   // Add a simple source file
   // Check that only one file is available
   //ASSERT_EQ(true, CompareDisks(&d1, &d2, "res/necro.sfw"));
   FAIL();
}
*/
/////////////////////////////////////////////////////////////
/// Loaders fed with short or inconsistent buffers: they stay inside the
/// buffer and either refuse it or load what it holds.
#include <cstring>
#include <fstream>
#include <vector>
#include "FormatTypeDSK.h"
#include "FormatTypeHFE.h"
#include "FormatTypeHFEv3.h"
#include "Tape.h"

namespace
{
   std::vector<unsigned char> DskHeader(unsigned char nb_tracks, unsigned char nb_sides, unsigned short track_size)
   {
      std::vector<unsigned char> buffer(0x100, 0);
      memcpy(buffer.data(), "MV - CPCEMU Disk-File\r\nDisk-Info\r\n", 34);
      buffer[0x30] = nb_tracks;
      buffer[0x31] = nb_sides;
      buffer[0x32] = track_size & 0xFF;
      buffer[0x33] = track_size >> 8;
      return buffer;
   }

   std::vector<unsigned char> HfeHeader(const char* signature, unsigned char nb_tracks, unsigned char nb_sides)
   {
      std::vector<unsigned char> buffer(0x200, 0xFF);
      memcpy(buffer.data(), signature, 8);
      buffer[8] = 0;            // format revision
      buffer[9] = nb_tracks;
      buffer[10] = nb_sides;
      buffer[18] = 1;           // track list at 0x200
      buffer[19] = 0;
      return buffer;
   }
}

TEST(LoaderBounds, DskShorterThanItsHeaderIsRefused)
{
   FormatTypeDSK dsk;
   IDisk* disk = nullptr;
   std::vector<unsigned char> buffer = DskHeader(40, 1, 0x1300);
   EXPECT_NE(0, dsk.LoadDisk(buffer.data(), 0x80, disk, nullptr));
   EXPECT_EQ(nullptr, disk);
}

TEST(LoaderBounds, DskTruncatedFileLoadsTheTracksItHolds)
{
   // 40 tracks announced, one track header present, its data cut short.
   std::vector<unsigned char> buffer = DskHeader(40, 1, 0x1300);
   std::vector<unsigned char> track(0x100, 0);
   memcpy(track.data(), "Track-Info\r\n", 12);
   track[0x10] = 0;     // track
   track[0x11] = 0;     // side
   track[0x14] = 2;     // N = 2 : 512 bytes
   track[0x15] = 0xFF;  // more sectors than the header can describe
   for (int k = 0; k < 29; k++)
   {
      track[0x18 + k * 8 + 2] = static_cast<unsigned char>(0xC1 + k);
      track[0x18 + k * 8 + 3] = 2;
   }
   buffer.insert(buffer.end(), track.begin(), track.end());
   buffer.insert(buffer.end(), 0x200, 0xE5);   // one sector of data only

   FormatTypeDSK dsk;
   IDisk* disk = nullptr;
   ASSERT_EQ(0, dsk.LoadDisk(buffer.data(), buffer.size(), disk, nullptr));
   ASSERT_NE(nullptr, disk);
   EXPECT_EQ(1, disk->nb_sides_);
   delete disk;
}

TEST(LoaderBounds, DskSideNumberAboveTheSideCountStaysOnTheDisk)
{
   std::vector<unsigned char> buffer = DskHeader(1, 1, 0x1300);
   std::vector<unsigned char> track(0x100 + 0x1200, 0);
   memcpy(track.data(), "Track-Info\r\n", 12);
   track[0x11] = 7;     // side 7 on a single sided disk
   track[0x14] = 2;
   track[0x15] = 9;
   buffer.insert(buffer.end(), track.begin(), track.end());

   FormatTypeDSK dsk;
   IDisk* disk = nullptr;
   ASSERT_EQ(0, dsk.LoadDisk(buffer.data(), buffer.size(), disk, nullptr));
   delete disk;
}

TEST(LoaderBounds, HfeShorterThanItsHeaderIsRefused)
{
   FormatTypeHFE hfe;
   IDisk* disk = nullptr;
   std::vector<unsigned char> buffer = HfeHeader("HXCPICFE", 80, 2);
   EXPECT_NE(0, hfe.LoadDisk(buffer.data(), 0x40, disk, nullptr));
   EXPECT_EQ(nullptr, disk);
}

TEST(LoaderBounds, HfeWithoutTrackListLoadsEmptyTracks)
{
   // Header only: the track list and the tracks are past the end of the file.
   std::vector<unsigned char> buffer = HfeHeader("HXCPICFE", 80, 3);
   FormatTypeHFE hfe;
   IDisk* disk = nullptr;
   ASSERT_EQ(0, hfe.LoadDisk(buffer.data(), buffer.size(), disk, nullptr));
   ASSERT_NE(nullptr, disk);
   EXPECT_EQ(2, disk->nb_sides_);
   delete disk;
}

TEST(LoaderBounds, HfeTrackPastTheEndOfTheFileReadsAsZeroes)
{
   std::vector<unsigned char> buffer = HfeHeader("HXCPICFE", 1, 1);
   std::vector<unsigned char> lut(0x200, 0);
   lut[0] = 2; lut[1] = 0;          // track data at 0x400...
   lut[2] = 0x01; lut[3] = 0x19;    // ...0x1901 bytes long (odd), file ends before
   buffer.insert(buffer.end(), lut.begin(), lut.end());
   buffer.insert(buffer.end(), 0x200, 0x55);

   FormatTypeHFE hfe;
   IDisk* disk = nullptr;
   ASSERT_EQ(0, hfe.LoadDisk(buffer.data(), buffer.size(), disk, nullptr));
   ASSERT_NE(nullptr, disk);
   EXPECT_EQ(0x1901u * 4, disk->side_[0].tracks[0].size);
   delete disk;
}

TEST(LoaderBounds, HfeV3UnknownOpcodeIsReadAsData)
{
   // 0x1F has the opcode pattern (low nibble 0xF) but is not an opcode; the
   // loader used to loop on it for ever. A SKIPBITS at the very end lacks its
   // operands.
   std::vector<unsigned char> buffer = HfeHeader("HXCHFEV3", 1, 1);
   std::vector<unsigned char> lut(0x200, 0);
   lut[0] = 2; lut[1] = 0;
   lut[2] = 0x00; lut[3] = 0x02;    // 0x200 bytes: 0x100 per side
   buffer.insert(buffer.end(), lut.begin(), lut.end());
   std::vector<unsigned char> data(0x200, 0x1F);
   data[0xFF] = 0xCF;               // SKIPBITS, last byte of side 0
   buffer.insert(buffer.end(), data.begin(), data.end());

   FormatTypeHFEv3 hfe;
   IDisk* disk = nullptr;
   ASSERT_EQ(0, hfe.LoadDisk(buffer.data(), buffer.size(), disk, nullptr));
   ASSERT_NE(nullptr, disk);
   // 0x1F, LSB first: 1 1 1 1 1 0 0 0
   EXPECT_EQ(1, disk->side_[0].tracks[0].bitfield[0] & 1);
   EXPECT_EQ(0, disk->side_[0].tracks[0].bitfield[5] & 1);
   delete disk;
}

TEST(LoaderBounds, EmptyTapFileIsAnError)
{
   { std::ofstream empty("empty.tap", std::ios::binary); }
   CTape tape;
   tape.InsertTape("empty.tap");
   EXPECT_NE(0, tape.InsertTapeDelayed());
}

TEST(LoaderBounds, TapeBufferShorterThanTheHeaderIsUnknown)
{
   CTape tape;
   unsigned char buffer[3] = { 'Z', 'X', 'T' };
   EXPECT_EQ(-2, tape.InsertTape(buffer, sizeof(buffer)));
}
