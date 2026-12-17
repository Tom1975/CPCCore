#pragma once
#include "EmuRandom.h"

#include <list>
#include <mutex>
#include <thread>

#include "SugarboxInitialisation.h"
#include "Motherboard.h"
#include "Z80_Full.h"
#include "BreakpointHandler.h"
#include "Bus.h"
#include "Memoire.h"
#include "Bus.h"
#include "Asic.h"
#include "VGA.h"
#include "CRTC.h"
#include "Sig.h"
#include "PPI.h"
#include "PSG.h"
#include "FDC.h"
#include "Screen.h"
#include "ILog.h"
#include "Inotify.h"
#include "Monitor.h"
#include "IDirectories.h"
#include "IConfiguration.h"
#include "MultifaceII.h"
#include "Tape.h"
#include "IComponent.h"
#include "ISound.h"
#include "PrinterPort.h"
#include "IPlayback.h"
#include "Snapshot.h"
#include "DiskContainer.h"
#include "MediaManager.h"
#include "SoundMixer.h"
#include "PlayCity.h"
#include "DMA.h"
#include "MachineSettings.h"
#include "EmulatorSettings.h"
#include "KeyboardHandler.h"
#include "FramePacer.h"

#define CPCCOREEMU_API


///////////////////////////////
// Definition de la machine elle-meme.




////////////////////////////////////
// Definition of strategy pattern for media loading
class ILoadingMedia
{
public :
   virtual int LoadMedia(DataContainer* container) = 0;
};

class ILoadingProgree
{
public :
   virtual int GetCurrentProgress() = 0;
};

class CPCCOREEMU_API EmulatorEngine : public ILoadingProgree
{
public:
   typedef enum {
      E_CUSTOM,         //  50 - 400%
      E_FULL,           // No limit
      E_VBL,            // Sync on VBL
      E_SOUND,          // Sync on sound
      E_SOUND_AND_VBL   // Async on sound (but with VBL !)
   } SpeedLimit;


   EmulatorEngine();
   virtual ~EmulatorEngine(void);

   // Snapshots
   BreakpointHandler* GetBreakpointHandler() {return &breakpoint_handler_;}
   virtual void StopPlayback (){sna_handler_.StopPlayback ();}
   virtual void StartRecord (const char* path_file) { sna_handler_.StartRecord (path_file) ;}
   virtual void StopRecord () { sna_handler_.StopRecord () ;}
   virtual bool IsSnrRecording() { return sna_handler_.IsRecording(); }
   virtual bool IsSnrReplaying() { return sna_handler_.IsReplaying(); }

   bool LoadSnr (const char* path_file) {return sna_handler_.LoadSnr (path_file);}
   bool LoadBin(const char* path_file);
   // Memory forms, for callers that must not touch the filesystem.
   bool LoadSnapshotNow(const unsigned char* buffer, size_t size) { return sna_handler_.LoadSnapshot(buffer, size); }
   bool SaveSnapshotNow(std::vector<unsigned char>& out);

   bool LoadSnapshot (const char* path_file);
   bool LoadSnapshotNow(const char* path_file);
   bool LoadSnapshotDelayed();
   bool SaveSnapshot (const char* path_file);
   bool IsQuickSnapAvailable ();
   bool QuickLoadsnapshot ();
   bool QuickSavesnapshot ();

   virtual int GetCurrentProgress();

   void SetSettings(EmulatorSettings& emulator_settings);
   void UpdateFromSettings();
   void LoadRom(int rom_number, const char* path);

