#include "stdafx.h"
#include "Machine.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <system_error>
#include <thread>

#include "MediaManager.h"
#include "DeviceDefinition.h"
#include "HostStorage.h"
#include "CRC.h"
#include <stdio.h>

extern unsigned int ListeColorsIndex[0x100];
extern unsigned int ListeColorsIndexConvert[32];
extern unsigned int ListeColors[0x100];

const char* ROMPath = "ROM";
const char* CartPath = "CART";

#define MAX_SIZE_BUFFER 256

EmulatorEngine::EmulatorEngine() :
   speed_(100), motherboard_(&sound_mixer_, &keyboardhandler_), log_(nullptr), directories_ (nullptr), paste_count_(0),
   paste_size_(0), current_settings_(nullptr),
   display_(nullptr), sna_handler_(log_), media_inserted_(&disk_type_manager_), do_snapshot_(false)
{
   breakpoint_handler_.Init(this);
   fdc_present_ = true;
   pal_present_ = true;
   quick_sna_available_ = false;

   time_slice_ = 20;
   time_elapsed_ = std::chrono::steady_clock::now();
   time_computed_ = 0;

   speed_limit_ = E_FULL;
   memset (paste_buffer_, 0, sizeof(paste_buffer_));
   paste_wait_time_ = 3;
   paste_vkey_ = 0;
   speed_percent_ = 0;

   notifier_ = NULL;
   stop_pc_ = 0;
   remember_step_ = false;
   bin_to_load_ = false;
   sna_to_load_ = false;

   current_settings_ = new MachineSettings();

   SetBreakpointHandler(&breakpoint_handler_);
}

EmulatorEngine::~EmulatorEngine(void)
{
}

void EmulatorEngine::Stop()
{
   sound_mixer_.StopMixer();
}

bool EmulatorEngine::Init (IDisplay* display, ISoundFactory* /*sound*/)
{
   DataContainer::Init();

   display_ = display;
   counter_ = 0;
   paste_available_ = false;
   paste_wait_time_ = 3;

   keyboardhandler_.SetDirectories(directories_);
   keyboardhandler_.SetConfigurationManager(configuration_manager_);
   keyboardhandler_.LoadKeyboardMap("FRENCH");

   motherboard_.InitMotherbard(log_, &sna_handler_, display_, notifier_, directories_, configuration_manager_);
   sna_handler_.SetMachine(&motherboard_);
   GetMonitor()->SetFramePacer(&frame_pacer_);

   // The devices of the definition files
   if (directories_ != nullptr)
   {
      for (const std::string& message : LoadDeviceDefinitions((fs::path(directories_->GetBaseDirectory()) / "DEVICES").string()))
      {
         if (log_ != nullptr)
         {
            log_->WriteLog(message.c_str());
            log_->EndOfLine();
         }
      }
   }

   return true;
}

std::vector<std::string> EmulatorEngine::LoadDeviceDefinitions(const std::string& folder)
{
   std::vector<std::string> messages;
   std::error_code error_code;
   const fs::path directory = fs::u8path(folder);
   if (!fs::is_directory(directory, error_code))
      return messages;
   std::vector<fs::path> files;
   for (const auto& entry : fs::directory_iterator(directory, error_code))
   {
      if (entry.is_regular_file(error_code) && entry.path().extension() == ".json")
         files.push_back(entry.path());
   }
   std::sort(files.begin(), files.end());
   for (const fs::path& file : files)
   {
      std::ifstream stream(file, std::ios::binary);
      const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
      std::string error;
      std::unique_ptr<IExpansionDevice> device = DeviceDefinition::Create(text, error);
      if (device == nullptr || !motherboard_.AddDefinedDevice(std::move(device), error))
         messages.push_back("Device definition " + file.filename().u8string() + " : " + error);
   }
   return messages;
}

bool EmulatorEngine::InitSound ( ISound* sound)
{
   GetPSG()->InitSound (sound);
   sound_mixer_.Init(sound, GetTape());
   sound_player_ = sound;
   return true;
}

ISoundMixer* EmulatorEngine::GetMixer()
{
   return &sound_mixer_;
}


// 0 : Not present;  1 : No; 2 : Read; 3 : Write
int EmulatorEngine::IsDiskRunning (int drive )
{
   return GetFDC()->IsRunning(drive );
}

void EmulatorEngine::InsertBlankDisk ( unsigned int DriveNumber, IDisk::DiskType type )
{
   GetFDC()->InsertBlankDisk ( DriveNumber, type );
}

void EmulatorEngine::Eject (unsigned int DriveNumber )
{
   if (DriveNumber == 1)
   {
      fd1_path_.clear();
   }
   else if (DriveNumber == 2)
   {
      fd2_path_.clear();
   }

   GetFDC()->EjectDisk (DriveNumber);
}

void EmulatorEngine::FlipDisk ( unsigned int DriveNumber )
{
   GetFDC()->FlipDisk (DriveNumber);
}

DataContainer* EmulatorEngine::CanLoad (const char* file, std::vector<MediaManager::MediaType>list_of_types)
{
   media_inserted_.Clear ();
   media_inserted_.AddSourceFile (file);
   MediaManager media_mgr (&media_inserted_);

   if ( media_mgr.GetType ( list_of_types ) == MediaManager::MEDIA_UNDEF)
      return nullptr;

   return &media_inserted_;
}

int EmulatorEngine::LoadTape(IContainedElement* container )
{
   int ret = GetTape()->InsertTape(container);
   switch (ret)
   {
   case 0:
      break;
   case -1:
      // TODO
      //MessageBox(NULL, "File not found", "Tape error", MB_OK);
      break;
   case -2:
      // TODO
      //MessageBox(NULL, "Unknown tape type", "Tape error", MB_OK);
      break;
   }
   return ret;
}

int EmulatorEngine::LoadTape ( const char* file_path)
{
   //
   int ret = GetTape()->InsertTape ( file_path );
   switch (ret)
   {
   case 0:
      break;
   case -1:
      // TODO
      //MessageBox ( NULL, "File not found", "Tape error", MB_OK );
      break;
   case -2:
      // TODO
      //MessageBox ( NULL, "Unknown tape type", "Tape error", MB_OK );
      break;
   }
   return ret;
}

int EmulatorEngine::CompareDriveAandB()
{
   return GetFDC()->CompareDriveAandB();
}

