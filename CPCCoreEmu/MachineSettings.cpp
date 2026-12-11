#include "stdafx.h"
#include "MachineSettings.h"

MachineSettings::MachineSettings() :loaded_(false), configuration_manager_(nullptr)
{
   // Default configuration:
   // The default conf is "6128 PLUS FR"
   hardware_type_ = PLUS_6128;
   ram_cfg_ = M128_K;

   fs::path default_path_cfg = "CART";
   default_path_cfg /= "plus_en.cpr";

   cartridge_path_ = default_path_cfg.string();
   fdc_present_ = true;
   tape_present_ = true;
   pal_present_ = true;
   type_crtc_ = CRTC::AMS40226;
   printer_device_ = "idle_printer";
   joystick_device_[0] = "joystick";
}

namespace
{
// "none" in the file : nothing plugged (an empty value cannot be told from a missing key)
std::string DeviceFromFile(const char* value) { return (strcmp(value, "none") == 0) ? std::string() : std::string(value); }
const char* DeviceToFile(const std::string& id) { return id.empty() ? "none" : id.c_str(); }
}

MachineSettings::~MachineSettings()
{
   
}

bool MachineSettings::operator== (MachineSettings& other) const 
{
   // From filepath : compare filename
   fs::path p1 = file_path_;
   p1 = p1.filename();
   fs::path p2 = other.file_path_;
   p2 = p2.filename();

   return (p1 == p2);
}

MachineSettings *MachineSettings::CreateSettings(IConfiguration * configuration_manager, const char* path)
{
   MachineSettings *settings = new MachineSettings;
   settings->Init(configuration_manager);
   if (!settings->SetFile(path))
   {
      delete settings;
      settings = nullptr;
   }
   return settings;
}

void MachineSettings::Init(IConfiguration * configuration_manager)
{
   configuration_manager_ = configuration_manager;
}

bool MachineSettings::SetFile(const char* path)
{
   file_path_ = path;

   // Do nothing if not initialised
   if (configuration_manager_ == nullptr) return false;

   // File is correct if a CRTC conf exist
   if (configuration_manager_->GetConfigurationInt("Hardware", "Type_CRTC", -1, path) == ~0u)
      return false;

   // A path is set : Try to load standard elements :
   char tmp_buffer[128];
   // Desc
   configuration_manager_->GetConfiguration("Generic", "Desc", "", tmp_buffer, sizeof(tmp_buffer), path);
   description_ = tmp_buffer;

   // ShortDesc
   configuration_manager_->GetConfiguration("Generic", "ShortDesc", "", tmp_buffer, sizeof(tmp_buffer), path);
   short_description_ = tmp_buffer;

   // If none of those are present, assume that the path is not valid
   return true;// !short_description_.empty() || !description_.empty();
}

bool MachineSettings::Load(bool force_reload)
{
   if (loaded_ && !force_reload) return true;

   if (file_path_.size()==0 || configuration_manager_ == nullptr) return false;

   char buffer[1024];
   configuration_manager_->GetConfiguration("Generic", "Desc", "", buffer, sizeof buffer, file_path_.c_str());
   description_ = buffer;
   configuration_manager_->GetConfiguration("Generic", "ShortDesc", "", buffer, sizeof buffer, file_path_.c_str());
   short_description_ = buffer;

   // Hardware type
   hardware_type_ = static_cast<HardwareType>(configuration_manager_->GetConfigurationInt("Hardware", "Type", OLD_6128, file_path_.c_str()));

   // Hardware
   type_crtc_ = static_cast<CRTC::TypeCRTC>(configuration_manager_->GetConfigurationInt("Hardware", "Type_CRTC", 0, file_path_.c_str()));
   pal_present_ = (configuration_manager_->GetConfigurationInt("Hardware", "PAL", 1, file_path_.c_str()) == 1);
   fdc_present_ = (configuration_manager_->GetConfigurationInt("Hardware", "FDC", 1, file_path_.c_str()) == 1);
   tape_present_ = (configuration_manager_->GetConfigurationInt("Hardware", "Tape", 1, file_path_.c_str()) == 1);

   ram_cfg_ = static_cast<RamCfg>(configuration_manager_->GetConfigurationInt("Memory", "RAM", M128_K, file_path_.c_str()));

   // Default Cartridge
   configuration_manager_->GetConfiguration("Memory", "DefaultCartridge", "", buffer, MAX_PATH, file_path_.c_str());
   cartridge_path_ = buffer;

   // - Lower ROM
   configuration_manager_->GetConfiguration("Memory", "LowerROM", "", buffer, MAX_PATH, file_path_.c_str());
   lower_rom_ = buffer;

   // - Upper ROMs
   char key[16];
   for (int i = 0; i < 256; i++)
   {
      sprintf(key, "%s_%i", "UpperROM", i);
      configuration_manager_->GetConfiguration("Memory", key, "", buffer, MAX_PATH, file_path_.c_str());
      upper_rom_[i] = buffer;
   }

   // Keyboard  todo
   configuration_manager_->GetConfiguration("Keyboard", "Type", "", buffer, 1024, file_path_.c_str());
   keyboard_config_ = buffer;

   // Peripherals
   configuration_manager_->GetConfiguration("Peripherals", "Expansion", "none", buffer, sizeof buffer, file_path_.c_str());
   expansion_chain_.clear();
   {
      std::string chain = DeviceFromFile(buffer);
      size_t start = 0;
      while (start < chain.size())
      {
         size_t end = chain.find(',', start);
         if (end == std::string::npos) end = chain.size();
         std::string id = chain.substr(start, end - start);
         id.erase(0, id.find_first_not_of(' '));
         id.erase(id.find_last_not_of(' ') + 1);
         if (!id.empty()) expansion_chain_.push_back(id);
         start = end + 1;
      }
   }
   configuration_manager_->GetConfiguration("Peripherals", "Printer", "idle_printer", buffer, sizeof buffer, file_path_.c_str());
   printer_device_ = DeviceFromFile(buffer);
   configuration_manager_->GetConfiguration("Peripherals", "Joystick1", "joystick", buffer, sizeof buffer, file_path_.c_str());
   joystick_device_[0] = DeviceFromFile(buffer);
   configuration_manager_->GetConfiguration("Peripherals", "Joystick2", "none", buffer, sizeof buffer, file_path_.c_str());
   joystick_device_[1] = DeviceFromFile(buffer);
   configuration_manager_->GetConfiguration("Peripherals", "Aux", "none", buffer, sizeof buffer, file_path_.c_str());
   aux_device_ = DeviceFromFile(buffer);
   // Device settings : read from the file when asked (GetDeviceSetting), the ones set before are dropped
   device_settings_.clear();

   return true;
}