   MachineSettings* GetSettings(){return current_settings_ ;}
   void ChangeSettings(MachineSettings* new_settings) 
   {
      current_settings_ = new_settings;
      UpdateComputer();
      ApplyPeripherals();
   }
   // Plug the devices the machine settings name (section [Peripherals]), and give every device the settings it
   // declares (section [<device id>])
   void ApplyPeripherals();
   // A setting a device declares (IDevice::Setting), to every device with this identifier. A File setting : the path
   // is relative to the ROM directory (as the upper ROMs) or absolute, "" removes the file ; the engine reads the file
   // and hands its content to the device. False for an unknown device or key, a value refused, a file not read.
   bool SetDeviceSetting(const std::string& id, const std::string& key, const std::string& value);
   // The settings of every device now, written into the machine settings (kept as the default of the machine once
   // they are saved)
   void StoreDeviceSettings();
   // Device definition files (DeviceDefinition.h) : every *.json of the folder, in name order, added to the expansion
   // catalogue. Init reads the folder DEVICES of the base directory. Returns one message per file not taken.
   std::vector<std::string> LoadDeviceDefinitions(const std::string& folder);
   // A button a device declares (IDevice::Button) : pressed on every device with this identifier, by the emulation
   // thread before its next instructions (HandleActions). False for an unknown device or button.
   bool PressDeviceButton(const std::string& id, const std::string& key);
   // A ROM file in a socket of the ROM board : SetDeviceSetting("rom_board", "Socket_<n>", path)
   bool LoadRomBoardSocket(int socket, const std::string& path);


   KeyboardHandler* GetKeyboardHandler () { return &keyboardhandler_;}
   virtual void SetSupervisor (ISupervisor* supervisor) {motherboard_.SetSupervisor( supervisor);}
   virtual void SetDirectories ( IDirectories * dir ){ directories_ = dir;
      motherboard_.SetDirectories(dir);   }
   virtual void SetConfigurationManager(IConfiguration * configuration_manager) {
      configuration_manager_ = configuration_manager; motherboard_.SetConfigurationManager(configuration_manager_);
   }

   void UpdateComputer(bool no_cart_reload = false);

   virtual bool Init (IDisplay* display, ISoundFactory* sound);
   virtual bool InitSound ( ISound* sound);
   virtual ISoundMixer* GetMixer();
   virtual void Paste (const char* command);
   virtual bool PasteBufferIsEmpty() {
      return paste_size_ == 0;}

   virtual void SetDefaultConfiguration ();
   virtual void SaveConfiguration (const char* config_name, const char* ini_file);
   virtual void LoadConfiguration (const char* config_name, const char* ini_file, SugarboxInitialisation* init = nullptr);
   virtual void LoadConfiguration(const char* config_name_file, SugarboxInitialisation* init = nullptr);

   void SetLog(ILog* log) { log_ = log; motherboard_.SetLog(log_);sound_mixer_.SetLog(log_);}
   void SetNotifier(IFdcNotify* notifier) { notifier_ = notifier; sna_handler_.SetNotifier(notifier);motherboard_.SetNotifier(notifier);}

   void HandleActions();
   void HandleSnapshots();
   void HandlePaste(bool before);
   void HandleSyncro(int run_time);
   void RunOptimized(unsigned int nb_cycles);
   virtual int RunTimeSlice(bool dbg = false);
   // Runs exactly nb_cycles 4 MHz ticks, without waiting for the real time
   void RunCycles(unsigned int nb_cycles);

   typedef enum
   {
      DBG_OPCODE_END,
      DBG_BREAKPOINT_FOUND,

   } DebugRunResult;
   virtual DebugRunResult RunDebugMode(unsigned int nb_opcode_to_run);
   virtual void RunFullSpeed();

   // Functions
   void RunUntilBReakpoint(int nb_opcode_to_run);

   void Resync ();
   // The GX4000 has no keyboard, only a Pause button and two joystick ports, so
   // the matrix wiring follows the machine type (see KeyboardHandler).
   void SetMachineType(int type) {
      motherboard_.SetMachineType(type);
      const bool console = (type == MachineSettings::GX400);
      keyboardhandler_.SetConsoleWiring(console);
      motherboard_.GetPPI()->SetConsoleWiring(console);
   };
   int GetMachineType() { return motherboard_.GetMachineType(); }
   void SetPlus(bool plus);
   bool IsPLUS() { return motherboard_.IsPLUS(); }

   void SetStepIn(bool set) { motherboard_.step_in_ = set; }
   void SetStepTo(unsigned short addr) { motherboard_.SetStepTo(addr); }
   void SetStepOver() { motherboard_.SetStepOver(); }
   void SetRun(bool set) { motherboard_.run_ = set; }
   bool IsRunning() { return motherboard_.run_; }
   void Stop ();