int EmulatorEngine::LoadCprFromBuffer(unsigned char* buffer, int size)
{

   // Check RIFF chunk
   if (  buffer == nullptr
      || size < 12
      || (memcmp(&buffer[0], "RIFF", 4) != 0)
      || (memcmp(&buffer[8], "AMS!", 4) != 0)
      )
   {
      // Incorrect headers
      return -1;
   }

   // A regular cartridge holds 32 pages. rasm's BUILDCPR LEGACY extends the same
   // layout to 96 pages (cb00-cb95, 1.5 MB), which the PicoGX cartridge runs as
   // three 512 KB blocks; pages 32-63 and 64-95 go to banks 1 and 2, switched
   // like an extended cartridge (see Memory::Get).
   const int kLegacyExtendedPages = 3 * Memory::kCartridgePages;

   // The file is walked twice: the first pass only validates, the second copies.
   // Every page number and size is therefore known to fit before anything is
   // written, and a refused file leaves the inserted cartridge as it was instead
   // of ejecting it halfway through.
   int highest_page = 0;
   for (int pass = 0; pass < 2; pass++)
   {
      const bool copy = (pass == 1);
      if (copy)
      {
         // Reinit Cartridge. The banks are reused from one load to the next, so
         // clear them: a short or missing page must not keep the previous bytes.
         GetMem()->ResetCartridgeBanks(highest_page / Memory::kCartridgePages + 1);
      }

      int index = 12;

      // 'fmt ' chunk ? skip it
      if (index + 8 < size && (memcmp(&buffer[index], "fmt ", 4) == 0))
      {
         index += 8;
      }

      // Now we are at the first cbxx
      while (index + 8 < size)
      {
         if (buffer[index] != 'c' || buffer[index + 1] != 'b'
            || buffer[index + 2] < '0' || buffer[index + 2] > '9'
            || buffer[index + 3] < '0' || buffer[index + 3] > '9')
         {
            return -1;
         }
         const int block_number = (buffer[index + 2] - '0') * 10 + (buffer[index + 3] - '0');
         index += 4;

         // Read size
         const unsigned int block_size = buffer[index]
            | (buffer[index + 1] << 8)
            | (buffer[index + 2] << 16)
            | (static_cast<unsigned int>(buffer[index + 3]) << 24);
         index += 4;

         if (block_number >= kLegacyExtendedPages
            || block_size > sizeof(Memory::RamBank)
            || block_size > static_cast<unsigned int>(size - index))
         {
            return -1;
         }

         if (copy)
         {
            // Copy datas to proper ROM
            memcpy(GetMem()->GetCartridgePage(block_number / Memory::kCartridgePages,
                                              block_number % Memory::kCartridgePages),
                   &buffer[index], block_size);
         }
         else if (block_number > highest_page)
         {
            highest_page = block_number;
         }
         index += block_size;
      }
   }

   // Identity of the inserted cartridge, computed once here from the image
   // itself. A save state carries it so a state taken with one cartridge is
   // refused against another, the same way the drive and tape chunks refuse a
   // different disc or tape. Once, because a cartridge is read-only: hashing
   // the banks on every save would put half a megabyte of CRC on every rewind
   // frame for a value that cannot change.
   motherboard_.GetMem()->SetCartridgeCrc(CRC::ComputeCrc32(0xEDB88320, buffer, (unsigned int)size));

   // Insertion ok : Reset to 0
   ResetPlus();

   return 0;
}

int EmulatorEngine::LoadCpr( const char* file_path)
{
   FILE * f;

   if (fopen_s(&f, file_path, "rb") == 0)
   {
      fseek(f, 0, SEEK_END);
      int buffer_size = ftell(f);
      rewind(f);
      unsigned char* buffer = new unsigned char[buffer_size];

      const bool read_ok = (fread(buffer, buffer_size, 1, f) == 1);
      fclose(f);
      int ret = read_ok ? LoadCprFromBuffer(buffer, buffer_size) : -1;
      delete[]buffer;
      return ret;
   }
   return -1;
}

int EmulatorEngine::LoadCpr(IContainedElement* container)
{
   // todo
   for (int i = 0; i < container->GetNumberOfElements(); i++)
   {
      unsigned char* buffer = container->GetBuffer(i);
      const int size = container->GetSize(i);

      if (LoadCprFromBuffer(buffer, size) == 0)
         return 0;
   }
   return -1;
}

int EmulatorEngine::LoadXprFromBuffer(unsigned char* buffer, int size)
{
   // Extended cartridge, as written by rasm's BUILDCPR EXTENDED: RIFF "CXME", an
   // "NBBK" chunk with the number of pages per bank (16-bit big endian), then
   // "CX" pages filled bank by bank. Memory::Get switches bank on a read of
   // cartridge page 0 at &3FFF - n.
   if (buffer == nullptr
      || size < 22
      || (memcmp(&buffer[0], "RIFF", 4) != 0)
      || (memcmp(&buffer[8], "CXME", 4) != 0)
      || (memcmp(&buffer[12], "NBBK", 4) != 0)
      || buffer[16] != 0x02 || buffer[17] != 0 || buffer[18] != 0 || buffer[19] != 0)
   {
      // Incorrect headers
      return -1;
   }

   const unsigned int pages_per_bank = (buffer[20] << 8) + buffer[21];
   if (pages_per_bank == 0 || pages_per_bank > Memory::kCartridgePages)
   {
      return -1;
   }

   // Walked twice like a .cpr: validate everything, then copy.
   unsigned int nb_pages = 0;
   for (int pass = 0; pass < 2; pass++)
   {
      const bool copy = (pass == 1);
      if (copy)
      {
         const unsigned int banks = (nb_pages == 0) ? 1 : (nb_pages + pages_per_bank - 1) / pages_per_bank;
         if (banks > Memory::kMaxCartridgeBanks)
         {
            return -1;
         }
         GetMem()->ResetCartridgeBanks(banks);
      }

      int index = 22;
      unsigned int page = 0;
      while (index + 8 < size)
      {
         if (buffer[index] != 'C' || buffer[index + 1] != 'X')
         {
            return -1;
         }
         index += 4;

         // Read size
         const unsigned int block_size = buffer[index]
            | (buffer[index + 1] << 8)
            | (buffer[index + 2] << 16)
            | (static_cast<unsigned int>(buffer[index + 3]) << 24);
         index += 4;

         if (block_size > sizeof(Memory::RamBank)
            || block_size > static_cast<unsigned int>(size - index))
         {
            return -1;
         }

         if (copy)
         {
            // Copy datas to proper ROM
            memcpy(GetMem()->GetCartridgePage(page / pages_per_bank, page % pages_per_bank),
                   &buffer[index], block_size);
         }
         index += block_size;
         ++page;
      }
      nb_pages = page;
   }

   // Same identity as a .cpr, so a save state refuses another cartridge.
   GetMem()->SetCartridgeCrc(CRC::ComputeCrc32(0xEDB88320, buffer, (unsigned int)size));

   // Reset default bank
   GetMem()->SwitchBank(0);
   // Insertion ok : Reset to 0
   ResetPlus();

   return 0;
}

