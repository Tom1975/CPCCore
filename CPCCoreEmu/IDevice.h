#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

// Complete type : the default SetStorageSetting below destroys the unique_ptr it receives (MSVC instantiates its
// destructor in the inline body)
#include "HostStorage.h"

// What every device of a connector says about itself (docs/PERIPHERALS.md in SugarboxV2, "Device description") :
// its identifier and name, a one line description, a category, the machines it can be used with, and the settings it
// declares. The machine settings, the frontends and the debug server read and write these settings without knowing
// the device : a new device adds its declaration, nothing else.
//
// The connector interfaces (IExpansionDevice, IPrinterDevice, IJoystickDevice, IAuxDevice) derive from it.
class IDevice
{
public:
   enum class Category
   {
      Sound,
      Storage,
      Memory,
      Input,
      Printer,
      Communication,
      Other
   };

   // Machines, one bit per MachineSettings::HardwareType (OLD_464 = bit 0 ... GX400 = bit 5)
   static constexpr unsigned int kMachine464 = 1u << 0;
   static constexpr unsigned int kMachine664 = 1u << 1;
   static constexpr unsigned int kMachine6128 = 1u << 2;
   static constexpr unsigned int kMachine464Plus = 1u << 3;
   static constexpr unsigned int kMachine6128Plus = 1u << 4;
   static constexpr unsigned int kMachineGx4000 = 1u << 5;
   static constexpr unsigned int kMachinesPlus = kMachine464Plus | kMachine6128Plus | kMachineGx4000;
   // The machines with an expansion and a printer connector (not the GX4000)
   static constexpr unsigned int kMachinesWithConnectors = kMachine464 | kMachine664 | kMachine6128 | kMachine464Plus
                                                           | kMachine6128Plus;
   static constexpr unsigned int kAllMachines = kMachinesWithConnectors | kMachineGx4000;
   static constexpr int kNbMachines = 6;

   static unsigned int MachineBit(int hardware_type)
   {
      return (hardware_type >= 0 && hardware_type < kNbMachines) ? (1u << hardware_type) : 0;
   }
   static const char* MachineName(int hardware_type)
   {
      static const char* kNames[kNbMachines] = { "CPC 464", "CPC 664", "CPC 6128", "464 Plus", "6128 Plus", "GX4000" };
      return (hardware_type >= 0 && hardware_type < kNbMachines) ? kNames[hardware_type] : "";
   }
   static const char* CategoryName(Category category)
   {
      switch (category)
      {
      case Category::Sound: return "sound";
      case Category::Storage: return "storage";
      case Category::Memory: return "memory";
      case Category::Input: return "input";
      case Category::Printer: return "printer";
      case Category::Communication: return "communication";
      default: return "other";
      }
   }

   // A setting the device declares. Its value is always a string, the same in the machine settings file (section
   // [<device id>], key 'key'), in the debug server and in the frontends :
   // - Bool : "0" or "1" ;
   // - Integer : decimal, from 'min' to 'max' ;
   // - Choice : one of 'choices' (values separated by '|') ;
   // - File : a path, relative to the ROM directory of the emulator or absolute, "" for none. The engine reads the
   //   file and hands its content to the device (SetFileSetting) : a device never opens a file itself.
   // - Folder : a folder of the host (relative to the base directory of the emulator, or absolute), "" for none ;
   //   Image : a disk image file of the host (same), "" for none. The engine opens it as a medium (IHostStorage,
   //   files for a folder, sectors for an image) and hands it to the device (SetStorageSetting).
   struct Setting
   {
      enum class Type
      {
         Bool,
         Integer,
         Choice,
         File,
         Folder,
         Image
      };

      const char* key;
      const char* label;
      Type type;
      const char* default_value;
      const char* help;
      int min;
      int max;
      const char* choices;     // Choice only
      const char* filter;      // File and Image : file name patterns, separated by ';' ("*.rom;*.bin")
   };

   virtual ~IDevice() = default;

   // Short identifier, stable across versions (configuration files, saved states).
   virtual const char* Id() const = 0;
   // Name shown to the user.
   virtual const char* Name() const = 0;
   // One line : what the device is and how it is used in the emulator.
   virtual const char* Description() const { return ""; }
   virtual Category GetCategory() const { return Category::Other; }
   // Machines the device works with (bits of MachineBit).
   virtual unsigned int Machines() const { return kMachinesWithConnectors; }
   bool WorksWith(int hardware_type) const { return (Machines() & MachineBit(hardware_type)) != 0; }

   // The settings the device declares (none by default).
   virtual int Settings(const Setting** settings) const
   {
      *settings = nullptr;
      return 0;
   }
   const Setting* FindSetting(const std::string& key) const
   {
      const Setting* settings = nullptr;
      const int count = Settings(&settings);
      for (int i = 0; i < count; i++)
         if (key == settings[i].key) return &settings[i];
      return nullptr;
   }
   // Value of a setting now (as written above). Unknown key : "".
   virtual std::string GetSetting(const std::string& /*key*/) const { return std::string(); }
   // Bool, Integer and Choice settings. False for an unknown key or a value out of range (nothing changed).
   virtual bool SetSetting(const std::string& /*key*/, const std::string& /*value*/) { return false; }
   // File settings : 'path' as given by the user, the content the engine read ('data' nullptr and 'size' 0 when the
   // path is "", the file removed). False when the device refuses the content.
   virtual bool SetFileSetting(const std::string& /*key*/, const std::string& /*path*/, const unsigned char* /*data*/,
                               size_t /*size*/)
   {
      return false;
   }
   // Folder and Image settings : 'path' as given by the user, the medium the engine opened (nullptr when the path is
   // "", the medium removed). False when the device refuses it.
   virtual bool SetStorageSetting(const std::string& /*key*/, const std::string& /*path*/,
                                  std::unique_ptr<IHostStorage> /*storage*/)
   {
      return false;
   }
   // A note shown with the value of a setting (the name of the ROM read from a file...), "" for none.
   virtual std::string SettingNote(const std::string& /*key*/) const { return std::string(); }

   // A button of the device (the HACK button of the M4 Board...) : the frontends and the debug server show the buttons
   // a device declares, and press them through EmulatorEngine::PressDeviceButton, which calls PressButton from the
   // emulation thread, between two instructions.
   struct Button
   {
      const char* key;
      const char* label;
      const char* help;
   };
   virtual int Buttons(const Button** buttons) const
   {
      *buttons = nullptr;
      return 0;
   }
   const Button* FindButton(const std::string& key) const
   {
      const Button* buttons = nullptr;
      const int count = Buttons(&buttons);
      for (int i = 0; i < count; i++)
         if (key == buttons[i].key) return &buttons[i];
      return nullptr;
   }
   // The button pressed (and released). False when the device ignores it now (nothing changed).
   virtual bool PressButton(const std::string& /*key*/) { return false; }

   // Saved states (MachineState, chunk DEVC) : what the device holds that its settings do not give back (latches,
   // RAM), for the devices without a chunk of their own. HasState false : nothing saved. LoadState gets what
   // SaveState wrote, false when it is not a valid state (the device keeps its state).
   virtual bool HasState() const { return false; }
   virtual void SaveState(std::vector<unsigned char>& /*out*/) const {}
   virtual bool LoadState(const unsigned char* /*data*/, size_t /*size*/) { return false; }
};
