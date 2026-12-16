#include "stdafx.h"
#include "KeyboardHandler.h"
#include "JoystickPort.h"

#include <filesystem>

#include <vector>
#include "IDirectories.h"

extern const char * SugarboxPath;

#ifdef __circle__
   #define KEYBOARD_SCANCODES_FILE "101_keyboard"
#elif  _WIN32
   #define KEYBOARD_SCANCODES_FILE "101_keyboard_win"
#elif __linux__ 
   #define KEYBOARD_SCANCODES_FILE "101_keyboard_linux"
#else
   #define KEYBOARD_SCANCODES_FILE "101_keyboard_linux"
   #pragma error "TODO : Generate a keyboard map for your OS !" 
#endif

unsigned int ExtractLine(const char* buffer, int size, std::string& out)
{
   if (size == 0)
   {
      return 0;
   }

   // looking for /n
   int offset = 0;
   // Bounds check must run BEFORE the buffer[offset] reads (short-circuit
   // evaluation is left-to-right) -- the original order read buffer[size]
   // (one byte past the allocation) whenever the buffer's last byte was
   // neither \n nor \r. Confirmed via AddressSanitizer: heap-buffer-overflow
   // on every EmulatorEngine construction, since InitKeyboard() always hits
   // this on the scancode file's own last line. Harmless in practice on a
   // typical glibc heap (reads padding), fatal on Windows CI (real crash,
   // no test output, exit code 1).
   while (offset < size && buffer[offset] != 0x0A && buffer[offset] != 0x0D)
   {
      offset++;
   }
   out.reserve(offset + 1);
   //char* line = new char[offset + 1];
   memcpy(&out[0], buffer, offset);
   out += '\0';
   //line[offset] = '\0';
   //out = std::string(line);
   //delete[]line;
   return (offset == size) ? offset : offset + 1;
}

/// <summary>
/// Keyboard handler.
/// Main goal is to associate :
/// - a hardware scan code for each line/bit of the matrix keyboard (handle key pressed)
/// - Association between a character and scan code, to allow pasting to be done properly
/// </summary>

KeyboardHandler::KeyboardHandler() : register_replaced_(nullptr), directories_(nullptr)
{
   // The scan code file is loaded by LoadKeyboardMap, once the base directory is known (SetDirectories) :
   // loaded here it was looked for in the current directory, and missing when run from elsewhere
   InitKeyboard();
   memset ( keyboard_config_, 0, sizeof keyboard_config_);
}


KeyboardHandler::~KeyboardHandler(void)
{
}

void KeyboardHandler::Init(bool* register_replaced)
{
   register_replaced_ = register_replaced;
}

#define KEY_BUFFER_SIZE 32

void KeyboardHandler::ValidateKeyboardMap()
{
   memcpy(keyboard_lines_, keyboard_lines_cached_, sizeof(keyboard_lines_cached_));
   // The host input of the joysticks is taken with the keys
   if (joystick_port_ != nullptr)
      joystick_port_->Latch();
}

unsigned char KeyboardHandler::GetKeyboardMap(int index)
{
   // The joystick switches are in parallel with the keys of the row their common pin is driven by : read as they
   // are now (a mouse interface changes them between two frames)
   if (joystick_port_ != nullptr && (index == 9 || index == 6))
   {
      const unsigned char switches = joystick_port_->Switches(index == 9 ? JoystickPort::kCom1 : JoystickPort::kCom2);
      if (switches != 0)
      {
         const unsigned char line = keyboard_lines_[index] & static_cast<unsigned char>(~switches);
         return console_wiring_ ? (line | 0xC0) : line;
      }
   }

   if (console_wiring_)
   {
      // GX4000: nothing is wired to the matrix but the Pause button and the two
      // joystick ports, so everything else reads as no key pressed (bit = 1).
      // Same wiring as MAME's gx4000 input ports.
      switch (index)
      {
      case 3: return keyboard_lines_[index] | 0xF7;  // Pause, bit 3
      case 6: return keyboard_lines_[index] | 0xC0;  // joystick 2
      case 9: return keyboard_lines_[index] | 0xC0;  // joystick 1
      default: return 0xFF;
      }
   }

    return keyboard_lines_[index];
}