int EmulatorEngine::LoadXpr(const char* file_path)
{
   FILE * f;

   if (fopen_s(&f, file_path, "rb") == 0)
   {
      fseek(f, 0, SEEK_END);
      int buffer_size = ftell(f);
      rewind(f);
      unsigned char* buffer = new unsigned char[buffer_size];

      const bool read_ok = (fread(buffer, buffer_size, 1, f) == 1);
      fclose(f);
      int ret = read_ok ? LoadXprFromBuffer(buffer, buffer_size) : -1;
      delete[]buffer;
      return ret;
   }
   return -1;
}

int EmulatorEngine::LoadXpr(IContainedElement* container)
{
   // todo
   for (int i = 0; i < container->GetNumberOfElements(); i++)
   {
      unsigned char* buffer = container->GetBuffer(i);
      const int size = container->GetSize(i);

      if (LoadXprFromBuffer(buffer, size) == 0)
         return 0;
   }
   return -1;
}

int EmulatorEngine::GetCurrentProgress()
{
   if (GetFDC()->GetCurrentProgress() != -1)
      return GetFDC()->GetCurrentProgress ();
   else return GetTape()->GetCurrentProgress();
}

int EmulatorEngine::LoadMedia(DataContainer* container)
{
   MediaManager media_mgr(container);
   std::vector<MediaManager::MediaType> list_of_types;
   list_of_types.push_back(MediaManager::MEDIA_DISK);
   list_of_types.push_back(MediaManager::MEDIA_SNA);
   list_of_types.push_back(MediaManager::MEDIA_SNR);
   list_of_types.push_back(MediaManager::MEDIA_TAPE);
   list_of_types.push_back(MediaManager::MEDIA_BIN);
   list_of_types.push_back(MediaManager::MEDIA_CPR);
   list_of_types.push_back(MediaManager::MEDIA_XPR);

   int bRet = media_mgr.GetType(list_of_types);

   switch (bRet)
   {
      // Test : Is it SNA?
   case 1:
      //LoadSnapshot(container);
      break;
   case 2:
      // Set ROM : TODO
      break;
   case 3:
      LoadDisk(container, 0);

      break;
      // Tape - TODO
   case 4:
      // TODO : Ask for tape saving ?

      // Load first element of the container
      //m_pMachine->LoadTape(m_DragFiles[0]);
   {
      MediaManager media_mgr(container);
      std::vector<MediaManager::MediaType> list_of_types;
      list_of_types.push_back(MediaManager::MEDIA_TAPE);
      auto list = container->GetFileList();
      LoadTape(list[0]);
      break;
   }
   case 5:
      //LoadSnr(container);
      break;
   case 6:
      //LoadBin(m_DragFiles);
      break;
   case 8:  // CPR : TODO
      {
      MediaManager media_mgr(container);
      std::vector<MediaManager::MediaType> list_of_types;
      list_of_types.push_back(MediaManager::MEDIA_CPR);
      auto list = container->GetFileList();
      LoadCpr (list[0]);
      break;
      }
   case MediaManager::MEDIA_XPR:
      MediaManager media_mgr(container);
      std::vector<MediaManager::MediaType> list_of_types;
      list_of_types.push_back(MediaManager::MEDIA_XPR);
      auto list = container->GetFileList();
      LoadXpr(list[0]);
      break;
      break;
   }

   return -1;
}
int EmulatorEngine::LoadDisk(DataContainer* container, unsigned int DriveNumber , bool bDifferential )
{
   return GetFDC()->LoadDisk(DriveNumber, container, bDifferential);
}

int EmulatorEngine::LoadDisk (const char* file_path, unsigned int DriveNumber, bool bDifferential)
{
   if (DriveNumber == 0)
   {
      fd1_path_ = file_path;
   }
   else if (DriveNumber == 1)
   {
      fd2_path_ = file_path;
   }

   int ret = GetFDC()->LoadDisk ( DriveNumber, file_path, bDifferential );

   switch (ret)
   {
   case 0:
      // Ok
      break;
   case -1:
      // TODO
      //MessageBox ( NULL, _T("File not found"), _T("Disk error"), MB_OK );
      break;
   case -2:
      // TODO
      //MessageBox ( NULL, _T("Unknown disk type"), _T("Disk error"), MB_OK );
      break;
   }

   return ret;
}

void EmulatorEngine::BeginRecord()
{
   sound_mixer_.BeginRecord();
}

void EmulatorEngine::EndRecord ()
{
   sound_mixer_.EndRecord();
}

bool EmulatorEngine::IsRecording ()
{
   return sound_mixer_.IsRecording();
}

void EmulatorEngine::SetDefaultConfiguration ()
{
   speed_limit_ = E_FULL;
   fd1_path_.clear();
   fd2_path_.clear();
}

void EmulatorEngine::SaveConfiguration (const char* config_name, const char* ini_file)
{
   if (configuration_manager_ == nullptr) return;

   // Save configuration
   // Speed limit
   char tmp_buffer[MAX_SIZE_BUFFER];
   switch (speed_limit_)
   {
      case E_FULL:
         configuration_manager_->SetConfiguration(config_name, "LimitSpeed", "F", ini_file );
         break;
      case E_VBL:
         configuration_manager_->SetConfiguration(config_name, "LimitSpeed", "V", ini_file);
         break;
      case E_SOUND:
         configuration_manager_->SetConfiguration(config_name, "LimitSpeed", "S", ini_file);
         break;
      case E_SOUND_AND_VBL:
         configuration_manager_->SetConfiguration(config_name, "LimitSpeed", "G", ini_file);
         break;
      case E_CUSTOM:
      default:
         configuration_manager_->SetConfiguration(config_name, "LimitSpeed", "C", ini_file);
   }
   snprintf(tmp_buffer, sizeof(tmp_buffer), "%i", speed_);
   configuration_manager_->SetConfiguration(config_name, "Speed", tmp_buffer, ini_file);

   // Disk in drive
   configuration_manager_->SetConfiguration(config_name, "FD1_Path", fd1_path_.c_str(), ini_file);
   configuration_manager_->SetConfiguration(config_name, "FD2_Path", fd2_path_.c_str(), ini_file);

   // Configuration
   configuration_manager_->SetConfiguration(config_name, "Machine_Settings", current_settings_->GetFilePath(), ini_file);
   current_settings_->Save();

   // CRTC Type
   sprintf ( tmp_buffer,  "%i", GetCRTC()->type_crtc_);
   configuration_manager_->SetConfiguration(config_name, "CRTC", tmp_buffer, ini_file);


   // Display
   int scanlines = GetVGA()->GetScanlines ( );
   sprintf ( tmp_buffer,  "%i", scanlines);
   configuration_manager_->SetConfiguration(config_name, "SCANLINES", tmp_buffer, ini_file);

   // Snapshot quick load/save
   configuration_manager_->SetConfiguration(config_name, "QuickSnap", tmp_buffer, ini_file);

   emulator_settings_.Save(ini_file);

   // Other features...

}