   void CleanBreakpoints();
   void AddBreakpoint ( unsigned short addr);
   void ChangeBreakpoint ( unsigned short  old_bp, unsigned short new_bp );
   void RemoveBreakpoint ( unsigned short addr);
   bool HasBreakpoint ( unsigned short addr);
   void SetBreakpointHandler ( IBreakpoint* bp );

   // Display
   void SetScanlines (int type){GetVGA()->SetScanlines (type);};
   int GetScanlines (){return GetVGA()->GetScanlines ();};

   // Record
   void BeginRecord();
   void EndRecord ();
   bool IsRecording ();

   void SetFixedSpeed(bool bFixed) { if (bFixed) SetRandomSeed(0x1337);  GetFDC()->SetFixedSpeed(bFixed); }
   void SetRandomSeed(unsigned int seed) { EmuRandom::Seed(seed); };

   // Control
   void Reinit ();
   // RESET line : the chips restart, the RAM keeps its content
   void Reset ();
   void ResetPlus();
   // Power off then on : the RAM content is lost
   void OnOff ();



   // Disk and tape
   void InsertBlankDisk ( unsigned int drive_number, IDisk::DiskType );
   void Eject ( unsigned int drive_number = 0);

#ifndef MINIMUM_DEPENDENCIES
   DataContainer* CanLoad(const char* file, std::vector<MediaManager::MediaType>list_of_types = { MediaManager::MEDIA_DISK, MediaManager::MEDIA_SNA, MediaManager::MEDIA_SNR, MediaManager::MEDIA_TAPE, MediaManager::MEDIA_BIN,MediaManager::MEDIA_CPR,MediaManager::MEDIA_XPR });

   int LoadMedia(DataContainer* container);
   int LoadDisk ( DataContainer* container, unsigned int drive_number = 0, bool differential_load = true);
#endif
   int LoadDisk ( const char* file_path, unsigned int drive_number = 0, bool differential_load = true);
   void FlipDisk ( unsigned int drive_number = 0);
// 0 : Not present;  1 : No; 2 : Read; 3 : Write
   int IsDiskRunning (int drive );
   bool IsDiskModified (int drive){return GetFDC()->IsDiskModified(drive); };
   void SaveDisk (int drive);
   void SaveDiskAs (int drive, const char* file_path, const FormatType* format_type);
   bool IsDiskPresent ( int drive );

   int CompareDriveAandB();

   int GetDiskTrack ( int drive){return GetFDC()->GetCurrentTrack(drive);};
   int GetDiskSector ( int drive){return GetFDC()->GetCurrentSector(drive);};
   int GetDiskSide ( int drive){return GetFDC()->GetCurrentSide(drive);};
   int GetCurrentDrive ( ) {return GetFDC()->GetCurrentDrive ();};

   // Tape
   int LoadTape ( const char* file_path);
   int LoadTape(IContainedElement* container );
   bool IsTapeChanged() { return motherboard_.GetTape()->IsTapeChanged();};

   // Cartridge
   int LoadCprFromBuffer(unsigned char* buffer, int size);
   int LoadCpr(const char* file_path);
   int LoadCpr(IContainedElement* container);

   int LoadXprFromBuffer(unsigned char* buffer, int size);
   int LoadXpr(const char* file_path);
   int LoadXpr(IContainedElement* container);
   

   // Multiface II
   // STOP button of the card (taken between two instructions, by HandleActions)
   // Data
   PrinterPort* GetPrinterPort () { return motherboard_.GetPrinterPort();};
   Memory* GetMem () { return motherboard_.GetMem();};
   Asic* GetAsic() { return motherboard_.GetAsic(); }

   Z80* GetProc () { return motherboard_.GetProc();};