KeyboardHandler::Key KeyboardHandler::GetKeyValues ( const char* config, unsigned int line, unsigned int bit )
{
   Key key;
   memset (&key, 0, sizeof  (Key ));

   // Get value from config file
   fs::path exe_path((directories_ != nullptr) ? directories_->GetBaseDirectory() : ".");
   exe_path /= "CONF";
   exe_path /= "KeyboardMaps.ini";
   std::string filepath = exe_path.string();

   char key_buffer[KEY_BUFFER_SIZE];
   char char_buffer[2];
   sprintf ( key_buffer, "%i_%i_SC", line, bit);
   key.scan_code = configuration_manager_->GetConfigurationInt  ( config, key_buffer, 0, filepath.c_str() );

   sprintf ( key_buffer, "%i_%i_SCA", line, bit);
   key.scan_code_alt = configuration_manager_->GetConfigurationInt( config, key_buffer, 0, filepath.c_str() );

   sprintf ( key_buffer, "%i_%i_char", line, bit);
   configuration_manager_->GetConfiguration( config, key_buffer, "", char_buffer, 2, filepath.c_str() );
   if ( char_buffer[0] == 0)
   {
      // Exception : Read the alternative key
      sprintf ( key_buffer, "%i_%i_char_value", line, bit);
      char_buffer[0] = configuration_manager_->GetConfigurationInt ( config, key_buffer, -1, filepath.c_str() );

   }
   key.c = char_buffer[0];

   sprintf ( key_buffer, "%i_%i_char_Alt", line, bit);
   configuration_manager_->GetConfiguration  ( config, key_buffer, "", char_buffer, 2, filepath.c_str() );
   if ( char_buffer[0] == 0)
   {
      // Exception : Read the alternative key
      sprintf ( key_buffer, "%i_%i_char_value_Alt", line, bit);
      char_buffer[0] = configuration_manager_->GetConfigurationInt ( config, key_buffer, -1, filepath.c_str() );

   }
   key.c_alt = char_buffer[0];

   sprintf ( key_buffer, "%i_%i_UCHAR", line, bit);
   configuration_manager_->GetConfiguration  ( config, key_buffer, "", char_buffer, 2, filepath.c_str() );
   if ( char_buffer[0] == 0)
   {
      // Exception : Read the alternative key
      sprintf ( key_buffer, "%i_%i_UCHAR_value", line, bit);
      char_buffer[0] = (char)configuration_manager_->GetConfigurationInt ( config, key_buffer, 0, filepath.c_str() );

   }
   key.c_upper = char_buffer[0];

   sprintf ( key_buffer, "%i_%i_UCHAR_Alt", line, bit);
   configuration_manager_->GetConfiguration  ( config, key_buffer, "", char_buffer, 2, filepath.c_str() );
   if ( char_buffer[0] == 0)
   {
      // Exception : Read the alternative key
      sprintf ( key_buffer, "%i_%i_UCHAR_value_Alt", line, bit);
      char_buffer[0] = (char)configuration_manager_->GetConfigurationInt ( config, key_buffer, 0, filepath.c_str() );

   }
   key.c_upper_alt = char_buffer[0];

   sprintf ( key_buffer, "%i_%i_charCtrl", line, bit);
   configuration_manager_->GetConfiguration  ( config, key_buffer, "", char_buffer, 2, filepath.c_str() );
   if ( char_buffer[0] == 0)
   {
      // Exception : Read the alternative key
      sprintf ( key_buffer, "%i_%i_charCtrl_value", line, bit);
      char_buffer[0] = (char)configuration_manager_->GetConfigurationInt ( config, key_buffer, 0, filepath.c_str() );

   }
   key.ctrl_c = char_buffer[0];

   sprintf ( key_buffer, "%i_%i_UCHARCTRL", line, bit);
   configuration_manager_->GetConfiguration  ( config, key_buffer, "", char_buffer, 2, filepath.c_str() );
   if ( char_buffer[0] == 0)
   {
      // Exception : Read the alternative key
      sprintf ( key_buffer, "%i_%i_UCHARCTRL_value", line, bit);
      char_buffer[0] = (char)configuration_manager_->GetConfigurationInt ( config, key_buffer, 0, filepath.c_str() );

   }
   key.ctrl_upper_c = char_buffer[0];

   //

   return key;
}

const char* KeyboardHandler::GetKeyboardConfig ()
{
   return keyboard_config_;
}