void EmulatorEngine::LoadConfiguration(const char* config_name_file, SugarboxInitialisation* init)
{
   delete current_settings_;
   current_settings_ = MachineSettings::CreateSettings(configuration_manager_, config_name_file);
   if (current_settings_ == nullptr)
   {
      current_settings_ = new MachineSettings();
      current_settings_->Init(configuration_manager_);
   }

   current_settings_->Load();

   // Update with init.
   if (init != nullptr && !init->_cart_inserted.empty()) 
   {
      current_settings_->SetDefaultCartridge(init->_cart_inserted.string().c_str());
   }

   ChangeConfig(current_settings_);
}

void EmulatorEngine::LoadConfiguration  (const char* config_name, const char* ini_file, SugarboxInitialisation* init)
{
   if (configuration_manager_ == nullptr) return;
   char tmp_buffer [MAX_SIZE_BUFFER ];

   configuration_manager_->GetConfiguration(config_name, "LimitSpeed", "Y", tmp_buffer, MAX_SIZE_BUFFER, ini_file);
   SpeedLimit speed_limit;
   if ( tmp_buffer[0] == 'F') speed_limit = E_FULL;
   else if ( tmp_buffer[0] == 'V') speed_limit = E_VBL ;
   else if (tmp_buffer[0] == 'N') { speed_limit = E_FULL; }  // Old way
   else if (tmp_buffer[0] == 'S') speed_limit = E_SOUND;
   else if (tmp_buffer[0] == 'G') speed_limit = E_SOUND_AND_VBL;
   else speed_limit = E_CUSTOM;
   SetSpeedLimit(speed_limit);

   // Custom speed, in percent (the other limits run at 100%)
   if (speed_limit == E_CUSTOM)
   {
      configuration_manager_->GetConfiguration(config_name, "Speed", "100", tmp_buffer, MAX_SIZE_BUFFER, ini_file);
      SetSpeed(atoi(tmp_buffer));
   }

   configuration_manager_->GetConfiguration(config_name, "FD1_Path", "", tmp_buffer, MAX_SIZE_BUFFER, ini_file);
   if ( strlen(tmp_buffer) > 0)
   {
      fd1_path_ = tmp_buffer;
      LoadDisk (fd1_path_.c_str(), 0);
   }
   configuration_manager_->GetConfiguration(config_name, "FD2_Path", "", tmp_buffer, MAX_SIZE_BUFFER, ini_file);
   if ( strlen(tmp_buffer) > 0)
   {
      fd2_path_ = tmp_buffer;
      LoadDisk (fd2_path_.c_str(), 1);
   }

   // Configuration
   fs::path path_cfg = "CONF";

   if (init != nullptr && init->_hardware_configuration.size() > 0)
   {
      std::string cfg = init->_hardware_configuration;
      if (cfg.size() < 4 || cfg.substr(cfg.size() - 4) != ".cfg")
         cfg += ".cfg";
      path_cfg /= cfg;
   }
   else
   {
      path_cfg /= "CPC6128PLUSEN.cfg";
      configuration_manager_->GetConfiguration(config_name, "Machine_Settings", path_cfg.string().c_str(), tmp_buffer, MAX_SIZE_BUFFER, ini_file);
      path_cfg = tmp_buffer;
   }
   LoadConfiguration(path_cfg.string().c_str(), init);

   emulator_settings_.Load(ini_file);
   UpdateFromSettings();

   // CRTC
   /*GetPrivateProfileString (config_name, _T("CRTC"), _T("1"), tmp_buffer, MAX_SIZE_BUFFER , ini_file);
   _stscanf_s (tmp_buffer, _T("%i"), &crtc_.m_TypeCRTC );
   */
   // Display
   int scanlines;
   configuration_manager_->GetConfiguration(config_name, "SCANLINES", "1", tmp_buffer, MAX_SIZE_BUFFER, ini_file);
   sscanf (tmp_buffer, "%i", &scanlines );
   GetVGA()->SetScanlines(scanlines);

   // Snapshot quick load/save
   configuration_manager_->GetConfiguration(config_name, "QuickSnap", "", tmp_buffer, MAX_SIZE_BUFFER, ini_file);
   quick_sna_path_ = tmp_buffer;
   quick_sna_available_ = quick_sna_path_.size()>0;

}

///////////////////////////////////////////////////
// Demarrage et boucle principale
///////////////////////////////////////////////////

void EmulatorEngine::Reinit ()
{
   //UpdateComputer ();
   // todo : update computer
   OnOff ();
}

void EmulatorEngine::OnOff ()
{
   motherboard_.OnOff();
   // Rebuilds the machine from its settings (ROMs, RAM, chips): this clears the RAM too
   UpdateComputer(true);
   RestartAfterReset();
}

void EmulatorEngine::Reset ()
{
   // Same machine, so no UpdateComputer : it would clear the RAM
   motherboard_.Reset();
   RestartAfterReset();
}

void EmulatorEngine::RestartAfterReset()
{
   multiface_stop_ = false;

   GetPSG()->Reset ();
   GetSig()->Reset ();

   display_->Reset();
   // /RESET of the expansion connector
   motherboard_.GetExpansionPort()->Reset();

   time_elapsed_ = std::chrono::steady_clock::now();
   time_computed_ = 0;

   paste_available_ = false;
}

void EmulatorEngine::ResetPlus()
{
   // todo
 /*  multiface_stop_ = false;

   GetMem()->Initialisation();
   GetPSG()->Reset();

   m_Sig.Reset();

   display_->Reset();
   for (int i = 0; i < m_Sig.m_NbExpansionPlugged; i++)
   {
      m_Sig.m_ExpList[i]->Reset();
   }

   TimeElapsed = 0;
   paste_available_ = false;*/
   OnOff();

}

void EmulatorEngine::SetBreakpointHandler ( IBreakpoint* bp )
{
   motherboard_.SetGenericBreakpoint(bp);
}

void EmulatorEngine::CleanBreakpoints()
{
   motherboard_.CleanBreakpoints();
}


void EmulatorEngine::AddBreakpoint ( unsigned short addr)
{
   motherboard_.AddBreakpoint(addr);
}

void EmulatorEngine::ChangeBreakpoint ( unsigned short  oldBP, unsigned short newBP )
{
   motherboard_.ChangeBreakpoint(oldBP, newBP);
}

void EmulatorEngine::RemoveBreakpoint ( unsigned short addr)
{
   motherboard_.RemoveBreakpoint(addr);
}

bool EmulatorEngine::HasBreakpoint ( unsigned short addr)
{
   return motherboard_.HasBreakpoint(addr);
}

void EmulatorEngine::SetSpeed(int speed)
{
   // A null speed would make HandleSyncro wait for all the emulated time
   if (speed > 0)
   {
      speed_ = speed;
   }
}

