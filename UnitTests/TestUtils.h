#pragma once
#include <cstdlib> 

#include <iostream>
#include <functional>
#include <stdio.h>
#include "Machine.h"
#include "Display.h"
#include "TestWorkspace.h"
#include <filesystem>

#ifdef WIN32
#include <windows.h>
#endif

// SCR_COMPARE  = true: Compare screenshot
#define NO_INIT_SCREENSHOT

#define  SCR_COMPARE true

/////////////////////////////////////////////////////////////
/// Helper functions

bool CompareDisks(IDisk *d1, IDisk* d2, std::string p1);
bool CompareTape(std::string p1);

bool InitBinary(const char* conf, const char* initfile, const char* binary_to_load, unsigned short addr_ok, unsigned short addr_ko, unsigned int tolerated_error = 0);
int LoadCprFromBuffer(Motherboard* motherboard, unsigned char* buffer, int size);

/////////////////////////////////////////////////////////////
/// Helper functions

class ConfigurationManager : public IConfiguration
{
public:

   ConfigurationManager();
   virtual ~ConfigurationManager();

   virtual void OpenFile(const char* config_file);
   virtual void CloseFile();

   virtual void SetConfiguration(const char* section, const char* cle, const char* valeur, const char* file);
   virtual void SetConfiguration(const char* section, const char* key, const char* value);

   virtual unsigned int GetConfiguration(const char* section, const char* cle, const char* default_value, char* out_buffer, unsigned int buffer_size, const char* file);
   virtual unsigned int GetConfiguration(const char* section, const char* cle, const char* default_value, char* out_buffer, unsigned int buffer_size);

   virtual unsigned int GetConfigurationInt(const char* section, const char* cle, unsigned int default_value, const char* file);
   virtual unsigned int GetConfigurationInt(const char* section, const char* cle, unsigned int default_value);

   virtual const char* GetFirstSection();
   virtual const char* GetNextSection();

   virtual const char* GetFirstKey(const char* section);
   virtual const char* GetNextKey();

protected:
   void Clear();

   struct data : std::map <std::string, std::string>
   {
      // Here is a little convenience method...
      bool iskey(const std::string& s) const
      {
         return count(s) != 0;
      }
   };

   typedef std::map <std::string, data* > ConfigFile;

   ConfigFile config_file_;
   std::string current_config_file_;
};

class FileLog : public ILog
{
public:
   FileLog(const char* file);
   virtual ~FileLog();

   virtual void WriteLog(const char* pLog);

   virtual void WriteLogByte(unsigned char pNumber);
   virtual void WriteLogShort(unsigned short pNumber);
   virtual void WriteLog(unsigned int pNumber);
   virtual void EndOfLine();
protected:
   FILE * f_;
};

#ifdef WIN32
class Log : public ILog
{
public:

   virtual void WriteLog(const char* pLog) { OutputDebugString(pLog); };
   virtual void WriteLogByte(unsigned char pNumber) { char buffer[16]; sprintf(buffer, " %2.2X", pNumber); OutputDebugString(buffer); }
   virtual void WriteLogShort(unsigned short pNumber) { char buffer[16]; sprintf(buffer, " %4.4X", pNumber); OutputDebugString(buffer);  }
   virtual void WriteLog(unsigned int pNumber) { char buffer[16]; sprintf(buffer, " %8.8X", pNumber); OutputDebugString(buffer); };
   virtual void EndOfLine() { OutputDebugString("\n"); };

};
#else
class Log : public ILog
{
public:

   virtual void WriteLog(const char* pLog) { };
   virtual void WriteLogByte(unsigned char pNumber) {  }
   virtual void WriteLogShort(unsigned short pNumber) {  }
   virtual void WriteLog(unsigned int pNumber) { };
   virtual void EndOfLine() { };

};
#endif
class SoundFactory : public ISoundFactory
{
   virtual ISound* GetSound(const char* pName) { return nullptr; };
   virtual const char* GetSoundName(ISound*) { return "Mock sound"; };

   virtual const char* GetFirstSoundName() { return nullptr; };
   virtual const char* GetNextSoundName() { return nullptr; };
};

class DirectoriesImp : public IDirectories
{
public:
   // The engine builds its ROM, keyboard map, tape and printer paths from this
   // one directory. It must not be ".": a test runs in its own directory, and
   // a missing ROM does not fail loudly, it leaves the CPU with nothing to run.
   virtual const char* GetBaseDirectory()
   {
      base_directory_ = TestWorkspace::FixtureRoot().string();
      return base_directory_.c_str();
   }

protected:
   std::string base_directory_;
};


class ICommand
{
public:
   // CommandList deletes its commands through this interface.
   virtual ~ICommand() = default;
   virtual bool Action(EmulatorEngine* machine) = 0;
};

class CommandAddBreakpoint : public ICommand
{
public:

   CommandAddBreakpoint(unsigned short bp) : bp_(bp)
   {
   }
   virtual bool Action(EmulatorEngine* machine) { machine->AddBreakpoint(bp_); return true; };
protected:
   unsigned short bp_;
};