bool KeyboardHandler::LoadScanCodeToMatrix(const char* path, RawToCPC* char_map, unsigned char* dead_key, Keymap * keyboard_map, unsigned char* raw_to_functions)
{

   // Open file
   FILE* f;
   f = fopen(path, "r");
   if (f == NULL)
   {
      printf("*** ERROR LOADING Keyboard %s\n", path);
      return false;
   }

   // Load every known gamepad to internal structure
   fseek(f, 0, SEEK_END);
   unsigned int buffer_size_ = ftell(f);
   rewind(f);
   unsigned char* buff = new unsigned char[buffer_size_];
   unsigned nBytesRead;

   nBytesRead = fread(buff, 1, buffer_size_, f);

   memset(char_map, 0, sizeof raw_to_cpc_map_);
   memset(dead_key, 0, sizeof dead_key_);
   memset(raw_to_functions, 0, sizeof raw_to_functions_);
   
   // get next line
   const char* ptr_buffer = (char*)buff;
   unsigned int offset = 0;
   int end_line;
   std::string s;
   int line_index = 0;
   while ((end_line = ExtractLine(&ptr_buffer[offset], nBytesRead, s)) > 0 && line_index < 11)
   {
      nBytesRead -= end_line;

      // Do not use emty lines, and comment lines
      if (s.size() == 0 || s[0] == '#')
      {
         offset += end_line;
         continue;
      }

      // Decode line to buffer
      // Remove spaces
      while (ptr_buffer[offset] == ' ')
      {
         offset++;
         end_line--;
      }

      // Extract every word in a list
      // words are separated with spaces
      std::vector< std::vector<std::string>> key_list;

      while (ptr_buffer[offset] != '#' && end_line > 0)
      {
         std::vector<std::string> current_word_list;
         std::string new_word;
         while (ptr_buffer[offset] != ' ' && ptr_buffer[offset] != '#' )
         {
            if (ptr_buffer[offset] != ';')
            {
               new_word += ptr_buffer[offset];
            }
            else
            {
               // New word !
               current_word_list.push_back(new_word);
               new_word.clear();
            }
            offset++;
            end_line--;
         }
         if (new_word.size() > 0)
         {
            current_word_list.push_back(new_word);
            key_list.push_back(current_word_list);
         }

         if (ptr_buffer[offset] == '#')
            break;
         offset++;
         end_line--;
      }

      unsigned int raw_key = 0;
      for (auto& it : key_list)
      {
         for (auto& it2 : it)
         {
            unsigned short value = strtoul(it2.c_str(), NULL, 16);
            if ((value & 0x800) == 0x800)
            {
               value &= ~0x800;
               dead_key[value] = 1;
            }

            if (line_index < 10)
            {
               char_map[value].line_number = line_index;
               char_map[value].bit = 1 << raw_key;

               (*keyboard_map)[line_index][raw_key].scan_code = value;
            }
            else
            {
               // Function key
               raw_to_functions[value] = raw_key+1;   // Function from 1 to...
            }
         }
         raw_key++;
      }
      offset += end_line;

      if (key_list.size()>0)
         line_index++;
   }

   delete[]buff;
   fclose(f);
   return true;
}

void KeyboardHandler::LoadKeyboardMap (const char * config)
{
   strcpy ( keyboard_config_, config );
   for (int line = 0; line < 10; line++)
   {
      for (int b=7; b >=0; b--)
      {
         memset (&keyboard_map_[line][b], 0, sizeof (Key));

         // Get values from conf
         keyboard_map_[line][b] = GetKeyValues ( config, line, b );
      }
   }
   
   // Load scan code association
   // This one depends on the keyboard type : It should be the same for AZERTY,QWERTY and so one.
   // Maybe it can differ depending on the keyboad ? (Pi can be different from PC for example)
   // TODO : Handle these keyboard in a smart way
#ifndef CPCCORE_NO_HOST_KEYBOARD
   fs::path exe_path((directories_ != nullptr) ? directories_->GetBaseDirectory() : ".");
   exe_path /= "Keyboards";
   exe_path /= KEYBOARD_SCANCODES_FILE;
   LoadScanCodeToMatrix(exe_path.string().c_str(), raw_to_cpc_map_, dead_key_, &keyboard_map_, raw_to_functions_);
#endif
}

void KeyboardHandler::InitKeyboard ()
{
   memset ( keyboard_lines_, 0xff, sizeof (keyboard_lines_));
   memset ( keyboard_lines_cached_, 0xff, sizeof (keyboard_lines_cached_));
   memset ( raw_to_cpc_map_, 0, sizeof (raw_to_cpc_map_));
   memset ( dead_key_, 0, sizeof (dead_key_));
   memset ( raw_to_functions_, 0, sizeof (raw_to_functions_));
}

void KeyboardHandler::CharPressed (char c)
{
   CharAction(c, true);
}

void KeyboardHandler::CharReleased(char c)
{
   CharAction(c, false);
}

void KeyboardHandler::KeyAction(unsigned int line, unsigned int bit, bool pressed)
{
   if (line >= 10 || bit >= 8) return;
   if (pressed) keyboard_lines_cached_[line] &= ~(1 << bit);
   else keyboard_lines_cached_[line] |= (1 << bit);
   if (register_replaced_ != nullptr) *register_replaced_ = true;
}