void EmulatorEngine::SetSpeedLimit (SpeedLimit speedLimit )
{
   speed_limit_ = speedLimit;
   switch (speed_limit_)
   {
   case E_SOUND_AND_VBL:
      // One clock : the emulated frames, paced on the real time. The screen (variable refresh rate)
      // follows the frames, the sound follows by a slight resampling. Nothing waits on the sound,
      // nor on the display : a late display drops a frame, it does not stall the emulation (and
      // the sound).
      speed_ = 100;
      display_->SyncOnFrame(false);
      sound_mixer_.SyncOnSound(false);
      sound_mixer_.SetDynamicRate(true);
      frame_pacer_.SetActive(true);
      break;
   case E_SOUND:
      speed_ = 100;
      display_->SyncOnFrame(false);
      sound_mixer_.SyncOnSound(true);
      sound_mixer_.SetDynamicRate(false);
      frame_pacer_.SetActive(false);
      break;
   case E_VBL:
      speed_ = 100;
      display_->SyncOnFrame(true);
      sound_mixer_.SyncOnSound(false);
      sound_mixer_.SetDynamicRate(false);
      frame_pacer_.SetActive(false);
      break;
   default:
      display_->SyncOnFrame(false);
      sound_mixer_.SyncOnSound(false);
      sound_mixer_.SetDynamicRate(false);
      frame_pacer_.SetActive(false);
      break;
   }
}

#define TARGET_RESOLUTION 1         // 1-millisecond target resolution

void EmulatorEngine::HandleActions()
{
   // Anything to load ?
   // SNR
   // BIN
   if (bin_to_load_)
   {
      bin_to_load_ = false;
      LoadBinInt(bin_to_load_path_.c_str());
   }

   // Expansion action ?
   if (multiface_stop_)
   {
      multiface_stop_ = false;
      // Multiface 2 action
      motherboard_.GetMultiface()->Stop();
   }
}

void EmulatorEngine::HandlePaste(bool before)
{
   if (before)
   {
      // Anything to paste ? - Only after keyboard and basic is up to date....
      if ((paste_size_ > 0) && (paste_available_) && (paste_wait_time_ == 0) && (paste_vkey_ == 0))
      {
         // Press the key
         paste_vkey_ = paste_buffer_[paste_count_];
         if (paste_vkey_ != 0)
         {
            GetKeyboardHandler()->CharPressed(paste_vkey_);
            paste_wait_time_ = 160000;
         }
         else
         {
            --paste_size_;
            ++paste_count_;
         }
      }
   }
   else
   {
      if ((paste_size_ > 0) && (paste_available_) && (paste_wait_time_ == 0) && (paste_vkey_ != 0))
      {
         // Release the key, and move on
         GetKeyboardHandler()->CharReleased(paste_buffer_[paste_count_++]);
         paste_vkey_ = 0;
         --paste_size_;
         paste_wait_time_ = 200000;
      }
   }
}

void EmulatorEngine::HandleSnapshots()
{
   if (do_snapshot_)
   {
      if (GetProc()->machine_cycle_ == Z80::M_FETCH && GetProc()->t_ == 1)
      {
         GetProc()->stop_on_fetch_ = old_stop_on_fetch_;

         if (sna_handler_.SaveSnapshot(snapshot_file_.c_str()))
         {
            // We have to stop on :
            // - FETCH, first T cycle.
            quick_sna_available_ = true;
            quick_sna_path_ = snapshot_file_;
            do_snapshot_ = false;
         }
      }
   }

   if (sna_to_load_)
   {
      LoadSnapshotDelayed();
      sna_to_load_ = false;
   }
}

void EmulatorEngine::HandleSyncro(int run_time)
{
   // Increase total time
   time_computed_ += run_time / 4000;

   // Wait if needed
   //TimeElapsedEnd = GetTickCount ();
   std::chrono::time_point<std::chrono::steady_clock> time_elapsed_end = std::chrono::steady_clock::now();
   std::chrono::milliseconds real_time;// = std::chrono::duration_cast<std::chrono::milliseconds> (time_elapsed_end - time_elapsed_);
   if (time_elapsed_end > time_elapsed_)
      real_time = std::chrono::duration_cast<std::chrono::milliseconds> (time_elapsed_end - time_elapsed_);
   else
      real_time = std::chrono::milliseconds(0);

   //unsigned long long real_time = time_elapsed_end - TimeElapsed;
   //unsigned long long baserealTime_L = real_time ;

   // Various wait : 
   // VBL : Wait for Vertical Blank
   // Sound : Wit until there is one chunk of osund
   // percent : do it the old way

   //if (!display_->IsWaitHandled())
   switch (speed_limit_)
   {
   case E_VBL:
      // Wait next VBL - Done during VSync function
      break;
   case E_FULL:
      break;
   case E_SOUND_AND_VBL:
      // Each frame is paced by the monitor. A slice without any frame (no vertical sync from the
      // monitor) is paced here, so the emulation never runs unthrottled.
      if (frame_pacer_.TakeFrameCount() == 0)
      {
         const unsigned int elapsed_us = GetMonitor()->TakeElapsedTime();
         frame_pacer_.Wait(elapsed_us != 0 ? elapsed_us : run_time / 4);
      }
      time_elapsed_end = std::chrono::steady_clock::now();
      if (time_elapsed_end > time_elapsed_)
         real_time = std::chrono::duration_cast<std::chrono::milliseconds> (time_elapsed_end - time_elapsed_);
      else
         real_time = std::chrono::milliseconds(0);
      break;
   case E_SOUND:
      // Sound sync is done is the sound mixer part. 
      sound_mixer_.SyncWithSound();
      // Then... wait a bit !
      time_elapsed_end = std::chrono::steady_clock::now();
      if (time_elapsed_end > time_elapsed_)
         real_time = std::chrono::duration_cast<std::chrono::milliseconds> (time_elapsed_end - time_elapsed_);
      else
         real_time = std::chrono::milliseconds(0);
      [[fallthrough]];
   case E_CUSTOM:
      real_time = real_time * speed_ / 100;
      if (std::chrono::milliseconds(time_computed_) > real_time)
      {
         // Standard
         if ((std::chrono::milliseconds(time_computed_) - real_time) > std::chrono::milliseconds(10))
         {
            std::this_thread::sleep_for(std::chrono::microseconds((std::chrono::milliseconds(time_computed_) - real_time)));
         }
      }
      break;
   }

   std::chrono::milliseconds base_realtime = real_time;
   if (base_realtime.count() != 0)
   {
      speed_percent_ = (unsigned int)(time_computed_ * 100 / base_realtime.count());
   }
   else
   {
      speed_percent_ = 1000;
   }


   // Renew the total elapsed time (every 5 seconds)
   if (paste_wait_time_ > 0)
   {

      paste_wait_time_ -= run_time;
      if (paste_wait_time_ < 0)  paste_wait_time_ = 0;
   }

   if (time_computed_ > 2000)
   {
      //--paste_wait_time_;
      paste_available_ = true;
      //TimeElapsed = 0;
      time_elapsed_ = std::chrono::steady_clock::now();
      time_computed_ = 0;

   }
}

