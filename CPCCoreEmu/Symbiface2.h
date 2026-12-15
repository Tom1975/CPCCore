#pragma once

#include <deque>
#include <memory>
#include <string>
#include <vector>

#include "AtaDrive.h"
#include "Ds12885.h"
#include "IExpansionDevice.h"
#include "IHostMouse.h"
#include "RamExpansion.h"

// SYMBiFACE II (Dr. Zed and Prodatron, 2008) : an IDE port (master and slave), a DS12885 real time clock, a PS/2 mouse
// port and 512 KB of RAM on the expansion connector (its 512 KB of rewritable ROM : not modelled yet).
//
// Sources : the MAME driver (src/devices/bus/cpc/symbfac2.cpp, Barry Rodewald, BSD-3-Clause) and the RVM add-on of
// vaspervnp (sf2.c, read as a description) ; the documentation of the board (CPCWiki) could not be read.
// Ports (#FDxx : A15-A8 = #FD, the low byte compared whole) :
// - #FD06 : read the alternate status, write the device control (CS1 of the IDE bus) ; #FD07 : drive address, #FF ;
// - #FD08 : IDE data. The bus is 16 bits, the CPC 8 : a flip-flop toggled by each access to #FD08 selects the byte.
//   A read with the flip-flop clear reads a word from the drive, gives its low byte and latches its high byte, which
//   the next read gives ; a write with it clear latches the low byte, the next one writes the word ;
// - #FD09-#FD0F : error / features, sector count, sector, cylinder low, cylinder high, device / head, status / command
//   (CS0) : both drives take the writes, the one selected drives the reads ;
// - #FD10 (read) : PS/2 mouse. The controller of the board turns each report of the mouse into bytes read one by one,
//   then 0 : 01xxxxxx X (signed, positive to the right), 10yyyyyy Y (positive upwards), 110bbbbb the buttons (bit 0
//   left, 1 right, 2 middle), 111wwwww the wheel (signed, positive downwards) when it moved ; 0 : nothing more ;
// - #FD14 : RTC data (read / write), #FD15 : RTC register address (write) ;
// - RAM : the register of the dk'tronics expansions (OUT with A15 = 0, D7-D6 = 11 : D5-D3 bank 0-7, D2-D0
//   configuration), 8 banks of 64 KB (RamExpansion).
//
// PROVISIONAL (RealCpc README, 1 bis, P29) : the decoding of the ports (the low byte whole ; RVM decodes #FD00-#FD1F
// on A4-A0), the flip-flop of #FD08 cleared only by /RESET, an absent drive read as 0 ; the mouse controller (a report
// every 10 ms while the mouse moves or its buttons change, X and Y limited to -32..31 a report, the rest carried,
// a new report only once the previous one is read) ; the wheel sign ; the RAM as banks 0-7 (on a 6128 it replaces
// its second 64 KB) ; the clock set from the host clock when the board is plugged ; the battery RAM of the clock lost
// when the emulator quits.
class Symbiface2 : public IExpansionDevice, public IHostMouse
{
public:
   static constexpr unsigned short kAltStatus = 0xFD06;
   static constexpr unsigned short kDriveAddress = 0xFD07;
   static constexpr unsigned short kData = 0xFD08;
   static constexpr unsigned short kMouse = 0xFD10;
   static constexpr unsigned short kRtcData = 0xFD14;
   static constexpr unsigned short kRtcAddress = 0xFD15;
   static constexpr int kTicksPerReport = 41;   // ~10 ms of RTC steps : 100 reports a second (PS/2 default)

   Symbiface2();

   const char* Id() const override { return "symbiface2"; }
   const char* Name() const override { return "SYMBiFACE II"; }
   const char* Description() const override
   {
      return "IDE (master, slave), real time clock DS12885, PS/2 mouse, 512 KB RAM (Dr. Zed / Prodatron)";
   }
   Category GetCategory() const override { return Category::Storage; }
   int IoRanges(const IoRange** ranges) const override;

   void Plugged(ExpansionPort* port) override;
   void Unplugged() override;
   void PowerOn() override;
   void Reset() override;
   unsigned int Tick() override;
   void IoWrite(unsigned short address, unsigned char data) override;
   bool IoRead(unsigned short address, unsigned char& data) override;
   bool GetMemoryWindow(int page, MemoryWindow& window) const override;

   int Settings(const Setting** settings) const override;
   std::string GetSetting(const std::string& key) const override;
   bool SetSetting(const std::string& key, const std::string& value) override;
   bool SetStorageSetting(const std::string& key, const std::string& path, std::unique_ptr<IHostStorage> storage) override;
   std::string SettingNote(const std::string& key) const override;

   bool HasState() const override { return true; }
   void SaveState(std::vector<unsigned char>& out) const override;
   bool LoadState(const unsigned char* data, size_t size) override;

   // IHostMouse : the PS/2 mouse in its port
   const char* MouseName() const override { return "PS/2 mouse (SYMBiFACE II)"; }
   void HostMove(int dx, int dy) override;
   void HostButtons(unsigned char buttons) override;
   void HostWheel(int notches) override;

   Ds12885& Rtc() { return rtc_; }
   AtaDrive& Drive(int device) { return device == 0 ? master_ : slave_; }
   RamExpansion& Ram() { return ram_; }
   bool RamEnabled() const { return ram_enabled_; }

protected:
   AtaDrive& SelectedDrive() { return master_.Selected() ? master_ : slave_; }
   void SetHostTime();
   void MouseReport();

   AtaDrive master_;
   AtaDrive slave_;
   std::string drive_paths_[2];
   bool data_high_ = false;       // the flip-flop of #FD08
   uint8_t data_latch_ = 0;

   Ds12885 rtc_;
   uint8_t rtc_address_ = 0;
   unsigned int tick_remainder_ = 0;
   int report_count_ = 0;

   RamExpansion ram_;
   bool ram_enabled_ = true;

   // Mouse : the movement of the host not sent yet, the bytes of the report under way
   int mouse_dx_ = 0;
   int mouse_dy_ = 0;
   int mouse_wheel_ = 0;
   unsigned char mouse_buttons_ = 0;
   unsigned char sent_buttons_ = 0;
   std::deque<unsigned char> mouse_bytes_;
};