bool KeyboardHandler::FindCharKey(char c, unsigned int& line, unsigned int& bit, bool& shift) const
{
   // The key of the main keyboard first : the keypad (lines 0 and 1, and f4 on line 2 bit 4) types
   // the digits without SHIFT, but a program reading the matrix waits for the main key (an AZERTY
   // '4' is SHIFT + the key of line 7 bit 0, not f4). Pass 0 : main keyboard, 1 : with the alternate
   // characters, 2 : keypad as a last resort.
   auto keypad = [](unsigned int l, unsigned int b) { return l <= 1 || (l == 2 && b == 4); };
   for (int pass = 0; pass < 3; pass++)
   {
      for (unsigned int l = 0; l < 10; l++)
      {
         for (unsigned int b = 0; b < 8; b++)
         {
            if (keypad(l, b) != (pass == 2)) continue;
            const Key& k = keyboard_map_[l][b];
            const bool plain = (k.c == c) || (pass >= 1 && k.c_alt == c);
            const bool upper = (k.c_upper == c) || (pass >= 1 && k.c_upper_alt == c);
            if (plain || upper)
            {
               line = l;
               bit = b;
               shift = !plain;
               return true;
            }
         }
      }
   }
   return false;
}

bool KeyboardHandler::CharUsesShift(char c) const
{
   // Same lookup as CharAction. A key with no lower character of its own (the space bar : its only character is the
   // upper one) types the same character without SHIFT : false
   for (int l = 0; l < 10; l++)
   {
      for (int b = 0; b < 8; b++)
      {
         const Key& k = keyboard_map_[l][b];
         if (k.c == c || k.c_alt == c) return false;
         if (k.c_upper == c || k.c_upper_alt == c) return k.c > ' ' && k.c != c;
      }
   }
   return false;
}

void KeyboardHandler::CharAction (char c, bool bPressed)
{
   // Lookup table
   for (int l = 0; l < 10; l++)
   {
      for (int b = 0; b < 8; b++)
      {
         if ( keyboard_map_[l][b].c == c
            ||keyboard_map_[l][b].c_alt == c)
         {
            if (bPressed) keyboard_lines_cached_[l] &= ~(1<<b);
               else keyboard_lines_cached_[l] |= (1<<b);
            keyboard_lines_cached_[2] |= (1<<5);
            if (register_replaced_ != nullptr) *register_replaced_ = true;
            return;
         }
         else if (  keyboard_map_[l][b].c_upper == c
                  ||keyboard_map_[l][b].c_upper_alt == c)
         {
            if (bPressed) keyboard_lines_cached_[l] &= ~(1<<b);
               else keyboard_lines_cached_[l] |= (1<<b);
            // Shift
            if (bPressed) keyboard_lines_cached_[2] &= ~(1<<5);
               else keyboard_lines_cached_[2] |= (1<<5);

            if (register_replaced_ != nullptr)
               *register_replaced_ = true;
            return;
         }
      }
   }
}

void KeyboardHandler::JoystickAction (unsigned int joy, unsigned int action)
{
   IJoystickDevice* device = (joystick_port_ != nullptr) ? joystick_port_->Device(static_cast<int>(joy)) : nullptr;
   if (device == nullptr)
      return;
   const unsigned char before = device->Switches();
   device->HostInput(action);
   if (device->Switches() != before && register_replaced_ != nullptr)
      *register_replaced_ = true;
}

bool KeyboardHandler::IsDeadKey(unsigned int car)
{
   return (dead_key_[car] == 1);
}


void KeyboardHandler::SendScanCode ( unsigned int scancode, bool bPressed )
{

   if (raw_to_cpc_map_[scancode & (SCANCODE_MAP_SIZE-1)].bit != 0)
   {
      if (bPressed)
      {
         if ((keyboard_lines_cached_[raw_to_cpc_map_[scancode & (SCANCODE_MAP_SIZE - 1)].line_number] & (raw_to_cpc_map_[scancode & (SCANCODE_MAP_SIZE - 1)].bit)) != 0 && (register_replaced_ != nullptr)) *register_replaced_ = true;
         keyboard_lines_cached_[raw_to_cpc_map_[scancode & (SCANCODE_MAP_SIZE - 1)].line_number] &= ~(raw_to_cpc_map_[scancode & (SCANCODE_MAP_SIZE - 1)].bit);
      }
      else
      {
         if ((keyboard_lines_cached_[raw_to_cpc_map_[scancode & (SCANCODE_MAP_SIZE-1)].line_number] & (raw_to_cpc_map_[scancode & (SCANCODE_MAP_SIZE-1)].bit)) != 0 && (register_replaced_ != nullptr)) *register_replaced_ = true;
         keyboard_lines_cached_[raw_to_cpc_map_[scancode & (SCANCODE_MAP_SIZE-1)].line_number] |= (raw_to_cpc_map_[scancode & (SCANCODE_MAP_SIZE-1)].bit);
      }
   }
   return;

}