// Run in normal mode (no debug)
void EmulatorEngine::RunFullSpeed()
{
   int run_time = 0;

   // Any actions to handle ?
   HandleActions();
   HandlePaste(true);
   motherboard_.run_ = true;

   run_time = time_slice_ * 4000;
   //if (motherboard_.IsPLUS())
   if (current_settings_->TapePlugged())
   {
      if (current_settings_->FDCPlugged())
      {
         if (!motherboard_.HasClockedDevices())
         {
            motherboard_.StartOptimizedPlus<true, true, false>(run_time);
         }
         else
         {
            motherboard_.StartOptimizedPlus<true, true, true>(run_time);
         }

      }
      else
      {
         if (!motherboard_.HasClockedDevices())
         {
            motherboard_.StartOptimizedPlus<true, false, false>(run_time);
         }
         else
         {
            motherboard_.StartOptimizedPlus<true, false, true>(run_time);
         }

      }

   }
   else
   {
      if (current_settings_->FDCPlugged())
      {
         if (!motherboard_.HasClockedDevices())
         {
            motherboard_.StartOptimizedPlus<false, true, false>(run_time);
         }
         else
         {
            motherboard_.StartOptimizedPlus<false, true, true>(run_time);
         }

      }
      else
      {
         if (!motherboard_.HasClockedDevices())
         {
            motherboard_.StartOptimizedPlus<false, false, false>(run_time);
         }
         else
         {
            motherboard_.StartOptimizedPlus<false, false, true>(run_time);
         }

      }
   }

   HandleSnapshots();
   HandlePaste(false);
   HandleSyncro(run_time);

}

EmulatorEngine::DebugRunResult EmulatorEngine::RunDebugMode(unsigned int nb_opcode_to_run)
{
   GetProc()->stop_on_fetch_ = true;
   // Clear any pre-existing instruction boundary so DebugOpcodes doesn't
   // immediately count it as "one instruction executed" before actually ticking.
   GetProc()->new_instruction_ = false;
   //
   DebugRunResult result = DBG_OPCODE_END;
   int run_time = 0;

   HandleActions();
   HandlePaste(true);

   run_time = motherboard_.DebugOpcodes (nb_opcode_to_run);

   // 
   if (!motherboard_.run_)
   {
      display_->VSync(true);
   }

   HandleSnapshots();
   HandlePaste(false);
   HandleSyncro(run_time);

   return result;
}

// Runs exactly nb_cycles 4 MHz ticks, with the scheduler specialised for the
// plugged components. The components carry their pending time to the next call,
// so successive calls are equivalent to one long run.
void EmulatorEngine::RunOptimized(unsigned int nb_cycles)
{
   const bool tape = current_settings_->TapePlugged();
   const bool fdc = current_settings_->FDCPlugged();
   const bool expansions = motherboard_.HasClockedDevices();

   if (tape)
   {
      if (fdc)
         expansions ? motherboard_.StartOptimizedPlus<true, true, true>(nb_cycles) : motherboard_.StartOptimizedPlus<true, true, false>(nb_cycles);
      else
         expansions ? motherboard_.StartOptimizedPlus<true, false, true>(nb_cycles) : motherboard_.StartOptimizedPlus<true, false, false>(nb_cycles);
   }
   else
   {
      if (fdc)
         expansions ? motherboard_.StartOptimizedPlus<false, true, true>(nb_cycles) : motherboard_.StartOptimizedPlus<false, true, false>(nb_cycles);
      else
         expansions ? motherboard_.StartOptimizedPlus<false, false, true>(nb_cycles) : motherboard_.StartOptimizedPlus<false, false, false>(nb_cycles);
   }
}

// Headless run of an exact emulated duration (scripts, tests) : the pending
// actions and snapshots are handled as in RunTimeSlice, but nothing waits for
// the real time.
void EmulatorEngine::RunCycles(unsigned int nb_cycles)
{
   GetProc()->stop_on_fetch_ = true;
   old_stop_on_fetch_ = true;
   HandleActions();
   motherboard_.run_ = true;
   RunOptimized(nb_cycles);
   HandleSnapshots();
}

// Old run routine.
int EmulatorEngine::RunTimeSlice (bool bNotDbg )
{
   int ret = 0;

   GetProc()->stop_on_fetch_ = true;
   old_stop_on_fetch_ = true; // In case of snapshot asked

   HandleActions();
   HandlePaste(true);

   int run_time = 0;
   // 1ms is 4 000 tick
   if(bNotDbg)
   {
      motherboard_.run_ = true;

      run_time = time_slice_ * 4000;
      RunOptimized(run_time);
   }
   else
   {

      run_time = motherboard_.DebugNew(time_slice_ * 4000);

      if (!motherboard_.run_)
      {
         display_->VSync(true);
         // Breakpoint fired ?
         // Number of opcode reached ?
         ret = 1;
      }
   }
   HandleSnapshots();
   HandlePaste(false);
   HandleSyncro(run_time);

   return ret;
}

void EmulatorEngine::Paste (const char* command)
{
   // Copy the remaining buffer to begining of buffer
   char tmp_buffer[4096];

   strncpy ( tmp_buffer, &paste_buffer_[paste_count_], paste_size_);

   memcpy (paste_buffer_, tmp_buffer, paste_size_);
   paste_count_ = 0;

   const unsigned int paste_command = strlen(command);
   for (unsigned int i = 0; i < paste_command && paste_size_ < 4096; i++)
   {
      if ( command[i] != '\0')
         paste_buffer_[paste_size_++] = command[i];
   }

}

void EmulatorEngine::SetPlus(bool plus)
{
   motherboard_.SetPlus(plus);
}

void EmulatorEngine::ChangeConfig(MachineSettings* current_settings)
{
   // todo : update computer
   current_settings_ = current_settings;
   UpdateComputer();
   ApplyPeripherals();
}

void EmulatorEngine::ApplyPeripherals()
{
   // What the machine settings plug into each connector (left as is when already in place). Only when the settings
   // change : switching the CPC off and on does not unplug anything, a device plugged since stays plugged.
   motherboard_.SetExpansionChain(current_settings_->GetExpansionChain());
   motherboard_.SetPrinterDevice(current_settings_->GetPrinterDevice());
   motherboard_.SetJoystickDevice(JoystickPort::kCom1, current_settings_->GetJoystickDevice(0));
   motherboard_.SetJoystickDevice(JoystickPort::kCom2, current_settings_->GetJoystickDevice(1));
   motherboard_.SetAuxDevice(current_settings_->GetAuxDevice());
   // Every setting of every device, plugged or not (a device keeps its settings while unplugged)
   for (IDevice* device : motherboard_.AllDevices())
   {
      const IDevice::Setting* settings = nullptr;
      const int count = device->Settings(&settings);
      for (int i = 0; i < count; i++)
      {
         const std::string value = current_settings_->GetDeviceSetting(device->Id(), settings[i].key, settings[i].default_value);
         // A file or a medium already in place is not read or opened again
         if ((settings[i].type == IDevice::Setting::Type::File || settings[i].type == IDevice::Setting::Type::Folder
              || settings[i].type == IDevice::Setting::Type::Image)
             && value == device->GetSetting(settings[i].key))
            continue;
         SetDeviceSetting(device->Id(), settings[i].key, value);
      }
   }
}

