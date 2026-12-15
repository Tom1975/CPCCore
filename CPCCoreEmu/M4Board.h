#pragma once

#include "IExpansionDevice.h"
#include "HostStorage.h"
#include "DskImage.h"
#include "HostNetwork.h"

#include <chrono>
#include <future>
#include <map>
#include <memory>
#include <string>
#include <vector>

// M4 Board (Duke, www.spinpoint.org) : microSD card and WiFi for the CPC (docs/PERIPHERALS.md in SugarboxV2, "M4 Board").
//
// What the CPC sees (m4info.txt "Developer information", firmware v2.0.8 ; source of the Z80 ROM : github M4Duke/m4rom,
// M4ROM.s) :
// - A 16 KB upper ROM, the "M4 BOARD" ROM, that the card serves from its own RAM at the ROM number of its
//   configuration (setting "RomSlot") : the card compares the ROM select latch (OUT with A13 = 0, "only test IO bit
//   13 for rom selection", changelog) with that number and drives ROMDIS and the data bus on reads of #C000-#FFFF.
// - DATAPORT #FE00 : the bytes of a command, one OUT each : a size byte (the ROMs do not all fill it : the card
//   ignores it), the command low and high bytes (#43xx), the parameters.
// - ACKPORT #FC00 : any OUT ends the command : the microcontroller (an STM32F407, "Cortex M4") runs it and writes
//   its response into the ROM page, in the buffer whose address the ROM holds at #FF02 : size (2 + data), the
//   command, the data. The Z80 reads it with the next instruction.
// - The microcontroller also writes the configuration area (#FF04 -> #F400) with C_CONFIG and the ROM itself with
//   C_ROMWRITE / C_ROMCP : the ROM keeps its variables there, kept across a reset of the CPC (power cycle only).
//
// The microSD card is a host folder (setting "SdCard") or an image with its FAT (setting "SdImage", FatImageStorage :
// the last one set is in the slot), at the file level of FatFs : the commands take names relative to the current
// directory, long names or their 8.3 aliases. The ROM is a file (setting "Rom") ; a M4ROM.BIN at the
// root of the card replaces it at power on, as on the card.
//
// The ROM board of the card (firmware 1.0.3 and later, Extended User Manual "Structure for romslots.bin &
// romconfig.bin") : 32 slots of 16 KB in the flash of the microcontroller, described by /M4/romconfig.bin (a header
// of 8 little endian int32 : number of slots, M4 ROM number, M4 ROM enabled, first ROM number of the slots, lower ROM
// replacement enabled, its slot, 2 reserved ; then per slot an update flag and a 32-character name) and read from
// /M4/romslots.bin (slot n at n * #4000). The card reads them at power on and on C_ROMSUPDATE (|ROMUPD) : flag 1 or 2
// (a new ROM, |ROMUP) : the slot is filled, the flag written back to 1 ; 3 : the slot is emptied, the flag written
// back to 0. When the folder /M4 exists without these files, the card creates them, as at its first start. The same
// latch selects the upper ROMs ; the M4 ROM wins over a slot with its number. The lower ROM of a slot replaces the one
// of the CPC (ROMDIS on #0000-#3FFF while the lower ROM is enabled) ; C_ROMLOW switches it.
//
// A DSK image of the card is a directory (|CD,"GAME.DSK", |CD,".." to leave it) : its AMSDOS files are listed, read
// (not written, as on the card : "DSK files are read only"), and its sectors are read and written by C_READSECTOR /
// C_WRITESECTOR (the BIOS sector calls of the M4 ROM), written back to the image file. C_DSKEXT (|DSKX) copies its
// files to a folder, one per command.
//
// /RESET : the card resets the CPC after C_M4OFF (|M4ROMOFF) and C_ROMSOFF with its reset flag (|ROMSOFF) :
// ExpansionPort::PulseReset.
//
// Hack menu (button "Hack" : the HACK button of the card, or its web page ; source of the NMI ROM : github
// M4Duke/m4hackmenu, nmirom.s, embedded in M4FIRM.BIN v2.0.8 at #F9A0 : setting "NmiRom", M4NMI.BIN) :
// - Snooping : while the NMI ROM is not mapped, the card decodes the OUTs to the write-only registers of the CPC as
//   their chips do (Gate Array A15 = 0 A14 = 1 : pen, inks, RMR ; RAM configuration A15 = 0 with data bits 7-6 = 11 ;
//   CRTC A14 = 0 A9 = 0, A8 the select / data ; ROM select A13 = 0 ; PPI A11 = 0, A9-A8 the port) and keeps them in
//   the SNA header of the NMI ROM (#0100, the offsets of a SNA file : #2E pen, #2F palette, #40 RMR, #41 RAM
//   configuration, #42-#54 CRTC, #55 ROM, #56-#59 PPI, #5A-#6A PSG). The PSG registers are the port A latch taken
//   while the port C bits 7-6 (BDIR, BC1) are 11 (address) or 10 (data), as the AY latches them. Byte 0 of the ROM :
//   the M4 ROM number.
// - The button pulls /NMI. On the /M1 of the NMI response the card maps its NMI ROM on #0000-#3FFF : ROMDIS (it
//   replaces the lower ROM while the lower ROM is enabled) and RAMDIS on the reads only (gated by /RD : the pushes of
//   the Z80A go to the RAM), so the fetch at #0066 reads the NMI ROM whatever the RMR. C_RAMDISOFF releases RAMDIS :
//   the NMI ROM is then seen only while the lower ROM is enabled (the menu reads the stack with both ROMs off).
//   C_NMIOFF arms the end : the next RMR write unmaps the NMI ROM (the menu returns through a jumper at #FFF0 in the
//   M4 ROM, that writes the RMR of the program first).
// - C_ROMWRITE bank 255 writes the NMI ROM (the CPU registers of the SNA header, the keyboard layout at #0001).
//
// PROVISIONAL (RealCpc README, P25 bis) : the NMI ROM mapped on the /M1 of the NMI response (not when /NMI is
// pulled), RAMDIS on the reads only, the decode of the snooped OUTs (the partial decode of the chips), the PPI control
// mode word not clearing the snooped ports, the NMI ROM unmapped by /RESET, the HACK button ignored while the NMI ROM is
// mapped.
//
// PROVISIONAL (RealCpc README, P25) : the decoding of #FE00 / #FC00 (A15-A8 only), the response in place before the
// next instruction (no /WAIT), the numbers of the "real mode" file descriptors, the bytes 6-7 of the C_READ2 response,
// the size string of the directory entries and the error texts ; the slots answering at "first ROM number" + slot,
// the user 0 only and the system files hidden in a DSK, the result of C_READSECTOR out of a DSK, the C_DSKEXT
// protocol (result 0 while a file was copied, its name as message ; 255 at the end), C_ROMSOFF data[0] a ROM number
// (255 : none) that stays enabled.
// WiFi (setting "Network", off by default : the programs of the CPC then reach the network of the host) : the
// microcontroller speaks to the ESP WiFi module, the CPC sees the NETAPI of m4info.txt (sample code : github
// M4Duke/M4examples, tcp.s, tcpserv.s) :
// - Sockets 1-4 (TCP), non-blocking : their status is the socket structure at the address the ROM holds at #FF06
//   (16 bytes each : status, last command, bytes received waiting, IP and port of the peer), "socket 0" for
//   C_NETHOSTIP. The card updates it from its clock (Tick, every millisecond) : connection, data sent, data received
//   into its buffer (taken by C_NETRECV), peer closed, connection accepted, host name found.
// - C_HTTPGET (a file into the current directory) and C_HTTPGETMEM (into the 16 KB buffer read by C_COPYBUF) : the
//   ROM reads their response right after the command, the card holds /WAIT on the OUT to #FC00 while the host
//   downloads (a thread of the host : the emulation goes on).
// - C_NETSTAT (connected while the setting and the WiFi power are on), C_NETRSSI, C_SETNETWORK / C_GETNETWORK (the
//   configuration of |NETSET, kept in /M4/config.txt), C_WIFIPOW.
// From the firmware v2.0.8 (texts of M4FIRM.BIN, request of ESPFIRM.BIN, |NETSTAT of M4ROM.s) : the texts of
// C_NETSTAT by status and the texts of C_HTTPGET ("Downloaded in n s", 1 s at least ; "Error occurred." ; '@' : 0
// and an error code), the lines of /M4/config.txt and its defaults, the addresses of C_GETNETWORK first number first,
// the HTTP request (HTTP/1.0, no Range, no redirection : the offset of |HTTPMEM skipped by the card), the 4 KB
// receive buffer of a socket, status 3 as soon as the peer closed (data may still wait), last command 5 on data.
// The firmware holds the CPC during a command by /BUSRQ (its bus loop at 0x0800E7B0 : on the OUT to #FC00, BSRR of
// GPIOB = 80000007H, PB15 low = /BUSRQ with /IORQ /RD /WR (PB0-PB2) high ; /BUSAK awaited on PA2 ; A0-A15 (PE0-PE15)
// driven to FFFFH and /MREQ (PC0) high ; the command run ; PB15 released). Pins from the schematic of the M4 Board
// v2.5c (Duke, spinpoint.org) : CPC_BUSRQ = PB15, BUSAK = PA2, CPC_WAIT = PA8 (wired, not used on this path). The
// emulator holds /WAIT instead (no /BUSRQ in the port) : the Z80A stops in the OUT instead of after it.
//
// PROVISIONAL (RealCpc README, P25 ter) : C_NETSTAT "Idle." with the network off, an HTTP status other than 200
// taken as a failure, the error code of '@' (1), the RSSI value (20), the error statuses (240 : the values are those
// of the ESP), the listening socket replaced by the accepted connection, the incoming connections on 127.0.0.1 only
// (bind), the port of BIND taken as is, the byte order of the addresses of the sockets (as tcpserv.s reads them).
//
// Not modelled : the web interface of the card (cpcxfer), C_UPGRADE, C_ROMLOW 2 (maps no ROM), C_NMI,
// cartridges (|CTR), the UART of the 1.x cards, DSK formats other than AMSDOS DATA / SYSTEM / IBM.
class M4Board : public IExpansionDevice
{
public:
   static constexpr unsigned int kRomSize = 0x4000;
   static constexpr unsigned short kDataPort = 0xFE00;
   static constexpr unsigned short kAckPort = 0xFC00;