class CommandEjectDisk : public ICommand
{
public:
   virtual bool Action(EmulatorEngine* machine) { machine->Eject(); return true; };

protected:

};
class CommandInsertDisk : public ICommand
{
public:
   CommandInsertDisk(const char* pathfile) :pathfile_(TestWorkspace::Fixture(pathfile)) {};
   virtual bool Action(EmulatorEngine* machine) { return machine->LoadDisk(pathfile_.string().c_str(), 0, false) == 0; };

protected:
   std::filesystem::path pathfile_;
};

class CommandRunCycles : public ICommand
{
public:

   CommandRunCycles(int nb_cycles) :nb_cycles_(nb_cycles)
   {
   }

   virtual bool Action(EmulatorEngine* machine)
   {
      for (int i = 0; i < nb_cycles_; i++)
      {
         machine->RunTimeSlice(true);
      }
      // If no condition, always true
      return true;
   }
protected:
   int nb_cycles_;
};


class CommandRunForBreakpoint : public ICommand
{
public:

   CommandRunForBreakpoint(unsigned short bp, int nb_cycles) :nb_cycles_(nb_cycles), bp_(bp)
   {
   }

   virtual bool Action(EmulatorEngine* machine)
   {
      machine->AddBreakpoint(bp_);
      for (int i = 0; i < nb_cycles_; i++)
      {
         machine->RunTimeSlice(false);

         // If Breakpoint, end loop
         if (machine->GetProc()->GetPC() == bp_)
            return true;
      }
      // No success condition ? error !
      return false;
   }
protected:
   int nb_cycles_;
   unsigned short bp_;
   std::function<bool(EmulatorEngine* machine)> lambda_;

};


class CommandRunToScreenshot : public ICommand
{
public:
   CommandRunToScreenshot(CDisplay * display, std::string filename, int nb_cycles_timeout) : display_(display), filename_(filename), nb_cycles_timeout_(nb_cycles_timeout)
   {

   }
   virtual bool Action(EmulatorEngine* machine)
   {
      if (!display_->InitScreenshotDetection(filename_.c_str())) return false;
      for (int i = 0; i < nb_cycles_timeout_; i++)
      {
         machine->RunTimeSlice(true);

         if (display_->IsScreenshotFound())
            return true;
      }


      return false;
   }
protected:
   CDisplay * display_;
   std::string filename_;
   int nb_cycles_timeout_;

};

class CommandSaveScreenshot : public ICommand
{
public:
   CommandSaveScreenshot(CDisplay * display, std::filesystem::path filename, bool verify) : display_(display), filename_(TestWorkspace::Fixture(filename.string())), verify_(verify)
   {

   }
   virtual bool Action(EmulatorEngine* machine)
   {
      // Get current screen
      // Verify or save ?
      if (verify_)
      {
         //return display_->CompareScreenshot(filename_.c_str());
         if (!display_->InitScreenshotDetection(filename_.string().c_str())) return false;
         // CPCCORE_TEST_RECORD_DIR : the picture at the start of the comparison window is saved there, same file name,
         // to become the new reference. Taken at the start, the comparison of the next run finds it even on an animated
         // screen ; the picture of CPCCORE_TEST_SAVE_DIR comes after the window, and is not always seen inside it.
         const char* record_dir = std::getenv("CPCCORE_TEST_RECORD_DIR");
         if (record_dir != nullptr && *record_dir != 0)
         {
            const std::filesystem::path out = std::filesystem::path(record_dir) / filename_.filename();
            display_->TakeScreenshot(out.string().c_str());
            while (display_->IsScreenshotTaken() == true)
               machine->RunTimeSlice(false);
            return false;
         }
         for (int i = 0; i < 100; i++)
         {
            machine->RunTimeSlice(true);

            if (display_->IsScreenshotFound())
               return true;
         }
         // CPCCORE_TEST_SAVE_DIR : the picture obtained instead of the reference is saved there, same file name
         const char* save_dir = std::getenv("CPCCORE_TEST_SAVE_DIR");
         if (save_dir != nullptr && *save_dir != 0)
         {
            const std::filesystem::path got = std::filesystem::path(save_dir) / filename_.filename();
            display_->TakeScreenshot(got.string().c_str());
            while (display_->IsScreenshotTaken() == true)
               machine->RunTimeSlice(false);
         }
         return false;
      }
      else
      {
         display_->TakeScreenshot(filename_.string().c_str());
         while (display_->IsScreenshotTaken() == true)
         {
            machine->RunTimeSlice(false);
         }
         //display_->ScreenshotToFile(filename_.c_str());
      }
      return true;
   }
protected:
   CDisplay * display_;
   std::filesystem::path filename_;
   bool verify_;

};

class CommandTrace : public ICommand
{
public:

   CommandTrace(std::function<bool(EmulatorEngine* machine)> lambda) : lambda_(lambda)
   {
   }

   virtual bool Action(EmulatorEngine* machine)
   {
      lambda_(machine);
      return true;
   }
protected:
   std::function<bool(EmulatorEngine* machine)> lambda_;
};