namespace
{
   // Largest file a device setting reads (a ROM, a disc image of a card...)
   constexpr std::uintmax_t kMaxDeviceFileSize = 64 * 1024 * 1024;
}

bool EmulatorEngine::SetDeviceSetting(const std::string& id, const std::string& key, const std::string& value)
{
   const std::vector<IDevice*> devices = motherboard_.FindDevices(id);
   if (devices.empty())
      return false;
   const IDevice::Setting* setting = devices.front()->FindSetting(key);
   if (setting == nullptr)
      return false;

   if (setting->type == IDevice::Setting::Type::Folder || setting->type == IDevice::Setting::Type::Image)
   {
      // A medium : a folder (files) or an image (sectors), relative to the base directory. One per device : two
      // devices with the same identifier (none so far) would each open their own.
      fs::path resolved = fs::u8path(value);
      if (!value.empty() && resolved.is_relative() && directories_ != nullptr)
         resolved = fs::u8path(directories_->GetBaseDirectory()) / resolved;
      bool ok = true;
      for (IDevice* device : devices)
      {
         std::unique_ptr<IHostStorage> storage;
         if (!value.empty())
         {
            if (setting->type == IDevice::Setting::Type::Folder)
            {
               std::unique_ptr<HostFolderStorage> folder(new HostFolderStorage(resolved.u8string()));
               if (folder->IsValid()) storage = std::move(folder);
            }
            else
            {
               std::unique_ptr<HostImageStorage> image(new HostImageStorage(resolved.u8string()));
               if (image->IsValid()) storage = std::move(image);
            }
         }
         // A medium that cannot be opened removes the previous one
         if (!value.empty() && storage == nullptr)
         {
            device->SetStorageSetting(key, std::string(), nullptr);
            ok = false;
         }
         else
         {
            ok = device->SetStorageSetting(key, value, std::move(storage)) && ok;
         }
      }
      return ok;
   }

   if (setting->type != IDevice::Setting::Type::File)
   {
      bool ok = true;
      for (IDevice* device : devices)
         ok = device->SetSetting(key, value) && ok;
      return ok;
   }

   // File : read here, the device only gets the content
   std::vector<unsigned char> content;
   bool read = value.empty();
   if (!value.empty())
   {
      fs::path file = fs::u8path(value);
      if (file.is_relative())
      {
         fs::path base = (directories_ != nullptr) ? fs::path(directories_->GetBaseDirectory()) : fs::path();
         file = base / ROMPath / file;
      }
      std::error_code error;
      const std::uintmax_t size = fs::file_size(file, error);
      if (!error && size > 0 && size <= kMaxDeviceFileSize)
      {
         std::ifstream stream(file, std::ios::binary);
         content.resize(static_cast<size_t>(size));
         read = stream.read(reinterpret_cast<char*>(content.data()), static_cast<std::streamsize>(size)).good();
      }
   }
   bool ok = read;
   for (IDevice* device : devices)
   {
      // A file not read removes the previous one : the device does not keep a content its setting no longer names
      if (read && !content.empty())
         ok = device->SetFileSetting(key, value, content.data(), content.size()) && ok;
      else
         device->SetFileSetting(key, std::string(), nullptr, 0);
   }
   return ok;
}

void EmulatorEngine::StoreDeviceSettings()
{
   if (current_settings_ == nullptr)
      return;
   for (IDevice* device : motherboard_.AllDevices())
   {
      const IDevice::Setting* settings = nullptr;
      const int count = device->Settings(&settings);
      for (int i = 0; i < count; i++)
         current_settings_->SetDeviceSetting(device->Id(), settings[i].key, device->GetSetting(settings[i].key));
   }
}

bool EmulatorEngine::LoadRomBoardSocket(int socket, const std::string& path)
{
   return SetDeviceSetting("rom_board", "Socket_" + std::to_string(socket & (RomBoard::kNbSockets - 1)), path);
}

bool EmulatorEngine::IsQuickSnapAvailable ()
{
   return quick_sna_available_;
}

bool EmulatorEngine::LoadSnapshot(const char* path_file)
{
   sna_path_to_load_ = path_file;
   sna_to_load_ = true;
   return true;
}

bool EmulatorEngine::LoadSnapshotNow(const char* path_file)
{
   // Immediate synchronous load — does not use the deferred flag mechanism
   // (which requires HandleSnapshots() to run, unavailable in DBG_BREAK state).
   sna_path_to_load_ = path_file;
   return LoadSnapshotDelayed();
}

bool EmulatorEngine::LoadSnapshotDelayed()
{
   if ( sna_handler_.LoadSnapshot (sna_path_to_load_.c_str()))
   {
      quick_sna_available_ = true;
      quick_sna_path_ = sna_path_to_load_;
      GetMonitor()->RecomputeAllColors ();

      return true;
   }
   else
   {
      return false;
   }
}

bool EmulatorEngine::SaveSnapshotNow(std::vector<unsigned char>& out)
{
   // Immediate synchronous save — does not use the deferred flag mechanism,
   // which needs HandleSnapshots() and so a whole time slice. A snapshot only
   // describes the machine on an instruction boundary; new_instruction_ marks
   // one, while M_FETCH/t_==1 does not (Opcode_CB/ED/DD/FD set it to fetch a
   // prefixed opcode's second byte).
   if (!GetProc()->new_instruction_)
   {
      bool old_stop_on_fetch = GetProc()->stop_on_fetch_;
      GetProc()->stop_on_fetch_ = true;

      unsigned int nb_opcodes = 1;
      motherboard_.DebugOpcodes(nb_opcodes);

      GetProc()->stop_on_fetch_ = old_stop_on_fetch;
   }

   return sna_handler_.SaveSnapshot(out);
}

bool EmulatorEngine::SaveSnapshot (const char* path_file)
{
   do_snapshot_ = true;
   snapshot_file_ = path_file;
   old_stop_on_fetch_ = GetProc()->stop_on_fetch_;
   GetProc()->stop_on_fetch_ = true;
   return true;
}


bool EmulatorEngine::QuickLoadsnapshot ()
{
   if (quick_sna_available_)
   {
      if ( LoadSnapshot (quick_sna_path_.c_str()) )
      {
         return true;
      }
      else
      {
         quick_sna_available_ = false;
      }
   }
   return false;
}