   // Commands (m4info.txt, m4cmds.i)
   enum Command : unsigned short
   {
      C_OPEN = 0x4301,
      C_READ = 0x4302,
      C_WRITE = 0x4303,
      C_CLOSE = 0x4304,
      C_SEEK = 0x4305,
      C_READDIR = 0x4306,
      C_EOF = 0x4307,
      C_CD = 0x4308,
      C_FREE = 0x4309,
      C_FTELL = 0x430A,
      C_READSECTOR = 0x430B,
      C_WRITESECTOR = 0x430C,
      C_ERASEFILE = 0x430E,
      C_RENAME = 0x430F,
      C_MAKEDIR = 0x4310,
      C_FSIZE = 0x4311,
      C_READ2 = 0x4312,
      C_GETPATH = 0x4313,
      C_SDREAD = 0x4314,
      C_SDWRITE = 0x4315,
      C_FSTAT = 0x4316,
      C_ROMSOFF = 0x4318,
      C_NMIOFF = 0x4319,
      C_RAMDISOFF = 0x431A,
      C_WRITE2 = 0x431B,
      C_COPYFILE2 = 0x431C,
      C_NMI = 0x431D,
      C_HTTPGET = 0x4320,
      C_SETNETWORK = 0x4321,
      C_M4OFF = 0x4322,
      C_NETSTAT = 0x4323,
      C_TIME = 0x4324,
      C_DIRSETARGS = 0x4325,
      C_VERSION = 0x4326,
      C_UPGRADE = 0x4327,
      C_HTTPGETMEM = 0x4328,
      C_COPYBUF = 0x4329,
      C_COPYFILE = 0x432A,
      C_ROMSUPDATE = 0x432B,
      C_DSKEXT = 0x4330,
      C_NETSOCKET = 0x4331,
      C_NETCONNECT = 0x4332,
      C_NETCLOSE = 0x4333,
      C_NETSEND = 0x4334,
      C_NETRECV = 0x4335,
      C_NETHOSTIP = 0x4336,
      C_NETRSSI = 0x4337,
      C_NETBIND = 0x4338,
      C_NETLISTEN = 0x4339,
      C_NETACCEPT = 0x433A,
      C_GETNETWORK = 0x433B,
      C_WIFIPOW = 0x433C,
      C_ROMLOW = 0x433D,
      C_ROMCP = 0x43FC,
      C_ROMWRITE = 0x43FD,
      C_CONFIG = 0x43FE,
   };