   Ay8912* GetPSG() {return motherboard_.GetPSG();};
   CRTC* GetCRTC () { return motherboard_.GetCRTC();}
   GateArray* GetVGA() { return motherboard_.GetVGA(); }
   // Tests that do not look at the screen : no pixel produced (the emulation is the same)
   void SetVideoOutput(bool on) { GetVGA()->SetVideoOutput(on); }
   FDC* GetFDC () { return motherboard_.GetFDC();};
   CTape* GetTape () { return motherboard_.GetTape();};
   Monitor* GetMonitor () { return motherboard_.GetMonitor();}
   PPI8255* GetPPI () { return motherboard_.GetPPI();}
   CSig* GetSig(){return motherboard_.GetSig();}
   bool GetPAL () { return pal_present_;}
   void SetPAL ( bool bPAL) { pal_present_ = bPAL; GetVGA()->SetPAL( bPAL);};
   void SetFDCPlugged ( bool bFDCPlugged) { fdc_present_ = bFDCPlugged;GetSig()->fdc_present_ = fdc_present_;GetPPI()->SetExpSignal ( fdc_present_ );};
   void ChangeConfig (MachineSettings* current_settings);

   void SetSpeed ( int speed);
   unsigned int GetSpeed(){return speed_;}
   void SetSpeedLimit(SpeedLimit speed_limit );
   SpeedLimit GetSpeedLimit (){return speed_limit_;}
   unsigned int GetSpeedPercent (){return speed_percent_;}

   int speed_;
   bool bin_to_load_;
   std::string bin_to_load_path_;

   unsigned int stop_pc_;
   bool remember_step_;

   bool old_stop_on_fetch_;

   unsigned int counter_ ;

   // Expansion available
   KeyboardHandler keyboardhandler_;

   // Device buttons pressed, not yet handled (identifier, key) : written by the frontends, read by HandleActions
   std::mutex device_buttons_lock_;
   std::vector<std::pair<std::string, std::string>> device_buttons_;

   bool LoadBinInt(unsigned char* buffer, unsigned int size);
   bool LoadBinInt(const char* path_file);

   DMA* GetDMA(int i) { return motherboard_.GetDMA(i); }
   Motherboard * GetMotherboard() {return &motherboard_;}

protected:
   // Common part of OnOff and Reset, once the motherboard is reset
   void RestartAfterReset();

   ///////////////////////////////////////
   // What's in this machine ?
   ///////////////////////////////////////
   Motherboard motherboard_;

   bool pal_present_;
   bool fdc_present_;

   /////////////////////////////
   // Donnees interne
   bool quick_sna_available_;
   std::string quick_sna_path_;

   bool sna_to_load_;
   std::string sna_path_to_load_;

   SpeedLimit speed_limit_;

   unsigned int speed_percent_;
   unsigned int time_slice_;
   unsigned long long time_computed_;

   std::chrono::time_point<std::chrono::steady_clock> time_elapsed_;

   // G-Sync mode : the frames are paced on the emulated time
   FramePacer frame_pacer_;

   ILog* log_;
   IFdcNotify* notifier_;

   IDirectories * directories_;
   IConfiguration * configuration_manager_;

   // Breakpoint generic
   IBreakpoint* generic_breakpoint_;

   std::string fd1_path_;
   std::string fd2_path_;
   
   // Paste Command
   char paste_buffer_ [4096+1];
   unsigned int paste_count_;
   unsigned int paste_size_;
   bool paste_available_;
   int paste_wait_time_;
   unsigned int paste_vkey_ ;
   bool paste_shift_down_ = false;   // SHIFT pressed ahead of the pasted character

   // Settings handler
   MachineSettings * current_settings_;
   EmulatorSettings emulator_settings_;

   // Display handler
   IDisplay* display_;

   // Snapshot handler
   CSnapshot sna_handler_;
   DataContainer media_inserted_;

   DskTypeManager disk_type_manager_;

   /////////////////////////////////
   // Netlists

   bool do_snapshot_;
   std::string snapshot_file_;

   ISound* sound_player_;
   SoundMixer sound_mixer_;

   BreakpointHandler breakpoint_handler_;

};

class LoadingDisk : public ILoadingMedia
{
public:
   LoadingDisk(EmulatorEngine* machine, unsigned int drive_number, bool differential) :machine_(machine), drive_number_(drive_number), differential_(differential) {}
   virtual int LoadMedia(DataContainer* container)
   {
      return machine_->LoadDisk(container, drive_number_, differential_);
   };

protected:
   EmulatorEngine* machine_;
   unsigned int drive_number_;
   bool differential_;
};