bool EmulatorEngine::QuickSavesnapshot ()
{
   if (quick_sna_available_)
   {
      if ( SaveSnapshot (quick_sna_path_.c_str()) )
      {
         return true;
      }
      else
      {
         quick_sna_available_ = false;
      }
   }
   return false;
}

void EmulatorEngine::SaveDisk (int drive)
{
   GetFDC()->WriteDisk ( drive );
}

void EmulatorEngine::SaveDiskAs (int drive, const char* file_path, const FormatType* format_type)
{
   if (IsDiskPresent ( drive ))
   {
      GetFDC()->WriteDiskAs ( drive, file_path, format_type);
   }
}

bool EmulatorEngine::IsDiskPresent ( int drive )
{
   return GetFDC()->IsDiskPresent ( drive );
}

void EmulatorEngine::Resync()
{
   motherboard_.Resync();
}
bool EmulatorEngine::LoadBin(const char* path_file)
{
   bin_to_load_path_ = path_file;
   bin_to_load_ = true;
   return true;
}

bool EmulatorEngine::LoadBinInt(unsigned char* buffer, unsigned int size)
{
   // Header ? check the CRC
   if (size < 128) return false;

   unsigned int crc = 0;
   for (int i = 0; i < 67; i++)
   {
      crc += buffer[i];
   }
   if (((crc & 0xFF) == buffer[67])
      && (((crc >> 8) & 0xFF) == buffer[68])
      && (((buffer[18] >> 1) & 0x7) == 1)
      )
   {
      // AMSDOS Header:
      // Extract user
      // Extract file name
      // File type
      // Length
      unsigned int length = buffer[64] +
         (buffer[65] << 8) +
         (buffer[66] << 16);

      // Location
      // Entry adress
      if (length + 128 < size) return false;

      unsigned short addr = buffer[21] + (buffer[22] << 8);
      unsigned char *dest = motherboard_.GetRamBuffer();
      for (unsigned int i = 0; i < length; i++)
      {
         dest[addr + i] = buffer[128+i];
      }
      // Set run programm at bF00
      // LD C, &FF
      dest[0xBF00] = 0x0e;
      dest[0xBF01] = 0xFF;
      // LD, HL, base_program
      dest[0xBF02] = 0x21;
      dest[0xBF03] = addr&0xFF;
      dest[0xBF04] = (addr>>8)&0xFF;
      // MC_START_PROGRAM (JP &BD16)
      dest[0xBF05] = 0xC3;
      dest[0xBF06] = 0x16;
      dest[0xBF07] = 0xBD;

      GetProc()->pc_ = 0xBF00;
      GetProc()->ReinitProc();

      return true;
   }
   else
   {
      return false;
   }
}

bool EmulatorEngine::LoadBinInt (const char* path_file)
{
   // Load AMSDOS file
   bool return_value= false;
   FILE * file;

   if (fopen_s (&file, path_file, "rb") == 0)
   {
      fseek(file, 0, SEEK_END);
      long size = ftell(file);
      rewind(file);

      unsigned char * buffer = new unsigned char[size];

      if (fread(buffer, 1, size, file) == static_cast<size_t>(size))
      {
         return_value= LoadBinInt(buffer, size);
      }
      else
      {
         return_value= false;
      }
      delete[]buffer;

      fclose(file);
   }

   return return_value;
}

void EmulatorEngine::LoadRom(int rom_number, const char* path)
{
   FILE* file_rom = nullptr;
   if (fopen_s(&file_rom, path, "rb") == 0 && file_rom != nullptr)
   {
      fseek(file_rom, 0, SEEK_END);
      unsigned int lSize = ftell(file_rom);
      fseek(file_rom, 0, SEEK_SET);

      if (lSize > 0xffff)
      {
         fclose(file_rom);
      }
      else
      {
         // A ROM bank is 16 KB : a bigger file gives its first 16 KB, a smaller one is padded with 0
         Memory::RamBank rom = {};
         const size_t to_read = std::min<size_t>(lSize, sizeof(rom));
         const size_t read_size = fread(rom, 1, to_read, file_rom);
         fclose(file_rom);
         if (read_size == to_read)
         {
            if (rom_number==-1)
               GetMem()->LoadLowerROM(rom, sizeof(rom));
            else
               GetMem()->LoadROM(rom_number, rom, sizeof(rom));
         }
      }
   }
}

void EmulatorEngine::UpdateComputer(bool no_cart_reload)
{
   fs::path path;

   GetMem()->InitMemory();

   // Update RAM todo
   GetMem()->SetRam(current_settings_->GetRamCfg());

   // Update ROM todo
   if (directories_ != nullptr)
   {
      path = directories_->GetBaseDirectory();
   }
   path /= ROMPath;
   fs::path rom_path = path;
   path /= current_settings_->GetLowerRom();
   LoadRom(-1, path.string().c_str());

   GetKeyboardHandler()->LoadKeyboardMap(current_settings_->GetKeyboardConfig() );
   
   for (int i = 0; i < 256; i++)
   {
      const char* rom_path_str = current_settings_->GetUpperRom(i);
      if (rom_path_str == nullptr)
      {
         GetMem()->ClearRom(i);
      }
      else
      {
         path = rom_path;
         path /= rom_path_str;
         LoadRom(i, path.string().c_str());
      }
   }
   
   // Hardware
   GetCRTC()->DefinirTypeCRTC(current_settings_->GetCRTCType());
   SetPAL(current_settings_->PALPlugged());
   SetFDCPlugged(current_settings_->FDCPlugged());


   // PLUS Machine ?todo
   unsigned int hardware_type = current_settings_->GetHardwareType();
   SetMachineType(hardware_type);
   if (hardware_type == MachineSettings::PLUS_6128
      || hardware_type == MachineSettings::PLUS_464
      || hardware_type == MachineSettings::GX400)
   {
      SetPlus(true);
      if (no_cart_reload == false)
      {
         // The cartridge named by a machine settings file is relative to the
         // base directory, like the ROMs above, not to the current directory.
         // A settings file written on Windows separates with '\' (CART\Sonic.cpr) : not a separator elsewhere,
         // the cartridge would not be found. '/' is one everywhere.
         std::string cartridge_path(current_settings_->GetDefaultCartridge());
         std::replace(cartridge_path.begin(), cartridge_path.end(), '\\', '/');
         fs::path cartridge(cartridge_path);
         if (cartridge.is_relative() && directories_ != nullptr)
         {
            cartridge = fs::path(directories_->GetBaseDirectory()) / cartridge;
         }
         LoadCpr(cartridge.string().c_str());
      }
   }
   else
   {
      SetPlus(false);
   }
}

void EmulatorEngine::SetSettings(EmulatorSettings& emulator_settings)
{
   emulator_settings_ = emulator_settings;
   UpdateFromSettings();
}

void EmulatorEngine::UpdateFromSettings()
{
   // Reinitialize settings
   InitSound(emulator_settings_.GetSound());
   // 
}