   // Results : the FRESULT codes of FatFs (ff.i), and 20 (a file descriptor already open, end of file for C_READ2)
   enum Result : unsigned char
   {
      FR_OK = 0,
      FR_DISK_ERR = 1,
      FR_NOT_READY = 3,
      FR_NO_FILE = 4,
      FR_NO_PATH = 5,
      FR_INVALID_NAME = 6,
      FR_DENIED = 7,
      FR_EXIST = 8,
      FR_INVALID_OBJECT = 9,
      FR_WRITE_PROTECTED = 10,
      FR_TOO_MANY_OPEN_FILES = 18,
      kAlreadyOpen = 20,
      kEndOfFile = 20,
   };

   // C_OPEN modes (FatFs)
   static constexpr unsigned char FA_READ = 0x01;
   static constexpr unsigned char FA_WRITE = 0x02;
   static constexpr unsigned char FA_CREATE_NEW = 0x04;
   static constexpr unsigned char FA_CREATE_ALWAYS = 0x08;
   static constexpr unsigned char FA_OPEN_ALWAYS = 0x10;
   static constexpr unsigned char FA_REALMODE = 0x80;

   // File descriptors : 1 (read) and 2 (write) as AMSDOS, 3-12 in "real mode"
   static constexpr int kReadFd = 1;
   static constexpr int kWriteFd = 2;
   static constexpr int kFirstRealFd = 3;
   static constexpr int kNbFds = 13;
   // Largest data of one C_READ (the ROM asks 2 KB at most)
   static constexpr unsigned int kMaxRead = 0x800;
   // ROM board of the card
   static constexpr int kNbSlots = 32;
   static constexpr int kRomConfigHeader = 32;
   static constexpr int kRomConfigEntry = 33;
   // NMI ROM : its SNA header (offsets of a SNA file from here)
   static constexpr unsigned int kSnaHeader = 0x100;
   static constexpr unsigned int kSnaGaPen = 0x2E;
   static constexpr unsigned int kSnaPalette = 0x2F;
   static constexpr unsigned int kSnaRmr = 0x40;
   static constexpr unsigned int kSnaRamConfig = 0x41;
   static constexpr unsigned int kSnaCrtcSelect = 0x42;
   static constexpr unsigned int kSnaCrtc = 0x43;
   static constexpr unsigned int kSnaRomSelect = 0x55;
   static constexpr unsigned int kSnaPpi = 0x56;
   static constexpr unsigned int kSnaPsgSelect = 0x5A;
   static constexpr unsigned int kSnaPsg = 0x5B;
   // NETAPI : sockets 1-4, 0 for the host name lookup ; status of the socket structure
   static constexpr int kNbSockets = 5;
   static constexpr unsigned char kSockIdle = 0;
   static constexpr unsigned char kSockConnecting = 1;
   static constexpr unsigned char kSockSending = 2;
   static constexpr unsigned char kSockRemoteClosed = 3;
   static constexpr unsigned char kSockAccepting = 4;
   static constexpr unsigned char kSockLookup = 5;
   static constexpr unsigned char kSockError = 240;
   // Data received kept by the card until C_NETRECV, C_HTTPGETMEM buffer
   static constexpr size_t kReceiveBuffer = 0x1000;
   static constexpr size_t kHttpBuffer = 0x4000;
   // Clock of the card : every millisecond
   static constexpr unsigned int kTickPeriod = 4000;