class CommandRunCyclesCondition : public ICommand
{
public:

   CommandRunCyclesCondition(int nb_cycles, std::function<bool(EmulatorEngine* machine)> lambda) :nb_cycles_(nb_cycles), lambda_(lambda)
   {
   }

   virtual bool Action(EmulatorEngine* machine)
   {
      for (int i = 0; i < nb_cycles_; i++)
      {
         machine->RunTimeSlice(false);

         // If Breakpoint, end loop
         if (lambda_(machine))
            return true;
      }
      // No success condition ? error !
      return false;
   }
protected:
   int nb_cycles_;
   std::function<bool(EmulatorEngine* machine)> lambda_;

};

class CommandKeyboard : public ICommand
{
public:
   CommandKeyboard(const char* command) :command_(command)
   {
   }

   virtual bool Action(EmulatorEngine* machine)
   {
      machine->Paste(command_.c_str());
      return true;
   }
protected:
   std::string command_;
};

class CommandScanCode : public ICommand
{
public:
   CommandScanCode(IKeyboard* pKeyHandler, unsigned short scancode, unsigned int pressed);
   
   virtual bool Action(EmulatorEngine* machine);

protected:

   static KeyboardHandler::RawToCPC raw_to_cpc_map_[SCANCODE_MAP_SIZE]; // 0x100 = extended key
   static unsigned char dead_key_[SCANCODE_MAP_SIZE];
   static unsigned char raw_to_functions_[SCANCODE_MAP_SIZE];

   static KeyboardHandler::RawToCPC raw_to_cpc_map_linux[SCANCODE_MAP_SIZE]; // 0x100 = extended key
   static unsigned char dead_key_linux[SCANCODE_MAP_SIZE];
   static unsigned char raw_to_functions_linux_[SCANCODE_MAP_SIZE];

   static bool init_convert_map_;
   static KeyboardHandler::Keymap keyboard_map_;
   static unsigned char keyboard_lines_[10];

   IKeyboard* pKeyHandler_;
   unsigned short scancode_;
   unsigned int pressed_;

};

class CommandJoystick : public ICommand
{
public:
   CommandJoystick(int joy, int action) : action_(action), joy_(joy)
   {
   }

   virtual bool Action(EmulatorEngine* machine)
   {
      machine->GetKeyboardHandler()->JoystickAction(joy_, action_);
      return true;
   }
protected:
   int action_;
   int joy_;
};

class CommandList
{
public:
   CommandList() {};
   virtual ~CommandList()
   {
      for (std::vector<ICommand*>::iterator it = command_list_.begin(); it != command_list_.end(); it++)
      {
         delete *it;
      }
   };

   void AddCommand(ICommand* cmd)
   {
      command_list_.push_back(cmd);
   }

   bool RunFirstCommand(EmulatorEngine* machine)
   {
      it_ = command_list_.begin();
      if (it_ != command_list_.end())
      {
         return (*it_++)->Action(machine);

      }
      else return false;
   }

   bool RunNextCommand(EmulatorEngine* machine)
   {
      if (it_ != command_list_.end())
      {
         return (*it_++)->Action(machine);
      }
      else return false;

   }

   bool IsFinished()
   {
      return (it_ == command_list_.end());
   }
protected:
   std::vector<ICommand*> command_list_;
   std::vector<ICommand*>::iterator it_;

};

class TestDump
{
public:
   TestDump()
   {
      machine_ = new EmulatorEngine();
   }
   virtual ~TestDump()
   {
      delete machine_;
   }

   bool Test(std::filesystem::path conf, std::filesystem::path initfile, std::filesystem::path dump_to_load, const char* run_command, CommandList* cmd_list, bool bFixedSpeed = true, int seed = 0x1337);


   DirectoriesImp dirImp;
   CDisplay display;
   Log log;
   SoundFactory soundFactory;
   EmulatorEngine* machine_;
};

class TestTape
{
public:
   TestTape()
   {
      machine_ = new EmulatorEngine();
   }
   virtual ~TestTape()
   {
      delete machine_;
   }

   bool Test(const char* conf, const char* initfile, const char* dump_to_load, const char* fic_to_scan,
      unsigned short addr, unsigned short opcode, const char* reg, int timeout, bool build);
   bool MoreTest(const char* fic_to_scan, unsigned short addr, unsigned short end_addr, const char* reg, int timeout, bool build);

   int RunTimeSlicesDbg(int nbSlices);
   unsigned short GetRegister(const char* pRegister);

   DirectoriesImp dirImp;
   CDisplay display;
   Log log;
   SoundFactory soundFactory;
   EmulatorEngine* machine_;
   ConfigurationManager conf_manager;

};

class KeyboardForTest : public IKeyboardHandler
{
public:
   KeyboardForTest() {};
   virtual ~KeyboardForTest() {};

   virtual void ValidateKeyboardMap() {};
   virtual unsigned char GetKeyboardMap(int index) { return 0xFF; }
   virtual void Init(bool* register_replaced) {}
   virtual void ForceKeyboardState(unsigned char key_states[10]) {};
};