bool MachineSettings::Save(const char* new_name)
{
   if (new_name != nullptr) file_path_ = new_name;
   if (file_path_.size() == 0|| configuration_manager_ == nullptr) return false;

   configuration_manager_->SetConfiguration("Generic", "Desc", description_.c_str(), file_path_.c_str());
   configuration_manager_->SetConfiguration("Generic", "ShortDesc", short_description_.c_str(), file_path_.c_str());


   // Hardware
   char buffer[16];
   sprintf(buffer, "%i", hardware_type_);
   configuration_manager_->SetConfiguration("Hardware", "Type", buffer, file_path_.c_str());
   
   sprintf(buffer, "%i", type_crtc_);
   configuration_manager_->SetConfiguration("Hardware", "Type_CRTC", buffer, file_path_.c_str());
   configuration_manager_->SetConfiguration("Hardware", "PAL", pal_present_ ? "1" : "0", file_path_.c_str());
   configuration_manager_->SetConfiguration("Hardware", "FDC", fdc_present_ ? "1" : "0", file_path_.c_str());
   configuration_manager_->SetConfiguration("Hardware", "Tape", tape_present_ ? "1" : "0", file_path_.c_str());

   // Memory
   sprintf(buffer, "%i", ram_cfg_);
   configuration_manager_->SetConfiguration("Memory", "RAM", buffer, file_path_.c_str());
   configuration_manager_->SetConfiguration("Memory", "DefaultCartridge", cartridge_path_.c_str(), file_path_.c_str());
   configuration_manager_->SetConfiguration("Memory", "LowerROM", lower_rom_.c_str(), file_path_.c_str());
   char key[16];
   for (int i = 0; i < 256; i++)
   {
      sprintf(key, "%s_%i", "UpperROM", i);
      configuration_manager_->SetConfiguration("Memory", key, upper_rom_[i].c_str(), file_path_.c_str());
   }

   // Keyboard
   configuration_manager_->SetConfiguration("Keyboard", "Type", keyboard_config_.c_str(), file_path_.c_str());

   // Peripherals
   std::string chain;
   for (const std::string& id : expansion_chain_)
      chain += (chain.empty() ? "" : ",") + id;
   configuration_manager_->SetConfiguration("Peripherals", "Expansion", DeviceToFile(chain), file_path_.c_str());
   configuration_manager_->SetConfiguration("Peripherals", "Printer", DeviceToFile(printer_device_), file_path_.c_str());
   configuration_manager_->SetConfiguration("Peripherals", "Joystick1", DeviceToFile(joystick_device_[0]), file_path_.c_str());
   configuration_manager_->SetConfiguration("Peripherals", "Joystick2", DeviceToFile(joystick_device_[1]), file_path_.c_str());
   configuration_manager_->SetConfiguration("Peripherals", "Aux", DeviceToFile(aux_device_), file_path_.c_str());
   for (const auto& device : device_settings_)
      for (const auto& setting : device.second)
         configuration_manager_->SetConfiguration(device.first.c_str(), setting.first.c_str(), setting.second.c_str(), file_path_.c_str());

   // The values are only in memory until the file is written
   configuration_manager_->CloseFile();
   return true;
}

std::string MachineSettings::GetDeviceSetting(const std::string& id, const std::string& key, const std::string& default_value) const
{
   const auto device = device_settings_.find(id);
   if (device != device_settings_.end())
   {
      const auto setting = device->second.find(key);
      if (setting != device->second.end()) return setting->second;
   }
   if (configuration_manager_ == nullptr || file_path_.empty())
      return default_value;
   char buffer[MAX_PATH] = {};
   configuration_manager_->GetConfiguration(id.c_str(), key.c_str(), default_value.c_str(), buffer, sizeof buffer, file_path_.c_str());
   return buffer;
}

MachineSettings::RamCfg MachineSettings::GetRamCfg() const
{
   return ram_cfg_;
}