   // The header of /M4/romconfig.bin
   struct RomConfig
   {
      int total_roms = kNbSlots;
      int m4_rom_number = 6;
      bool m4_rom_enabled = true;
      int range_start = 0;
      bool lower_enabled = false;
      int lower_slot = 31;
   };

   M4Board();
   ~M4Board() override;

   const char* Id() const override { return "m4"; }
   const char* Name() const override { return "M4 Board"; }
   const char* Description() const override
   {
      return "microSD card (a host folder or an image) and ROM of the M4 Board (#FE00 / #FC00) ; needs M4ROM.BIN";
   }
   Category GetCategory() const override { return Category::Storage; }

   int Settings(const Setting** settings) const override;
   std::string GetSetting(const std::string& key) const override;
   bool SetSetting(const std::string& key, const std::string& value) override;
   bool SetFileSetting(const std::string& key, const std::string& path, const unsigned char* data, size_t size) override;
   bool SetStorageSetting(const std::string& key, const std::string& path, std::unique_ptr<IHostStorage> storage) override;
   std::string SettingNote(const std::string& key) const override;

   int Buttons(const Button** buttons) const override;
   bool PressButton(const std::string& key) override;

   int IoRanges(const IoRange** ranges) const override;
   void PowerOn() override;
   void Reset() override;
   void IoWrite(unsigned short address, unsigned char data) override;
   void NmiAcknowledge() override;
   bool GetMemoryWindow(int page, MemoryWindow& window) const override;
   void Plugged(ExpansionPort* port) override;
   void Unplugged() override;
   unsigned int Tick() override;

   // State : the ROM page (variables of the M4 ROM, configuration area), the latch, the switches, the directory, the
   // open files (by their path and position), the flash of the slots
   bool HasState() const override { return true; }
   void SaveState(std::vector<unsigned char>& out) const override;
   bool LoadState(const unsigned char* data, size_t size) override;

   // For tests and the debugger
   const unsigned char* Rom() const { return image_.data(); }
   bool HasRom() const { return has_rom_; }
   const unsigned char* NmiRom() const { return nmi_image_.data(); }
   bool HasNmiRom() const { return has_nmi_rom_; }
   // The NMI ROM is on #0000-#3FFF (from the NMI response to the RMR write after C_NMIOFF)
   bool NmiMapped() const { return nmi_mapped_; }
   bool NmiRamDis() const { return nmi_ram_dis_; }
   bool RomEnabled() const { return rom_enabled_; }
   // ROM number of the M4 ROM : /M4/romconfig.bin when the card has one, else the setting
   int RomSlot() const { return config_.m4_rom_number; }
   const RomConfig& GetRomConfig() const { return config_; }
   bool HasRomConfig() const { return config_from_card_; }
   // Content of a slot of the flash, nullptr when empty
   const unsigned char* SlotRom(int slot) const
   {
      return (slot >= 0 && slot < kNbSlots && !slots_[slot].empty()) ? slots_[slot].data() : nullptr;
   }
   bool InDsk() const { return dsk_.IsLoaded(); }
   std::string CurrentPath() const;
   // Address of the response buffer (the word at #FF02 of the ROM)
   unsigned short ResponseAddress() const { return RomWord(0x3F02); }
   IHostStorage* Card() const { return card_.get(); }
   // Network : allowed by the setting, WiFi powered
   bool NetworkUp() const { return network_allowed_ && wifi_power_; }
   // An HTTP command waits for the host (the card holds /WAIT)
   bool HttpPending() const { return http_.valid(); }
   // The socket structure (16 bytes) of a socket, in the ROM page ; nullptr when the ROM has none
   const unsigned char* SockInfo(int socket) const;
   // A command sent as the ROM does (size byte, command, parameters, then the acknowledge) ; returns the response
   // data (after the size and the command), whole even when the size byte overflows (C_READ, C_FSTAT)
   std::vector<unsigned char> Send(unsigned short command, const std::vector<unsigned char>& parameters);

private:
   struct OpenFile
   {
      IHostStorage::Handle handle = IHostStorage::kNoHandle;
      bool writable = false;
      std::string path;                 // on the card (the DSK image for a file in it)
      // A file of a DSK image : its content, read when opened
      bool in_image = false;
      std::string image_name;           // "NAME    EXT"
      std::vector<unsigned char> data;
      uint64_t position = 0;
      bool IsOpen() const { return in_image || handle != IHostStorage::kNoHandle; }
   };
   struct DirItem
   {
      std::string host_name;
      std::string short_name;   // 11 characters
      IHostStorage::Entry info;
   };

   unsigned short RomWord(unsigned int offset) const { return image_[offset] | (image_[offset + 1] << 8); }
   void LoadImage();
   void LoadNmiImage();
   // The OUTs to the write-only registers of the CPC, kept in the SNA header of the NMI ROM
   void Snoop(unsigned short address, unsigned char data);
   void SnoopPsg();
   unsigned char& Sna(unsigned int offset) { return nmi_image_[kSnaHeader + offset]; }

   // Network
   struct NetSocket
   {
      bool used = false;
      HostNetwork::Socket host = HostNetwork::kNoSocket;
      bool connecting = false;
      bool accepting = false;
      bool connected = false;
      bool remote_closed = false;
      std::vector<unsigned char> received;
      std::vector<unsigned char> to_send;
   };
   unsigned char* SockInfoAt(int socket);
   void SetSockStatus(int socket, unsigned char status, unsigned char last_command);
   void SetSockReceived(int socket);
   void CloseSocket(int socket);
   void CloseNetwork();
   void PollNetwork();
   void ExecuteNetwork(unsigned short command, const std::vector<unsigned char>& in, std::vector<unsigned char>& out);
   // HTTP commands : started on the host, finished (response, /WAIT released) by FinishHttp
   void StartHttp(unsigned short command, const std::vector<unsigned char>& in);
   void FinishHttp();
   void LoadNetworkConfig();
   void SaveNetworkConfig();
   std::string NetworkStatusText() const;
   void SetLatch(unsigned char latch);
   // What the card drives on #C000-#FFFF and #0000-#3FFF now (nullptr : nothing, no ROMDIS)
   const unsigned char* UpperRom() const;
   const unsigned char* LowerRom() const;
   bool Enabled(int rom_number) const { return !roms_off_ || rom_number == roms_off_except_; }
   // Runs 'change', then rebuilds the memory map when what the card drives changed
   template <class F> void Remap(F change);

   // ROM board : /M4/romconfig.bin and /M4/romslots.bin read into the flash
   void LoadRomBoard();

   // The microcontroller
   void Execute();
   void Respond(unsigned short command, const std::vector<unsigned char>& data);
   void CloseAll();

   // Paths : the host names from the root, of 'name' relative to the current directory ("/" : from the root). The
   // last name may be missing ('exists' false ; added to 'parts' when 'may_be_new') ; false when a directory on the
   // way is missing.
   bool Resolve(const std::string& name, bool may_be_new, std::vector<std::string>& parts, bool& exists) const;
   static std::string Join(const std::vector<std::string>& parts);
   bool ListDirectory(const std::vector<std::string>& dir, std::vector<DirItem>& items) const;
   // Directory and pattern of a name with wildcards ("games/*.bas") ; a directory alone gives its whole content
   bool SplitPattern(const std::string& name, std::vector<std::string>& dir, std::string& pattern) const;
   static bool Matches(const DirItem& item, const std::string& pattern);

   // Files : of the card or of the DSK image
   int FileRead(OpenFile& file, unsigned char* data, int size);
   uint64_t FileTell(OpenFile& file);
   uint64_t FileSize(OpenFile& file);
   bool FileSeek(OpenFile& file, uint64_t position);
   void FileClose(OpenFile& file);
   // DSK image : a name of the current directory when it is one (no path) ; its entry, with the AMSDOS types tried
   bool DskLocal(const std::string& name) const;
   bool FindDskFile(const std::string& name, bool try_types, DskImage::File& file) const;
   bool EnterDsk(const std::vector<std::string>& path);
   std::string DskPath() const;
   unsigned char WriteDskSector(int track, int sector, const unsigned char* data);
   void ExtractDsk(const std::string& destination, const std::string& image, std::vector<unsigned char>& out);

   // Commands
   void Open(const std::vector<unsigned char>& in, std::vector<unsigned char>& out);
   void Read(const std::vector<unsigned char>& in, std::vector<unsigned char>& out, bool read2);
   void DirSetArgs(const std::string& args);
   void ReadDir(const std::vector<unsigned char>& in, std::vector<unsigned char>& out);
   unsigned char Erase(const std::string& name, std::string& message);
   unsigned char Rename(const std::string& to, const std::string& from, std::string& message);
   unsigned char MakeDir(const std::string& name, std::string& message);
   unsigned char CopyFile(const std::string& from, const std::string& to, std::string& message);
   void Stat(const std::string& name, std::vector<unsigned char>& out);
   OpenFile* File(int fd);

   // Settings
   std::string card_path_;          // setting SdCard
   std::string card_image_path_;    // setting SdImage
   bool card_is_image_ = false;     // the medium in the slot is the image
   std::string rom_path_;
   std::vector<unsigned char> rom_file_;
   std::string nmi_rom_path_;
   std::vector<unsigned char> nmi_rom_file_;
   int slot_ = 6;

   // The card
   std::unique_ptr<IHostStorage> card_;
   std::vector<unsigned char> image_;   // the ROM page, in the RAM of the microcontroller
   bool has_rom_ = false;
   bool rom_enabled_ = true;
   unsigned char latch_ = 0;
   std::vector<unsigned char> command_;
   size_t response_length_ = 0;   // data of the last response
   std::vector<std::string> cwd_;
   OpenFile files_[kNbFds];
   std::vector<DirItem> listing_;
   std::string listing_args_;
   size_t listing_index_ = 0;
   bool listing_set_ = false;
   // The DSK image the current directory is (cwd_ : the folder holding it)
   DskImage dsk_;
   std::string dsk_name_;
   // |DSKX in progress : its arguments and the next file
   std::string dskx_args_;
   size_t dskx_index_ = 0;

   // ROM board
   RomConfig config_;
   bool config_from_card_ = false;
   std::vector<unsigned char> slots_[kNbSlots];
   unsigned char lower_map_ = 1;   // C_ROMLOW : 0 the lower ROM of the CPC, 1 the slot (when enabled), 2 hack menu
   bool roms_off_ = false;         // C_ROMSOFF : until the power is cut
   int roms_off_except_ = -1;

   // Hack menu
   std::vector<unsigned char> nmi_image_;   // the NMI ROM, in the RAM of the microcontroller
   bool has_nmi_rom_ = false;
   bool hack_pending_ = false;   // /NMI pulled, the card waits for the NMI response
   bool nmi_mapped_ = false;
   bool nmi_ram_dis_ = false;
   bool nmi_off_armed_ = false;  // C_NMIOFF : the next RMR write unmaps the NMI ROM

   // Network
   bool network_allowed_ = false;   // setting "Network"
   uint32_t local_ip_ = 0x7F000001; // the address of the host, taken when the network is allowed
   bool wifi_power_ = true;         // C_WIFIPOW
   std::unique_ptr<HostNetwork> network_;
   NetSocket sockets_[kNbSockets];
   std::future<std::pair<bool, uint32_t>> lookup_;
   // |NETSET : the configuration (name, ssid, pw, ip, nm, gw, dns1, dns2, dhcp, tz, ntp)
   std::map<std::string, std::string> net_config_;
   // HTTP command in progress
   struct HttpRequest
   {
      unsigned short command = 0;
      bool silent = false;
      std::string url;
      std::string file_name;   // ">name" of C_HTTPGET
   };
   HttpRequest http_request_;
   std::future<HostNetwork::HttpResult> http_;
   std::chrono::steady_clock::time_point http_start_;
   std::vector<unsigned char> http_buffer_;
};
